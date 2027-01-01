"""Hooks for a site whose docs_dir is the whole repository (layout A of the RetroCore Labs
docs-site standard, repo-standards/standards/DOCS-SITE.md). The same file is used in every
repository: what differs is read from mkdocs.yml (repo_url, edit_uri, extra.legacy_redirects).

Links. MkDocs only knows the files it publishes. A relative link in a page can also point at
  - a folder                         -> the folder's README.md if it is a page, else the folder on GitHub
  - a file that is not on the site   -> that file on GitHub (sources, CAD projects, scans)
  - a file that is on the site       -> left alone: pictures, and the files offered for download
  - nothing at all                   -> left alone, so MkDocs warns and --strict fails (a broken link)
Links are rewritten in the Markdown source before MkDocs resolves them, including raw HTML href="...".

Alerts. GitHub draws "> [!WARNING]" as a coloured box; here it becomes the matching admonition.

Navigation. The page tree is made by MkDocs from the folders. A folder that holds one page only
(hardware/kicad/rev1/X-manufacturing/README.md) would be four levels deep for one entry, so a
section with a single child is replaced by that child.

Old addresses. extra.legacy_redirects in mkdocs.yml maps an address of the earlier site to its new
place. For a page a small forwarding page is written; any other file is copied to the old address.
"""
import logging
import os
import re
import shutil
from urllib.parse import quote, unquote

log = logging.getLogger("mkdocs.hooks.site")

_pages = set()
_served = set()
_root = None
_repo_url = ""
_branch = "main"

# [text](target "title")  /  [text](<target with spaces>)  /  href="target"
_MD_LINK = re.compile(r'(\]\()(<[^>]+>|[^)\s]+(?: [^)"]*?)?)((?:\s+"[^"]*")?\))')
_HTML_HREF = re.compile(r'(\bhref\s*=\s*")([^"]+)(")')
_ALERT = re.compile(r'^> \[!(NOTE|TIP|IMPORTANT|WARNING|CAUTION)\][ \t]*\n((?:>.*(?:\n|$))*)', re.MULTILINE)
_ALERT_KIND = {"NOTE": "note", "TIP": "tip", "IMPORTANT": "info", "WARNING": "warning", "CAUTION": "danger"}


def on_config(config):
    global _repo_url, _branch
    _repo_url = (config.get("repo_url") or "").rstrip("/")
    branch = re.match(r"(?:blob|edit)/([^/]+)/", config.get("edit_uri") or "")
    if branch:
        _branch = branch.group(1)
    return config


def on_files(files, config):
    global _root
    _root = os.path.abspath(config["docs_dir"])
    _pages.clear()
    _served.clear()
    for f in files:
        if f.inclusion.is_excluded():
            continue
        _served.add(f.src_uri)
        if f.is_documentation_page():
            _pages.add(f.src_uri)
    return files


def _rewrite(target, page_src):
    raw = target[1:-1] if target.startswith("<") else target
    if re.match(r"^([a-zA-Z][a-zA-Z0-9+.-]*:|#|//|/)", raw):
        return None
    path, sep, frag = raw.partition("#")
    path, _, _ = path.partition("?")
    if not path:
        return None
    rel = unquote(path)
    base = os.path.dirname(page_src)
    joined = os.path.normpath(os.path.join(base, rel)).replace("\\", "/")
    if joined.startswith(".."):
        return None
    if joined in _served:
        return None
    full = os.path.join(_root, joined)
    if os.path.isdir(full):
        readme = (joined + "/README.md") if joined != "." else "README.md"
        if readme in _pages:
            return quote(os.path.relpath(readme, base or ".").replace("\\", "/")) + (sep + frag if sep else "")
        return "%s/tree/%s/%s" % (_repo_url, _branch, quote(joined))
    if os.path.isfile(full):
        return "%s/blob/%s/%s" % (_repo_url, _branch, quote(joined)) + (sep + frag if sep else "")
    return None


def _alert(match):
    body = [re.sub(r"^> ?", "", line) for line in match.group(2).splitlines()]
    lines = ["!!! " + _ALERT_KIND[match.group(1)], ""]
    lines += [("    " + line) if line else "" for line in body]
    return "\n".join(lines) + "\n"


def on_page_markdown(markdown, page, config, files):
    src = page.file.src_uri

    def sub(m):
        new = _rewrite(m.group(2), src)
        return m.group(0) if new is None else m.group(1) + new + m.group(3)

    markdown = _ALERT.sub(_alert, markdown)
    markdown = _MD_LINK.sub(sub, markdown)
    return _HTML_HREF.sub(sub, markdown)


def _collapse(item, parent):
    children = getattr(item, "children", None)
    if children is None:
        item.parent = parent
        return item
    if len(children) == 1:
        return _collapse(children[0], parent)
    item.parent = parent
    item.children = [_collapse(child, item) for child in children]
    # The folder's own page (its README) is the first entry of the folder, named "Overview".
    for child in item.children:
        file = getattr(child, "file", None)
        if file is not None and os.path.basename(file.src_uri).lower() in ("readme.md", "index.md"):
            child.title = "Overview"
    return item


def on_nav(nav, config, files):
    nav.items = [_collapse(item, None) for item in nav.items]
    return nav


def on_post_build(config):
    site_dir = config["site_dir"]
    for old, new in ((config.get("extra") or {}).get("legacy_redirects") or {}).items():
        if not os.path.exists(os.path.join(site_dir, new)):
            log.warning("legacy_redirects: %s points at %s, which is not in the site", old, new)
            continue
        target = os.path.join(site_dir, old)
        if os.path.exists(target):
            log.warning("legacy_redirects: %s is already a file of the site", old)
            continue
        os.makedirs(os.path.dirname(target) or site_dir, exist_ok=True)
        if not old.endswith(".html"):
            shutil.copyfile(os.path.join(site_dir, new), target)
            continue
        href = os.path.relpath(os.path.join(site_dir, new), os.path.dirname(target)).replace("\\", "/")
        with open(target, "w", encoding="utf-8", newline="\n") as handle:
            handle.write(
                '<!DOCTYPE html>\n<html lang="en"><head><meta charset="utf-8">\n'
                '<meta http-equiv="refresh" content="0; url=%s">\n'
                '<link rel="canonical" href="%s">\n<title>Moved</title></head>\n'
                '<body><p>This page has moved to <a href="%s">%s</a>.</p></body></html>\n'
                % (href, href, href, href)
            )
