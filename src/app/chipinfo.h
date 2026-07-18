/**************************************************************************
** CHIP INFO - console command                                           **
**                                                                       **
** Reports the RP2350 stepping and decodes RP2350-E9 status. See         **
** chipinfo.c for why that matters to this card's fail-safe design.      **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#ifndef NDM_CHIPINFO_H
#define NDM_CHIPINFO_H

#ifdef __cplusplus
extern "C" {
#endif

/** Print chip / build / clock info to stdout (USB CDC console). */
void chipinfo_print(void);

/** Console command handler ("chip"). Signature matches the command table. */
void handle_chip(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CHIPINFO_H */
