/**************************************************************************
** MEDIA CONFIG LINE PARSER - see ndm_media_parse.h.                      **
**                                                                        **
** Lifted verbatim from ndm_media.c's parse_cfg_line() string handling,   **
** minus the ctrl_from_name() lookup and the media_open() call (which the  **
** caller keeps). Behaviour is byte-identical to the original.            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>
#include <stdlib.h>   /* strtol */

#include "ndm_media_parse.h"

ndm_cfg_line ndm_media_parse_cfg_line(char *line)
{
    ndm_cfg_line r = { false, NULL, 0, NULL };
    char *p = line;
    char *dot, *eq, *key, *val;

    /* Leading whitespace, then reject comments / blank / bare EOL. */
    while (*p == ' ' || *p == '\t')
        p++;
    if (*p == '#' || *p == '\0' || *p == '\r' || *p == '\n')
        return r;

    /* Split on the first '='. */
    eq = strchr(p, '=');
    if (eq == NULL)
        return r;
    *eq = '\0';
    key = p;
    val = eq + 1;

    /* Trim key trailing space; trim value leading/trailing space + EOL. */
    { char *k = key + strlen(key); while (k > key && (k[-1] == ' ' || k[-1] == '\t')) *--k = '\0'; }
    while (*val == ' ' || *val == '\t')
        val++;
    { char *v = val + strlen(val);
      while (v > val && (v[-1] == ' ' || v[-1] == '\t' || v[-1] == '\r' || v[-1] == '\n'))
          *--v = '\0'; }

    /* Key must be "ctrl.unit". */
    dot = strchr(key, '.');
    if (dot == NULL)
        return r;
    *dot = '\0';

    /* An empty value is not an assignment. */
    if (val[0] == '\0')
        return r;

    r.valid     = true;
    r.ctrl_name = key;
    r.unit      = strtol(dot + 1, NULL, 10);
    r.value     = val;
    return r;
}
