/**************************************************************************
** HOST SHIM - hardware/structs/m33.h: only the clock counter, standing    **
** still. See test/host/CMakeLists.txt.                                   **
***************************************************************************/
#ifndef NDM_HOST_SHIM_M33_H
#define NDM_HOST_SHIM_M33_H

#include <stdint.h>

typedef struct { volatile uint32_t dwt_cyccnt; } ndm_shim_m33;
static ndm_shim_m33 g_shim_m33;
#define m33_hw (&g_shim_m33)

#endif /* NDM_HOST_SHIM_M33_H */
