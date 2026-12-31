/**************************************************************************
** BUILD INFO command                                                     **
**                                                                        **
** `build` - prints the firmware identity: version, git revision + branch **
** (the build number), the compile timestamp, the selected HAL, and which **
** optional modules are compiled in. Distinct from `info`, which reports   **
** the RUNTIME state (FreeRTOS heap/version, cores). The build number and  **
** timestamp come from a header generated at BUILD time                    **
** (cmake/gen_build_info.cmake), so they are always fresh.                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_BUILDINFO_H
#define NDM_BUILDINFO_H

#ifdef __cplusplus
extern "C" {
#endif

/** Version, git revision and build time of this firmware, for the start line of
 * `info` and `chip`. __DATE__ is not usable for that: it is the day that one file
 * was last compiled, not the day the firmware was built. */
const char *ndm_build_text(void);

/** Only the git revision: what a release's firmware.txt names. */
const char *ndm_build_rev(void);

/** `build` console command handler. */
void handle_build(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_BUILDINFO_H */
