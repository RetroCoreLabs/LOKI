/**************************************************************************
** LOKI ESP32 - telnet users, kept in NVS                                 **
**                                                                        **
** libxmsg's user records (PBKDF2-HMAC-SHA256, salt, level, must-change)  **
** as text lines in one NVS string. A new board starts with admin/admin,  **
** which must be changed at the first login.                              **
**                                                                        **
** PBKDF2 rounds: 2000, as XMSGGW. libxmsg's default (100000) took 22810  **
** ms per check on an ESP32-S2 (XMSGGW measurement) and stops every other **
** session meanwhile; Ronny chose 2000 for XMSGGW (about 0.46 s there),   **
** accepting a list about 50 times easier to crack. The time on this S3   **
** is NOT MEASURED yet: the console's STATUS shows the last check's time. **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_USERS_H
#define LOKI_USERS_H

#include <stdint.h>
#include <stdbool.h>

#include "libxmsg/auth/auth_user.h"

#define USERS_ITERATIONS 2000u
#define USERS_MAX        16u

/** Load the list (making the default admin on a new board) and plug the
 *  mbedTLS PBKDF2 into libxmsg. Call once at start-up. */
void users_begin(void);

const AuthUserStore *users_store(void);
const AuthRandom    *users_random(void);

/** Console commands. @return 0, or a negative error (text in *why). */
int users_add(const char *name, const char *password, bool admin, const char **why);
int users_delete(const char *name, const char **why);
/** The user's own new password: nothing has to be changed at the next login. */
int users_set_password(const char *name, const char *password, const char **why);

/** For the console's listing. */
unsigned users_count(void);
const AuthUser *users_at(unsigned i);

/** Milliseconds the last password check took. */
uint32_t users_last_hash_ms(void);

#endif /* LOKI_USERS_H */
