/**************************************************************************
** LOKI ESP32 - SFTP. See sftp.h.                                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <string.h>

#include <fcntl.h>
#include <lwip/sockets.h>
#include <freertos/stream_buffer.h>

#include <libssh_esp32.h>
#include <libssh/libssh.h>
#include <libssh/server.h>

#include "sftp.h"
#include "ftp.h"
#include "users.h"
#include "ndm_sftp.h"

#define SFTP_PORT          22u
#define SSH_STACK       24576u
#define BUFFER           8192u      /* each way                                */
#define LOGIN_TRIES         3u
#define LOGIN_DELAY_MS   1000u      /* before the answer to a wrong password   */
#define LOGIN_S            30L      /* for each step until SFTP begins         */
#define STALL_S           120L      /* a PC that takes nothing                 */
#define PASSWORD_MAX       64u

typedef enum { FREE = 0, RUNNING, LETTING_GO } sftp_step;
typedef enum { ASK_NOTHING = 0, ASK_LOGIN, ASK_BEGIN } sftp_ask;

/* Shared with the task. A question: the task writes what goes with it, then
 * s_ask; the loop writes s_yes, then clears s_ask. */
static std::atomic<uint8_t>  s_ask;
static std::atomic<bool>     s_yes, s_quit, s_over;
static char                  s_name[AUTH_NAME_MAX + 1u], s_pass[PASSWORD_MAX + 1u];
static StreamBufferHandle_t  s_in, s_out;
static int                   s_fd;
static char                  s_key[512];        /* the private key, as libssh writes it */
static char                  s_print[64];       /* its fingerprint                      */
static std::atomic<bool>     s_key_ok;
static std::atomic<unsigned> s_spare;           /* stack the last connection never used */

/* The loop's own. */
static int           s_listen = -1;
static sftp_step     s_step;
static ndm_sftp     *s_sftp;
static ndm_file_cli *s_file;
static uint8_t       s_piece[1460];
static size_t        s_off, s_len;
static char          s_who[24];

/* ---- the task ------------------------------------------------------------------- */

static bool ask(sftp_ask what)
{
    s_ask.store((uint8_t)what);
    while (s_ask.load() != ASK_NOTHING)
        vTaskDelay(pdMS_TO_TICKS(5));
    return s_yes.load();
}

/* One login by password. @return true: this user may see the card. */
static bool login_ok(ssh_message m)
{
    const char *name = ssh_message_auth_user(m);
    const char *pass = ssh_message_auth_password(m);
    bool        ok;

    if (name == NULL || pass == NULL || strlen(name) >= sizeof(s_name) || strlen(pass) >= sizeof(s_pass))
        return false;
    strcpy(s_name, name);
    strcpy(s_pass, pass);
    ok = ask(ASK_LOGIN);
    memset(s_pass, 0, sizeof(s_pass));
    return ok;
}

/* From the first word to "start SFTP". @return the channel, NULL: no. */
static ssh_channel wait_for_sftp(ssh_session ses)
{
    ssh_channel ch       = NULL;
    bool        in       = false, begun = false;
    unsigned    wrong    = 0u, asked = 0u;
    ssh_message m;

    ssh_set_auth_methods(ses, SSH_AUTH_METHOD_PASSWORD);
    while (!begun && wrong < LOGIN_TRIES && asked++ < 32u && !s_quit.load()
           && (m = ssh_message_get(ses)) != NULL)
    {
        int  type = ssh_message_type(m), sub = ssh_message_subtype(m);
        bool done = false;

        if (!in && type == SSH_REQUEST_AUTH)
        {
            if (sub == SSH_AUTH_METHOD_PASSWORD)
            {
                in = login_ok(m);
                if (in)
                    done = ssh_message_auth_reply_success(m, 0) == SSH_OK;
                else
                {
                    wrong++;
                    vTaskDelay(pdMS_TO_TICKS(LOGIN_DELAY_MS));
                }
            }
            if (!done)
                ssh_message_auth_set_methods(m, SSH_AUTH_METHOD_PASSWORD);
        }
        else if (type == SSH_REQUEST_SERVICE)
            done = ssh_message_service_reply_success(m) == SSH_OK;
        else if (in && ch == NULL && type == SSH_REQUEST_CHANNEL_OPEN && sub == SSH_CHANNEL_SESSION)
        {
            ch   = ssh_message_channel_request_open_reply_accept(m);
            done = ch != NULL;
        }
        else if (ch != NULL && type == SSH_REQUEST_CHANNEL && sub == SSH_CHANNEL_REQUEST_SUBSYSTEM
                 && strcmp(ssh_message_channel_request_subsystem(m), "sftp") == 0 && ask(ASK_BEGIN))
        {
            begun = true;
            done  = ssh_message_channel_request_reply_success(m) == SSH_OK;
        }
        if (!done)
            (void)ssh_message_reply_default(m);     /* no shell, no scp, nothing else */
        ssh_message_free(m);
    }
    return begun ? ch : NULL;
}

