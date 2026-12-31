/**************************************************************************
** FIRMWARE LIST. See ndm_fw_list.h.                                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_fw_list.h"

static bool is_end(char c) { return c == '\0' || c == '\n' || c == '\r'; }

/* The next word of a line. @return its length, 0 at the end of the line. */
static size_t word(const char **p, const char **w)
{
    while (**p == ' ' || **p == '\t')
        (*p)++;
    *w = *p;
    while (!is_end(**p) && **p != ' ' && **p != '\t')
        (*p)++;
    return (size_t)(*p - *w);
}

/* The words behind the line that starts with `name`, or NULL. */
static const char *line_of(const char *text, const char *name)
{
    size_t n = strlen(name);

    while (*text != '\0')
    {
        const char *p = text, *w;

        if (word(&p, &w) == n && memcmp(w, name, n) == 0)
            return p;
        while (*text != '\0' && *text != '\n')
            text++;
        if (*text == '\n')
            text++;
    }
    return NULL;
}

static bool copy_word(const char **p, char *to, size_t max)
{
    const char *w;
    size_t      n = word(p, &w), i;

    if (n == 0u || n > max)
        return false;
    for (i = 0u; i < n; i++)
        if (w[i] < 0x21 || w[i] > 0x7E)
            return false;                       /* it goes to a terminal */
    memcpy(to, w, n);
    to[n] = '\0';
    return true;
}

static int hex(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

bool ndm_fl_version(const char *text, char out[NDM_FL_VERSION_MAX + 1u])
{
    const char *p = line_of(text, "version");

    return p != NULL && copy_word(&p, out, NDM_FL_VERSION_MAX);
}

bool ndm_fl_find(const char *text, const char *name, ndm_fl_file *out)
{
    const char *p = line_of(text, name), *w;
    size_t      n, i;
    uint32_t    size = 0u;

    if (p == NULL)
        return false;
    n = word(&p, &w);
    if (n == 0u || n > 9u)                      /* 9 digits always fit 32 bits */
        return false;
    for (i = 0u; i < n; i++)
    {
        if (w[i] < '0' || w[i] > '9')
            return false;
        size = size * 10u + (uint32_t)(w[i] - '0');
    }
    if (size == 0u || word(&p, &w) != 64u)
        return false;
    for (i = 0u; i < 32u; i++)
    {
        int h = hex(w[2u * i]), l = hex(w[2u * i + 1u]);

        if (h < 0 || l < 0)
            return false;
        out->sha[i] = (uint8_t)((h << 4) | l);
    }
    out->size = size;
    return copy_word(&p, out->build, NDM_FL_BUILD_MAX);
}
