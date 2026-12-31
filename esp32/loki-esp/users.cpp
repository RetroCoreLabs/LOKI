/**************************************************************************
** LOKI ESP32 - telnet users. See users.h.                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>
#include <esp_random.h>
#include <mbedtls/pkcs5.h>

#include "users.h"
#include "libxmsg/auth/auth_hash.h"

static AuthUser s_users[USERS_MAX];
static unsigned s_n;
static uint32_t s_hash_ms;

/* ---- NVS ---------------------------------------------------------------------- */

static bool store_all(void)
{
    static char text[USERS_MAX * (AUTH_LINE_MAX + 1u) + 1u];
    size_t len = 0u;
    unsigned i;
    Preferences p;
    for (i = 0u; i < s_n; i++)
    {
        int n = auth_user_format_line(&s_users[i], &text[len], sizeof(text) - len - 1u);
        if (n < 0)
            return false;
        len += (size_t)n;
        text[len++] = '\n';
    }
    text[len] = '\0';
    if (!p.begin("loki", false))
        return false;
    bool ok = p.putString("users", text) == len;
    p.end();
    return ok;
}

static void load_all(void)
{
    static char text[USERS_MAX * (AUTH_LINE_MAX + 1u) + 1u];
    Preferences p;
    char *line;
    s_n = 0u;
    text[0] = '\0';
    if (p.begin("loki", true))
    {
        p.getString("users", text, sizeof(text));
        p.end();
    }
    line = text;
    while (*line != '\0' && s_n < USERS_MAX)
    {
        char *end = strchr(line, '\n');
        if (end != NULL)
            *end = '\0';
        if (auth_user_parse_line(line, &s_users[s_n]) == 0)
            s_n++;
        if (end == NULL)
            break;
        line = end + 1;
    }
}

static int find(const char *name)
{
    unsigned i;
    for (i = 0u; i < s_n; i++)
        if (strcmp(s_users[i].name, name) == 0)
            return (int)i;
    return -1;
}

/* ---- libxmsg ports --------------------------------------------------------------- */

static int lookup(void *ctx, const char *name, AuthUser *out)
{
    int i = find(name);
    (void)ctx;
    if (i < 0)
        return -1;
    *out = s_users[i];
    return 0;
}

static int save(void *ctx, const AuthUser *u)
{
    int i = find(u->name);
    (void)ctx;
    if (i < 0)
        return -1;
    s_users[i] = *u;
    return store_all() ? 0 : -1;
}

static int random_fill(void *ctx, uint8_t *buf, size_t len)
{
    (void)ctx;
    esp_fill_random(buf, len);       /* hardware RNG; true random once Wi-Fi runs */
    return 0;
}

static int pbkdf2_mbedtls(void *ctx, const uint8_t *pw, size_t pw_len, const uint8_t *salt,
                          size_t salt_len, uint32_t iterations, uint8_t *out, size_t out_len)
{
    uint32_t t0 = millis();
    int rc;
    (void)ctx;
    rc = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256, pw, pw_len, salt, salt_len,
                                       iterations, (uint32_t)out_len, out);
    s_hash_ms = millis() - t0;
    return rc;
}

static const AuthUserStore s_store = { NULL, lookup, save, USERS_ITERATIONS };
static const AuthRandom    s_rng   = { NULL, random_fill };
static const AuthHashPort  s_hash  = { NULL, pbkdf2_mbedtls };

/* ---- public ----------------------------------------------------------------------- */

void users_begin(void)
{
    auth_hash_set_port(&s_hash);
    load_all();
    if (s_n == 0u && auth_user_make_default_admin(&s_users[0], USERS_ITERATIONS, &s_rng) == 0)
    {
        s_n = 1u;
        (void)store_all();
    }
}

const AuthUserStore *users_store(void) { return &s_store; }
const AuthRandom    *users_random(void) { return &s_rng; }
unsigned users_count(void) { return s_n; }
const AuthUser *users_at(unsigned i) { return (i < s_n) ? &s_users[i] : NULL; }
uint32_t users_last_hash_ms(void) { return s_hash_ms; }

int users_add(const char *name, const char *password, bool admin, const char **why)
{
    AuthUser u;
    if (!auth_name_is_valid(name)) { *why = "not a valid name"; return -1; }
    if (find(name) >= 0)          { *why = "already there"; return -2; }
    if (s_n >= USERS_MAX)         { *why = "the list is full"; return -3; }
    if (auth_user_make(&u, name, password, USERS_ITERATIONS, &s_rng) != 0)
    {
        *why = "could not make the record";
        return -4;
    }
    u.level = admin ? AUTH_LEVEL_ADMIN : AUTH_LEVEL_USER;
    s_users[s_n++] = u;
    if (!store_all()) { *why = "NVS did not keep it"; return -5; }
    return 0;
}

int users_delete(const char *name, const char **why)
{
    int i = find(name);
    if (i < 0) { *why = "no such user"; return -1; }
    if (auth_users_is_last_admin(s_users, s_n, name))
    {
        *why = "the last admin cannot go";
        return -2;
    }
    memmove(&s_users[i], &s_users[i + 1], (s_n - (unsigned)i - 1u) * sizeof(AuthUser));
    s_n--;
    if (!store_all()) { *why = "NVS did not keep it"; return -3; }
    return 0;
}

int users_set_password(const char *name, const char *password, const char **why)
{
    AuthUser u;
    int      i = find(name);

    if (i < 0) { *why = "no such user"; return -1; }
    /* A new record, not auth_user_reset_password(): that one asks for another
     * password at the next telnet login, and whoever types here has the board
     * itself. FTP and SFTP take the user at once. */
    if (auth_user_make(&u, s_users[i].name, password, USERS_ITERATIONS, &s_rng) != 0)
    {
        *why = "could not make the record";
        return -2;
    }
    u.level    = s_users[i].level;
    s_users[i] = u;
    if (!store_all()) { *why = "NVS did not keep it"; return -3; }
    return 0;
}
