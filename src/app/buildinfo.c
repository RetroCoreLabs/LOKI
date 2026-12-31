/**************************************************************************
** BUILD INFO command - see buildinfo.h.                                  **
**                                                                        **
** This file includes the build-time-generated ndm_build_info.h, so it is **
** the one TU that recompiles on every build (its timestamp changes). Keep **
** it tiny for that reason.                                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>

#include "pico/version.h"      /* PICO_SDK_VERSION_STRING */

#include "ndm_build_info.h"    /* generated: NDM_VERSION_STR / GIT_REV / BUILD_TS */
#include "buildinfo.h"

const char *ndm_build_text(void)
{
    return NDM_VERSION_STR "  " NDM_GIT_REV "  " NDM_BUILD_TS;
}

const char *ndm_build_rev(void)
{
    return NDM_GIT_REV;
}

void handle_build(const char *args)
{
    (void)args;

    printf("\r\n");
    printf("FIRMWARE  ndmodule %s\r\n", NDM_VERSION_STR);
    printf("BUILD     %s (%s)\r\n", NDM_GIT_REV, NDM_GIT_BRANCH);
    printf("COMPILED  %s\r\n", NDM_BUILD_TS);
    printf("HAL       %s\r\n", NDM_HAL_NAME);
    printf("SDK       pico-sdk %s\r\n", PICO_SDK_VERSION_STRING);

    /* Compile-time module switches. Each NDM_ENABLE_* is a $<BOOL:> define
     * (1/0) from CMake; add a line here as new modules land (e.g. DEBUG). */
    printf("MODULES   FAT:%s  DOS:%s  DEBUG:%s\r\n",
           NDM_ENABLE_FAT ? "on" : "off",
           NDM_ENABLE_DOS ? "on" : "off",
           NDM_ENABLE_DEBUG ? "on" : "off");
    printf("\r\n");
}
