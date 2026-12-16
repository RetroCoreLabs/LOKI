/**************************************************************************
** HWTEST - bench test of a freshly built LOKI board (console `hwtest`)  **
**                                                                        **
** Step 6 of the first-board bring-up: walk the latches, the BD drivers, **
** the control-line MOSFETs and the bus inputs one at a time, with no ND  **
** and no bus back end running. See src/app/hwtest.c for the tests and   **
** the bench set-up each one needs.                                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_HWTEST_H
#define NDM_HWTEST_H

#ifdef __cplusplus
extern "C" {
#endif

/** Console handler: `hwtest <subcommand> [args]`; `hwtest help` lists them. */
void handle_hwtest(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_HWTEST_H */
