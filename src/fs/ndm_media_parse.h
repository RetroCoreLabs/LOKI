/**************************************************************************
** MEDIA CONFIG LINE PARSER - the pure part of ndm_media's /ndm.cfg reader **
**                                                                        **
** Split out of ndm_media.c so the bug-prone string work (whitespace trim, **
** '=' split, 'ctrl.unit' key split, EOL/comment handling) is testable     **
** WITHOUT FatFs. Dependency-free (only <stdbool.h>): the caller does the   **
** controller-name lookup, unit range check, and the actual media_open().   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_MEDIA_PARSE_H
#define NDM_MEDIA_PARSE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** One parsed "ctrl.unit = value" config line. Pointers index INTO the (now
 *  NUL-punched) input buffer, so they stay valid only as long as it does. */
typedef struct
{
    bool        valid;      /* false = blank / comment / malformed / empty value */
    const char *ctrl_name;  /* the key before '.', e.g. "floppy" (not validated) */
    long        unit;       /* the number after '.', strtol (NOT range-checked)   */
    const char *value;      /* the trimmed value after '=' (non-empty when valid) */
} ndm_cfg_line;

/**
 * Parse one config line IN PLACE (writes NULs into `line`). Pure - no
 * filesystem, no controller table. Returns valid=false for a blank line, a
 * '#' comment, a line with no '=' or no '.' in the key, or an empty value.
 * The caller resolves ctrl_name -> controller index and checks the unit range.
 */
ndm_cfg_line ndm_media_parse_cfg_line(char *line);

#ifdef __cplusplus
}
#endif

#endif /* NDM_MEDIA_PARSE_H */
