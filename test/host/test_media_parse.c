/**************************************************************************
** HOST TEST - ndm_media_parse.c: the /ndm.cfg line parser               **
**                                                                       **
** The whitespace/split/EOL/comment handling that used to be buried in    **
** ndm_media.c's parse_cfg_line() (fused with FatFs) - now pure and       **
** host-testable. Covers valid lines, spacing variants, comments, blanks, **
** malformed lines, and CRLF/LF endings.                                  **
***************************************************************************/
#include <string.h>

#include "td_test.h"
#include "ndm_media_parse.h"

/* The parser mutates its buffer, so each case needs a fresh writable copy. */
static ndm_cfg_line parse(char *buf, const char *src)
{
    strcpy(buf, src);
    return ndm_media_parse_cfg_line(buf);
}

int main(void)
{
    char buf[128];
    ndm_cfg_line r;

    /* --- valid lines --------------------------------------------------- */
    r = parse(buf, "floppy.0=DISK.IMG");
    CHECK(r.valid, "plain line valid");
    CHECK(strcmp(r.ctrl_name, "floppy") == 0, "ctrl name parsed");
    CHECK_EQ(r.unit, 0, "unit 0 parsed");
    CHECK(strcmp(r.value, "DISK.IMG") == 0, "value parsed");

    r = parse(buf, "  scsi.6  =  /abs/path/HD.IMG  \r\n");
    CHECK(r.valid, "spaced + CRLF line valid");
    CHECK(strcmp(r.ctrl_name, "scsi") == 0, "ctrl trimmed");
    CHECK_EQ(r.unit, 6, "unit 6 parsed");
    CHECK(strcmp(r.value, "/abs/path/HD.IMG") == 0, "value trimmed both ends + EOL");

    r = parse(buf, "smd.3=X.IMG\n");
    CHECK(r.valid, "LF-only line valid");
    CHECK_EQ(r.unit, 3, "unit parsed with LF");
    CHECK(strcmp(r.value, "X.IMG") == 0, "value has no trailing LF");

    /* A value containing spaces keeps its inner spaces (only ends trimmed). */
    r = parse(buf, "wd.1 = my image.img ");
    CHECK(r.valid, "value-with-space valid");
    CHECK(strcmp(r.value, "my image.img") == 0, "inner spaces preserved, ends trimmed");

    /* --- lines that must be skipped ------------------------------------ */
    r = parse(buf, "# a comment");
    CHECK(!r.valid, "comment skipped");
    r = parse(buf, "   # indented comment");
    CHECK(!r.valid, "indented comment skipped");
    r = parse(buf, "");
    CHECK(!r.valid, "empty line skipped");
    r = parse(buf, "\r\n");
    CHECK(!r.valid, "bare CRLF skipped");
    r = parse(buf, "   \t  ");
    CHECK(!r.valid, "whitespace-only skipped");
    r = parse(buf, "floppy.0");
    CHECK(!r.valid, "no '=' skipped");
    r = parse(buf, "noboundary=VAL.IMG");
    CHECK(!r.valid, "key without '.' skipped");
    r = parse(buf, "floppy.0=");
    CHECK(!r.valid, "empty value skipped");
    r = parse(buf, "floppy.0=   ");
    CHECK(!r.valid, "whitespace-only value skipped");

    /* The parser does NOT range-check the unit (caller's job) - a huge unit
     * still parses; validity is purely structural. */
    r = parse(buf, "floppy.99=Z.IMG");
    CHECK(r.valid, "out-of-range unit still parses structurally");
    CHECK_EQ(r.unit, 99, "unit 99 parsed (caller rejects the range)");

    /* --- value-content behaviour (load-bearing: paths carry '#' and '=') --- *
     * Only a LEADING '#' is a comment. A '#' inside a value is NOT stripped -
     * so a filename may legitimately contain one. Pinning this makes any future
     * "inline comment" support a conscious change, not a silent regression. */
    r = parse(buf, "floppy.0=DISK#1.IMG");
    CHECK(r.valid, "inline '#' does not comment out the line");
    CHECK(strcmp(r.value, "DISK#1.IMG") == 0, "inline '#' kept in the value");

    /* Trailing " # ..." is likewise part of the value (ends only whitespace-
     * trimmed), confirming there is NO inline-comment stripping. */
    r = parse(buf, "floppy.0=A.IMG # not a comment");
    CHECK(r.valid, "value with trailing '#' text valid");
    CHECK(strcmp(r.value, "A.IMG # not a comment") == 0,
          "trailing '#' text stays in the value (no inline comments)");

    /* The split is on the FIRST '=' only; any later '=' stays in the value, so a
     * value may itself contain '=' (e.g. an option string or a path). */
    r = parse(buf, "smd.2=key=val=x");
    CHECK(r.valid, "value with '=' valid");
    CHECK(strcmp(r.ctrl_name, "smd") == 0, "ctrl name from before the first '='");
    CHECK(strcmp(r.value, "key=val=x") == 0, "later '=' preserved in the value");

    TD_DONE();
}
