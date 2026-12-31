/**************************************************************************
** LOKI ESP32 - USB serial console. See console.h.                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <string.h>
#include <stdlib.h>

#include "console.h"
#include "wifi_join.h"
#include "cfg_run.h"

static char                 s_line[160];
static unsigned             s_len;

static void prompt(void) { Serial.print("loki-esp> "); }

void console_begin(bool spi_ok)
{
    Serial.println();
    Serial.println("LOKI ESP32 - HELP lists the commands");
    if (!spi_ok)
        Serial.println("SPI slave did not start: no link to the RP2350");
    prompt();
}

/* Split a line into at most 6 words, in place. A word in double quotes may
 * hold spaces ("my network"). */
static int words(char *l, char **w)
{
    int n = 0;
    while (n < 6)
    {
        char end = ' ';
        while (*l == ' ')
            l++;
        if (*l == '\0')
            break;
        if (*l == '"')
        {
            end = '"';
            l++;
        }
        w[n++] = l;
        while (*l != '\0' && *l != end)
            l++;
        if (*l != '\0')
            *l++ = '\0';
    }
    return n;
}

static bool is(const char *a, const char *b) { return strcasecmp(a, b) == 0; }

static void run(char *l)
{
    static char out[NDM_ESPCFG_TEXT_MAX + 1u];
    char *w[6];
    int n = words(l, w);
    if (n == 0)
        return;
    if (is(w[0], "WIFI") && n >= 2)
        Serial.println(wifi_try(w[1], (n >= 3) ? w[2] : "")
                           ? "trying it; stored once it has joined"
                           : "busy, or the name or password is too long");
    else if (is(w[0], "HELP"))
        Serial.println("STATUS | WIFI <ssid> <password> (\"...\" around spaces) | HOSTNAME <name> | HDLC ... | USERS | USER ... | RESTART\r\n"
                       "All of it can be set from LOKI's own console too: wifi, network");
    else
    {
        out[0] = '\0';
        (void)cfg_run((unsigned)n, w, out, sizeof(out));
        Serial.print(out);
    }
}

void console_poll(void)
{
    while (Serial.available() > 0)
    {
        int c = Serial.read();
        if (c == '\r' || c == '\n')
        {
            Serial.println();
            s_line[s_len] = '\0';
            run(s_line);
            memset(s_line, 0, sizeof(s_line));        /* passwords do not linger */
            s_len = 0u;
            prompt();
        }
        else if ((c == 8 || c == 127) && s_len > 0u)
        {
            s_len--;
            Serial.print("\b \b");
        }
        else if (c >= 32 && c < 127 && s_len < sizeof(s_line) - 1u)
        {
            s_line[s_len++] = (char)c;
            Serial.write((uint8_t)c);
        }
    }
}