static void move_bytes(ssh_channel ch)
{
    static uint8_t buf[2048];
    int            n;

    while (!s_quit.load() && ssh_channel_is_open(ch) && !ssh_channel_is_eof(ch))
    {
        size_t room = xStreamBufferSpacesAvailable(s_in);
        size_t out  = xStreamBufferReceive(s_out, buf, sizeof(buf), 0);

        if (out != 0u && ssh_channel_write(ch, buf, (uint32_t)out) != (int)out)
            return;
        if (room > sizeof(buf))
            room = sizeof(buf);
        if (room == 0u)                         /* the card is slower: TCP holds the PC back */
        {
            if (out == 0u)
                vTaskDelay(pdMS_TO_TICKS(2));
            continue;
        }
        n = ssh_channel_read_timeout(ch, buf, (uint32_t)room, 0, (out != 0u) ? 0 : 5);
        if (n > 0)
            (void)xStreamBufferSend(s_in, buf, (size_t)n, portMAX_DELAY);   /* there is room */
        else if (n < 0 && n != SSH_AGAIN)
            return;
    }
}

/* "Ended well", or scp calls a good copy a failure; then the PC hangs up. */
static void goodbye(ssh_session ses, ssh_channel ch)
{
    long        wait  = 2L;
    uint32_t    since = millis();
    ssh_message m;

    (void)ssh_channel_request_send_exit_status(ch, 0);
    (void)ssh_channel_send_eof(ch);
    (void)ssh_channel_close(ch);
    (void)ssh_options_set(ses, SSH_OPTIONS_TIMEOUT, &wait);
    while (millis() - since < 2000u && (m = ssh_message_get(ses)) != NULL)
    {
        (void)ssh_message_reply_default(m);
        ssh_message_free(m);
    }
}

static void serve(void)
{
    ssh_bind    b   = ssh_bind_new();
    ssh_session ses = ssh_new();
    ssh_key     key = NULL;
    ssh_channel ch;
    long        wait = LOGIN_S;
    bool        have = false;

    if (b != NULL && ses != NULL
        && ssh_pki_import_privkey_base64(s_key, NULL, NULL, NULL, &key) == SSH_OK
        && ssh_bind_options_set(b, SSH_BIND_OPTIONS_IMPORT_KEY, key) == SSH_OK)     /* b has it now */
        have = ssh_bind_accept_fd(b, ses, s_fd) == SSH_OK;
    if (!have)
        close(s_fd);
    else
    {
        (void)ssh_options_set(ses, SSH_OPTIONS_TIMEOUT, &wait);
        if (ssh_handle_key_exchange(ses) == SSH_OK && (ch = wait_for_sftp(ses)) != NULL)
        {
            wait = STALL_S;
            (void)ssh_options_set(ses, SSH_OPTIONS_TIMEOUT, &wait);
            move_bytes(ch);
            goodbye(ses, ch);
        }
        ssh_disconnect(ses);
    }
    if (ses != NULL)
        ssh_free(ses);
    if (b != NULL)
        ssh_bind_free(b);
}

static void ssh_task(void *arg)
{
    (void)arg;
    serve();
    s_spare = (unsigned)uxTaskGetStackHighWaterMark(NULL);
    s_over.store(true);
    vTaskDelete(NULL);
}

/* Read the key, or make it on the first start. */
static void key_task(void *arg)
{
    Preferences    p;
    ssh_key        key  = NULL;
    char          *text = NULL;
    unsigned char *hash = NULL;
    size_t         n    = 0u;

    (void)arg;
    if (p.begin("loki-ssh", false))
    {
        if (p.getString("key", s_key, sizeof(s_key)) == 0u
            || ssh_pki_import_privkey_base64(s_key, NULL, NULL, NULL, &key) != SSH_OK)
        {
            key = NULL;
            if (ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key) == SSH_OK
                && ssh_pki_export_privkey_base64(key, NULL, NULL, NULL, &text) == SSH_OK
                && strlen(text) < sizeof(s_key) && p.putString("key", text) == strlen(text))
                strcpy(s_key, text);
            else
                s_key[0] = '\0';
        }
        p.end();
    }
    if (s_key[0] != '\0' && ssh_get_publickey_hash(key, SSH_PUBLICKEY_HASH_SHA256, &hash, &n) == 0)
    {
        char *print = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, hash, n);

        if (print != NULL)
            snprintf(s_print, sizeof(s_print), "%s", print);
        ssh_string_free_char(print);
        s_key_ok.store(true);
    }
    ssh_clean_pubkey_hash(&hash);
    ssh_string_free_char(text);
    ssh_key_free(key);
    vTaskDelete(NULL);
}

/* ---- the loop -------------------------------------------------------------------- */

