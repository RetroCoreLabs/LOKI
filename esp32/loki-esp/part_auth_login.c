/* LOKI ESP32: compiles libxmsg/auth/auth_login.c from its one home (LOKI src/ or lib/libxmsg,
 * tested on the PC in test/host). The Arduino builder compiles only the
 * sketch folder, so each portable file gets a wrapper like this one, its own
 * translation unit as on the PC; build.ps1 puts the folders on the include
 * path. Never copy the source here. */
#include "libxmsg/auth/auth_login.c"
