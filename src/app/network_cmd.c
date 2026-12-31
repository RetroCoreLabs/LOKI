/**************************************************************************
** `network` console command. See network_cmd.h.                          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

#include "network_cmd.h"
#include "wifi_cmd.h"
#include "ndm_link_spi.h"

#define WAIT_MS         10000u   /* a new password takes the S3 about a second  */
#define LINE_MAX_CHARS    160u
#define PASSWORD_MAX       64u

/* Static: too large for the console's stack. */
static ndm_espcfg_cli s_ans;

/* Run one command on the S3 and print what it says.
 * @return true when it was done. */
static bool run(unsigned n, const char *const *words)
{
    TickType_t t0 = xTaskGetTickCount();

    if (!ndm_link_up())
    {
        printf("network: no link to the S3 (see: advanced on, link)\r\n");
        return false;
    }
    if (!ndm_link_cfg_run(n, words))
    {
        printf("network: too long, or another network command is still running\r\n");
        return false;
    }
    for (;;)
    {
        ndm_link_cfg_get(&s_ans);
        if (s_ans.state == NDM_ESPCFG_CLI_ENDED)
            break;
        if (xTaskGetTickCount() - t0 > pdMS_TO_TICKS(WAIT_MS))
        {
            ndm_link_cfg_cancel();
            printf("network: the S3 did not answer. If its program is older than this one: link update\r\n");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    switch (s_ans.status)
    {
    case NDM_ESPCFG_OK:
        printf("%s", s_ans.text);
        return true;
    case NDM_ESPCFG_REFUSED:
        printf("network: not done: %s", s_ans.text);
        return false;
    case NDM_ESPCFG_BUSY:
        printf("network: the S3 is still busy with another command; try again soon\r\n");
        return false;
    case NDM_ESPCFG_LINK_LOST:
        printf("network: the S3 restarted meanwhile\r\n");
        return false;
    default:
        printf("network: the S3 did not understand it. If its program is older than this one: link update\r\n");
        return false;
    }
}

/* ---- help ----------------------------------------------------------------- */

static void help(void)
{
    printf("\r\nThe ESP32-S3 module gives LOKI its network. Everything about it is set here;\r\n"
           "its own USB port is not needed. Join a Wi-Fi network first: wifi help\r\n\r\n"
           "  network                       the whole state\r\n"
           "  network name <name>           LOKI's name on the network\r\n"
           "  network users                 who may log in with telnet, FTP and SFTP\r\n"
           "  network user ...              add and delete users, change passwords\r\n"
           "  network hdlc <line> ...       where each HDLC line goes\r\n"
           "  network restart               restart the S3, so new settings are used\r\n\r\n"
           "More: network help users, network help hdlc, network help name\r\n\r\n");
}

static void help_users(void)
{
    printf("\r\nUsers log in with telnet (port 23), FTP (port 21) and SFTP (port 22, encrypted).\r\n"
           "A user reaches the ND-100's terminal lines. An admin also reaches this console\r\n"
           "and the files on the SD card (FTP and SFTP are for admins only).\r\n"
           "A new board has one user, admin with password admin; it asks for a new\r\n"
           "password at the first telnet login, or set one here.\r\n\r\n"
           "  network users                    the list\r\n"
           "  network user password admin      a new password for admin\r\n"
           "  network user add per             a user who may use the ND-100's terminals\r\n"
           "  network user add kari admin      one who may do everything\r\n"
           "  network user delete per\r\n\r\n"
           "The password is asked for and not shown. All of this works at once, with no\r\n"
           "restart. The last admin cannot be deleted.\r\n\r\n");
}

static void help_hdlc(void)
{
    printf("\r\nAn HDLC controller in LOKI is a line to another ND machine. The S3 carries it\r\n"
           "over the network: one end listens on a port, the other end dials it.\r\n"
           "Line 0 is the first HDLC controller of LOKI's list, line 1 the second\r\n"
           "(see: config, and config help hdlc).\r\n\r\n"
           "Two LOKI cards, one at 192.168.1.50:\r\n"
           "  on that one:   network hdlc 0 listen 5001\r\n"
           "  on the other:  network hdlc 0 dial 192.168.1.50 5001\r\n"
           "  on both:       network restart\r\n\r\n"
           "  network hdlc 0 off               the line goes nowhere\r\n"
           "  network hdlc 0 escape all        also escape the bytes below 20 (hex) on\r\n"
           "                                   the network side (RFC 1662); only when the\r\n"
           "                                   other end needs it. Back: escape none\r\n\r\n"
           "The line can go to an emulator in the same way: the same address and port.\r\n"
           "New settings are used after: network restart\r\n\r\n");
}

static void help_name(void)
{
    printf("\r\nThe name LOKI gives the router when it joins. Many routers show it in their\r\n"
           "list, and some let you use it in place of the address.\r\n\r\n"
           "  network name loki-2\r\n"
           "  network restart\r\n\r\n"
           "1 to 32 letters, digits and hyphens. Two LOKI cards need two names.\r\n\r\n");
}

/* ---- commands ------------------------------------------------------------- */

static bool is(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

/* Twice: a password that is typed unseen and wrong locks its user out. */
static bool ask_password(const char *who, char *pass, unsigned cap)
{
    char again[PASSWORD_MAX + 1u];
    bool same;

    printf("New password for \"%s\" (not shown, ESC stops): ", who);
    fflush(stdout);
    if (!console_read_secret(pass, cap))
    {
        printf("network: nothing changed\r\n");
        return false;
    }
    printf("The same again: ");
    fflush(stdout);
    same = console_read_secret(again, sizeof(again)) && strcmp(pass, again) == 0;
    memset(again, 0, sizeof(again));
    if (!same)
    {
        memset(pass, 0, cap);
        printf("network: not the same; nothing changed\r\n");
    }
    return same;
}

static void user(unsigned n, char **w)
{
    char pass[PASSWORD_MAX + 1u];

    if (n == 4u && is(w[2], "delete"))
    {
        (void)run(3u, (const char *const[]){ "USER", "DEL", w[3] });
    }
    else if ((n == 4u || (n == 5u && is(w[4], "admin"))) && is(w[2], "add"))
    {
        if (ask_password(w[3], pass, sizeof(pass)))
            (void)run(n, (const char *const[]){ "USER", "ADD", w[3], pass, "ADMIN" });
    }
    else if (n == 4u && is(w[2], "password"))
    {
        if (ask_password(w[3], pass, sizeof(pass)))
            (void)run(4u, (const char *const[]){ "USER", "PASSWORD", w[3], pass });
    }
    else
    {
        printf("usage: network user add <name> [admin] | network user password <name> | network user delete <name>\r\n"
               "More: network help users\r\n");
    }
    memset(pass, 0, sizeof(pass));
}

static void hdlc(unsigned n, char **w)
{
    const char *words[NDM_ESPCFG_WORDS_MAX];
    unsigned    i;

    if (n < 4u)
    {
        printf("usage: network hdlc <0..3> off | listen <port> | dial <address> <port> | escape all|none\r\n"
               "More: network help hdlc\r\n");
        return;
    }
    for (i = 1u; i < n; i++)
        words[i - 1u] = w[i];
    if (run(n - 1u, words))
        printf("Restart it with: network restart\r\n");
}

static void help_about(const char *what)
{
    if (is(what, "users") || is(what, "user"))
        help_users();
    else if (is(what, "hdlc"))
        help_hdlc();
    else if (is(what, "name"))
        help_name();
    else
        help();
}

void handle_network(const char *args)
{
    static char line[LINE_MAX_CHARS];
    char       *w[NDM_ESPCFG_WORDS_MAX + 1u] = { "network" };
    unsigned    n = 1u;
    char       *save = NULL, *t;

    if (strlen(args) >= sizeof(line))
    {
        printf("network: too long\r\n");
        return;
    }
    strcpy(line, args);
    for (t = strtok_r(line, " ", &save); t != NULL; t = strtok_r(NULL, " ", &save))
    {
        if (n > NDM_ESPCFG_WORDS_MAX)
        {
            help();
            return;
        }
        w[n++] = t;
    }

    if (n == 1u)
        (void)run(1u, (const char *const[]){ "STATUS" });
    else if (is(w[1], "users") && n == 2u)
        (void)run(1u, (const char *const[]){ "USERS" });
    else if (is(w[1], "user"))
        user(n, w);
    else if (is(w[1], "hdlc"))
        hdlc(n, w);
    else if (is(w[1], "name") && n == 3u)
    {
        if (run(2u, (const char *const[]){ "HOSTNAME", w[2] }))
            printf("Restart it with: network restart\r\n");
    }
    else if (is(w[1], "restart") && n == 2u)
        (void)run(1u, (const char *const[]){ "RESTART" });
    else
        help_about((n >= 3u) ? w[2] : "");
}