void sftp_begin(void)
{
    struct sockaddr_in at;

    libssh_begin();
    s_sftp = (ndm_sftp *)calloc(1u, sizeof(*s_sftp));
    if (s_sftp == NULL || xTaskCreate(key_task, "ssh-key", SSH_STACK, NULL, 1, NULL) != pdPASS)
        return;
    memset(&at, 0, sizeof(at));
    at.sin_family      = AF_INET;
    at.sin_port        = htons(SFTP_PORT);
    at.sin_addr.s_addr = htonl(INADDR_ANY);
    s_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (s_listen >= 0
        && (bind(s_listen, (struct sockaddr *)&at, sizeof(at)) != 0 || listen(s_listen, 1) != 0
            || fcntl(s_listen, F_SETFL, O_NONBLOCK) != 0))
    {
        close(s_listen);
        s_listen = -1;
    }
}

void sftp_status(char *buf, unsigned cap)
{
    snprintf(buf, cap, "%s  key %s", (s_listen < 0) ? "not running" : (s_step == FREE) ? "nobody" : s_who,
             s_key_ok.load() ? s_print : "(not made yet)");
}

unsigned sftp_stack_spare(void)
{
    return s_spare.load();
}

static void let_in(void)
{
    struct sockaddr_in from;
    socklen_t          n  = sizeof(from);
    int                fd = accept(s_listen, (struct sockaddr *)&from, &n);
    int                on = 1;

    if (fd < 0)
        return;
    s_in  = xStreamBufferCreate(BUFFER, 1u);
    s_out = xStreamBufferCreate(BUFFER, 1u);
    s_fd  = fd;
    s_ask.store(ASK_NOTHING);
    s_quit.store(false);
    s_over.store(false);
    s_file = NULL;
    s_off  = s_len = 0u;
    (void)setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on));
    inet_ntoa_r(from.sin_addr, s_who, sizeof(s_who));
    if (s_in != NULL && s_out != NULL && xTaskCreate(ssh_task, "ssh", SSH_STACK, NULL, 1, NULL) == pdPASS)
    {
        s_step = RUNNING;
        return;
    }
    close(fd);
    if (s_in != NULL)
        vStreamBufferDelete(s_in);
    if (s_out != NULL)
        vStreamBufferDelete(s_out);
}

static void answer(uint32_t now)
{
    AuthUser u;
    bool     yes = false;

    if (s_ask.load() == ASK_LOGIN)
    {
        yes = auth_user_verify_get(users_store(), s_name, s_pass, &u) && !u.must_change
              && u.level == AUTH_LEVEL_ADMIN;
        memset(&u, 0, sizeof(u));
    }
    else
    {
        s_file = ftp_file_take();               /* none while somebody uses FTP */
        if (s_file != NULL)
        {
            ndm_sftp_init(s_sftp, s_file);
            yes = ndm_sftp_connect(s_sftp, now);
        }
    }
    s_yes.store(yes);
    s_ask.store(ASK_NOTHING);
}

static void bytes(uint32_t now)
{
    uint8_t out[1460];

    for (unsigned i = 0u; i < 4u; i++)          /* the loop has more to do */
    {
        size_t room = xStreamBufferSpacesAvailable(s_out);

        if (s_off == s_len)
        {
            s_off = 0u;
            s_len = xStreamBufferReceive(s_in, s_piece, sizeof(s_piece), 0);
        }
        s_off += ndm_sftp_input(s_sftp, &s_piece[s_off], s_len - s_off, now);
        ndm_sftp_poll(s_sftp, now);
        if (room != 0u)
        {
            size_t n = ndm_sftp_output(s_sftp, out, (room < sizeof(out)) ? room : sizeof(out), now);

            if (n != 0u)
                (void)xStreamBufferSend(s_out, out, n, 0);
        }
    }
    if (ndm_sftp_closing(s_sftp) && xStreamBufferIsEmpty(s_out))
        s_quit.store(true);
}

void sftp_poll(uint32_t now)
{
    if (s_step == FREE)
    {
        if (s_listen >= 0 && s_key_ok.load())
            let_in();
        return;
    }
    if (s_step == RUNNING)
    {
        if (s_ask.load() != ASK_NOTHING)
            answer(now);
        if (s_file != NULL)
            bytes(now);
        if (!s_over.load())
            return;
        vStreamBufferDelete(s_in);              /* the task is through with them */
        vStreamBufferDelete(s_out);
        s_in = s_out = NULL;
        if (s_file != NULL)
            ndm_sftp_hangup(s_sftp);
        s_step = LETTING_GO;
    }
    if (s_file != NULL)
    {
        ndm_sftp_poll(s_sftp, now);
        if (!ndm_sftp_idle(s_sftp))
            return;                             /* the card closes its file */
        ftp_file_give_back();
        s_file = NULL;
    }
    s_step = FREE;
}
