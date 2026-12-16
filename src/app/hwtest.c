/**************************************************************************
** HWTEST - bench test of a freshly built LOKI board (console `hwtest`)  **
**                                                                        **
** FOR THE BENCH ONLY. Never run the drive tests with the card in a       **
** running ND: they put levels on BD0-23 and on the control lines.        **
**                                                                        **
** Safety rules this file keeps:                                          **
**   - built only for the LOKI board and only when no real-pins bus back  **
**     end (NDM_ENABLE_BUSGPIO / NDM_BUS_PIO) is in the firmware: then    **
**     nothing else owns these pins (CMake enforces it);                  **
**   - an `advanced` command, and every test that DRIVES anything needs   **
**     `hwtest bench` once per boot;                                      **
**   - no pin is touched until a test runs. Each test sets the pins to    **
**     their safe levels first (level before direction, as nd_bus_gpio.c  **
**     does) and releases them all to inputs at the end, where the        **
**     board's resistors hold the same safe levels: BD drivers off, input **
**     latches off, no latch strobe, control lines released, BINT outputs **
**     off, daisy chains passing;                                         **
**   - DBUS is an output only while an output latch or U16 is loaded, and **
**     no input latch is enabled at that moment;                          **
**   - drives that are held (bd, assert, int, daisy) stop after at most   **
**     30 s or at any key.                                                **
**                                                                        **
** Polarity (nd_bus_pins.h): bus inputs reach the GPIO through a 74LVC14  **
** inverter, 1 = asserted. Control outputs: GPIO 0 = asserted. BD is not  **
** inverted: what goes into the output latches is the bus level.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "FreeRTOS.h"
#include "task.h"

#include "nd_bus_pins.h"
#include "hwtest.h"

#define HOLD_DEFAULT_S   5u
#define HOLD_MAX_S       30u

static bool s_bench;      /* `hwtest bench` given since boot */

/* ---- board map (from the rev1 netlist) ---------------------------------- */

/* J1 (DIN 41612 C) pin of each BD bit: even bits row C, odd bits row A,
 * BD16-23 row B. */
static const char *const BD_J1[24] = {
    "C3", "A3", "C4", "A4", "C5", "A5", "C6", "A6",
    "C7", "A7", "C8", "A8", "C9", "A9", "C10", "A10",
    "B3", "B4", "B5", "B6", "B7", "B8", "B9", "B10"
};

typedef struct
{
    const char *name;
    unsigned    pin;
    const char *j1;
    const char *j8;       /* Logic16 header pin, "-" if not on J8 */
} in_line;

static const in_line INPUTS[] = {
    { "BAPR",    NDB_PIN_BAPR_IN,    "A20", "18" },
    { "BIOXE",   NDB_PIN_BIOXE_IN,   "C19", "15" },
    { "BDAP",    NDB_PIN_BDAP_IN,    "C18", "12" },
    { "BDRY",    NDB_PIN_BDRY_IN,    "A19", "13" },
    { "BMEM",    NDB_PIN_BMEM_IN,    "C20", "16" },
    { "BINACK",  NDB_PIN_BINACK_IN,  "B19", "-"  },
    { "BMCL",    NDB_PIN_BMCL_IN,    "B20", "17" },
    { "BINPUT",  NDB_PIN_BINPUT_IN,  "A18", "14" },
    { "INGRANT", NDB_PIN_INGRANT_IN, "A23", "-"  },
    { "INIDENT", NDB_PIN_INIDENT_IN, "A22", "-"  },
    { "BERROR",  NDB_PIN_BERROR_IN,  "B21", "-"  },
};
#define INPUT_COUNT (sizeof(INPUTS) / sizeof(INPUTS[0]))

typedef struct
{
    const char *name;
    unsigned    out;      /* GPIO, 0 = asserted                            */
    int         in;       /* GPIO reading the same bus line back, -1: none */
    const char *j1;
    const char *j8;
} ctl_line;

static const ctl_line CONTROLS[] = {
    { "BAPR",   NDB_PIN_BAPR_OUT,   (int)NDB_PIN_BAPR_IN,   "A20", "18" },
    { "BDRY",   NDB_PIN_BDRY_OUT,   (int)NDB_PIN_BDRY_IN,   "A19", "13" },
    { "BINPUT", NDB_PIN_BINPUT_OUT, (int)NDB_PIN_BINPUT_IN, "A18", "14" },
    { "BDAP",   NDB_PIN_BDAP_OUT,   (int)NDB_PIN_BDAP_IN,   "C18", "12" },
    { "BREQ",   NDB_PIN_BREQ_OUT,   -1,                     "C12", "1"  },
};
#define CONTROL_COUNT (sizeof(CONTROLS) / sizeof(CONTROLS[0]))

static const char *const BINT_J1[4] = { "A15", "C15", "A16", "C16" };
static const char *const BINT_J8[4] = { "2", "3", "4", "5" };

/* Pins a test drives (released to inputs afterwards). */
static const unsigned OUT_PINS[] = {
    NDB_PIN_OE_IN_0, NDB_PIN_OE_IN_1, NDB_PIN_OE_IN_2,
    NDB_PIN_LE_OUT_0, NDB_PIN_LE_OUT_1, NDB_PIN_LE_OUT_2,
    NDB_PIN_BD_OE_BUS,
    NDB_PIN_BAPR_OUT, NDB_PIN_BDRY_OUT, NDB_PIN_BINPUT_OUT, NDB_PIN_BDAP_OUT, NDB_PIN_BREQ_OUT,
    NDB_PIN_OE_INT, NDB_PIN_LE_INT,
    NDB_PIN_OE_DAISY_GRANT, NDB_PIN_OE_DAISY_IDENT,
};
#define OUT_PIN_COUNT (sizeof(OUT_PINS) / sizeof(OUT_PINS[0]))

/* ---- small helpers ------------------------------------------------------- */

static bool key_pressed(void)
{
    return getchar_timeout_us(0) != PICO_ERROR_TIMEOUT;
}

/* Wait `seconds`, printing nothing; true if a key ended it early. */
static bool hold(unsigned seconds)
{
    unsigned ms;

    for (ms = 0u; ms < seconds * 1000u; ms += 10u)
    {
        if (key_pressed())
        {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

static unsigned parse_seconds(const char *s)
{
    long v;

    if (s == NULL)
    {
        return HOLD_DEFAULT_S;
    }
    v = strtol(s, NULL, 0);
    if (v < 1)
    {
        v = 1;
    }
    if (v > (long)HOLD_MAX_S)
    {
        v = (long)HOLD_MAX_S;
    }
    return (unsigned)v;
}

/* Split a copy of the argument line into at most `max` words. */
static int split(char *buf, char *word[], int max)
{
    int n = 0;
    char *p = strtok(buf, " \t");

    while (p != NULL && n < max)
    {
        word[n++] = p;
        p = strtok(NULL, " \t");
    }
    return n;
}

static void init_in(unsigned pin)
{
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);
}

/* Level BEFORE direction, so the pin never glitches to the wrong level. */
static void init_out(unsigned pin, int level)
{
    gpio_init(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
}

static void dbus_in(void)
{
    unsigned g;

    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
    {
        gpio_set_dir(g, GPIO_IN);
    }
}

static void dbus_out(uint8_t value)
{
    unsigned g;

    gpio_put_masked(NDB_DBUS_MASK, ((uint32_t)value) << NDB_PIN_DBUS_BASE);
    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
    {
        gpio_set_dir(g, GPIO_OUT);
    }
}

static uint8_t dbus_get(void)
{
    return (uint8_t)((gpio_get_all() >> NDB_PIN_DBUS_BASE) & 0xFFu);
}

static void inputs_init(void)
{
    unsigned i;

    for (i = 0u; i < INPUT_COUNT; i++)
    {
        init_in(INPUTS[i].pin);
    }
}

/* Write one byte into U16 (BINT mask bits 0-3, CAPTURE bit 5). LE_INT rests
 * HIGH; U16 takes DBUS on the rising edge that ends the LOW pulse. */
static void u16_write(uint8_t value)
{
    dbus_out(value);
    busy_wait_us(1);
    gpio_put(NDB_PIN_LE_INT, 0);
    busy_wait_us(1);
    gpio_put(NDB_PIN_LE_INT, 1);
    busy_wait_us(1);
    dbus_in();
}

/* Every pin a test uses, at its safe level, in the order nd_bus_gpio.c uses:
 * U16's outputs stay off until it holds 0. */
static void pins_take(void)
{
    unsigned g;

    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
    {
        init_in(g);
    }
    inputs_init();
    init_out(NDB_PIN_OE_IN_0, 1);
    init_out(NDB_PIN_OE_IN_1, 1);
    init_out(NDB_PIN_OE_IN_2, 1);
    init_out(NDB_PIN_LE_OUT_0, 0);
    init_out(NDB_PIN_LE_OUT_1, 0);
    init_out(NDB_PIN_LE_OUT_2, 0);
    init_out(NDB_PIN_BD_OE_BUS, 1);
    init_out(NDB_PIN_BAPR_OUT, 1);
    init_out(NDB_PIN_BDRY_OUT, 1);
    init_out(NDB_PIN_BINPUT_OUT, 1);
    init_out(NDB_PIN_BDAP_OUT, 1);
    init_out(NDB_PIN_BREQ_OUT, 1);
    init_out(NDB_PIN_OE_INT, 1);
    init_out(NDB_PIN_LE_INT, 1);
    u16_write(0u);
    init_out(NDB_PIN_OE_DAISY_GRANT, 0);
    init_out(NDB_PIN_OE_DAISY_IDENT, 0);
}

/* Safe levels first, then every pin back to an input: the board's resistors
 * hold the same levels (R3 BD_OE up, R7-R9 OE_IN up, R4-R6 LE_OUT down,
 * 10 k up on the control drives, R11 OE_INT up, Olimex 2.2 k up on LE_INT,
 * pull-downs on the daisy /OE). No pin changes level on release. */
static void pins_release(void)
{
    unsigned i;

    gpio_put(NDB_PIN_OE_INT, 1);
    gpio_put(NDB_PIN_BD_OE_BUS, 1);
    gpio_put(NDB_PIN_OE_IN_0, 1);
    gpio_put(NDB_PIN_OE_IN_1, 1);
    gpio_put(NDB_PIN_OE_IN_2, 1);
    for (i = 0u; i < CONTROL_COUNT; i++)
    {
        gpio_put(CONTROLS[i].out, 1);
    }
    gpio_put(NDB_PIN_OE_DAISY_GRANT, 0);
    gpio_put(NDB_PIN_OE_DAISY_IDENT, 0);
    dbus_in();
    for (i = 0u; i < OUT_PIN_COUNT; i++)
    {
        gpio_set_dir(OUT_PINS[i], GPIO_IN);
    }
}

/* Load the three output latches (U7-U9) with a 24-bit value. */
static void out_latches_load(uint32_t value)
{
    static const unsigned LE[3] = { NDB_PIN_LE_OUT_0, NDB_PIN_LE_OUT_1, NDB_PIN_LE_OUT_2 };
    unsigned lane;

    for (lane = 0u; lane < 3u; lane++)
    {
        dbus_out((uint8_t)(value >> (8u * lane)));
        busy_wait_us(1);
        gpio_put(LE[lane], 1);           /* rising edge loads the latch */
        busy_wait_us(1);
        gpio_put(LE[lane], 0);
    }
    dbus_in();
}

/* Read the three input latches (U1-U3), one /OE at a time. */
static uint32_t in_latches_read(void)
{
    static const unsigned OE[3] = { NDB_PIN_OE_IN_0, NDB_PIN_OE_IN_1, NDB_PIN_OE_IN_2 };
    uint32_t value = 0u;
    unsigned lane;

    dbus_in();
    for (lane = 0u; lane < 3u; lane++)
    {
        gpio_put(OE[lane], 0);
        busy_wait_us(1);
        value |= (uint32_t)dbus_get() << (8u * lane);
        gpio_put(OE[lane], 1);
        busy_wait_us(1);
    }
    return value;
}

/* Re-clock U1-U3 with what is on BD now: CAPTURE (U16 bit 5) 0 -> 1 -> 0.
 * Needs U16's outputs on (OE_INT low) and BAPR_IN not changing. */
static void capture(void)
{
    u16_write(NDB_INTLATCH_CAPTURE);
    u16_write(0u);
}

static bool need_bench(void)
{
    if (!s_bench)
    {
        printf("hwtest: this test drives the board. Give 'hwtest bench' first (bench only).\r\n");
        return false;
    }
    return true;
}

/* ---- tests ---------------------------------------------------------------- */

static void print_inputs(void)
{
    unsigned i;

    printf("  input    GPIO  J1    J8   level\r\n");
    for (i = 0u; i < INPUT_COUNT; i++)
    {
        int v = gpio_get(INPUTS[i].pin) ? 1 : 0;

        printf("  %-8s %4u  %-4s  %-3s  %d  %s\r\n", INPUTS[i].name, INPUTS[i].pin,
               INPUTS[i].j1, INPUTS[i].j8, v, v ? "asserted (line low)" : "released (line high)");
    }
}

static uint32_t inputs_word(void)
{
    uint32_t w = 0u;
    unsigned i;

    for (i = 0u; i < INPUT_COUNT; i++)
    {
        if (gpio_get(INPUTS[i].pin))
        {
            w |= 1u << i;
        }
    }
    return w;
}

static void test_pins(void)
{
    inputs_init();
    print_inputs();
    printf("  An open (floating) bus line reads anything: put 1 k to 5 V on the J1 pin for a\r\n"
           "  defined 'released', short it to GND for 'asserted'.\r\n");
}

static void test_watch(void)
{
    uint32_t last;
    unsigned i;

    inputs_init();
    last = inputs_word();
    printf("hwtest watch: prints each change of the bus inputs; any key stops.\r\n");
    print_inputs();
    while (!key_pressed())
    {
        uint32_t now = inputs_word();
        uint32_t diff = now ^ last;

        if (diff != 0u)
        {
            for (i = 0u; i < INPUT_COUNT; i++)
            {
                if (diff & (1u << i))
                {
                    printf("  %-8s (J1 %s) -> %s\r\n", INPUTS[i].name, INPUTS[i].j1,
                           (now & (1u << i)) ? "asserted" : "released");
                }
            }
            last = now;
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    printf("hwtest watch: stopped.\r\n");
}

/* Drive a 24-bit value onto BD0-23 and hold it, for a meter or the analyser. */
static void test_bd(const char *value_text, const char *seconds_text)
{
    uint32_t value;
    unsigned seconds = parse_seconds(seconds_text);
    unsigned bit;

    if (!need_bench())
    {
        return;
    }
    if (value_text == NULL)
    {
        printf("usage: hwtest bd <value, e.g. 0x123456> [seconds]\r\n");
        return;
    }
    value = (uint32_t)strtoul(value_text, NULL, 0) & 0xFFFFFFu;

    pins_take();
    out_latches_load(value);
    gpio_put(NDB_PIN_BD_OE_BUS, 0);
    printf("hwtest bd: BD0-23 = 0x%06lx for %u s (any key stops). Expected at J1:\r\n",
           (unsigned long)value, seconds);
    for (bit = 0u; bit < 24u; bit++)
    {
        printf("  BD%-2u J1-%-4s %s%s", bit, BD_J1[bit],
               (value & (1u << bit)) ? "HIGH" : "low ", ((bit % 4u) == 3u) ? "\r\n" : "    ");
    }
    printf("  (HIGH = about 3.3 V with no backplane termination, low = about 0 V)\r\n");
    (void)hold(seconds);
    pins_release();
    printf("hwtest bd: drivers off, pins released.\r\n");
}

/* BD loopback: output latches -> BD drivers -> BD lines -> input latches.
 * Needs nothing on J1 except a quiet BAPR line (1 k to 5 V on J1 A20). */
static bool test_loop(void)
{
    uint32_t patterns[64];
    unsigned count = 0u;
    unsigned i;
    unsigned fails = 0u;
    uint32_t ok_high = 0u;      /* bits seen correctly at 1 */
    uint32_t ok_low = 0u;       /* bits seen correctly at 0 */
    uint32_t bad_any = 0u;
    int bapr_before;
    bool bapr_moved = false;

    if (!need_bench())
    {
        return false;
    }

    patterns[count++] = 0x000000u;
    patterns[count++] = 0xFFFFFFu;
    patterns[count++] = 0x555555u;
    patterns[count++] = 0xAAAAAAu;
    for (i = 0u; i < 24u; i++)
    {
        patterns[count++] = 1u << i;
    }
    for (i = 0u; i < 24u; i++)
    {
        patterns[count++] = 0xFFFFFFu & ~(1u << i);
    }

    pins_take();
    inputs_init();
    gpio_put(NDB_PIN_OE_INT, 0);        /* U16 holds 0: BINT released, CAPTURE usable */
    bapr_before = gpio_get(NDB_PIN_BAPR_IN) ? 1 : 0;

    printf("hwtest loop: %u patterns through U7-U9 -> U4/U5 -> BD -> U1-U3\r\n", count);
    for (i = 0u; i < count; i++)
    {
        uint32_t want = patterns[i];
        uint32_t got;

        out_latches_load(want);
        gpio_put(NDB_PIN_BD_OE_BUS, 0);
        busy_wait_us(2);
        capture();
        got = in_latches_read();
        gpio_put(NDB_PIN_BD_OE_BUS, 1);

        if ((gpio_get(NDB_PIN_BAPR_IN) ? 1 : 0) != bapr_before)
        {
            bapr_moved = true;
        }
        ok_high |= want & got;
        ok_low |= ~want & ~got & 0xFFFFFFu;
        if (got != want)
        {
            bad_any |= got ^ want;
            if (fails < 8u)
            {
                printf("  FAIL wrote 0x%06lx read 0x%06lx (diff 0x%06lx)\r\n",
                       (unsigned long)want, (unsigned long)got, (unsigned long)(got ^ want));
            }
            fails++;
        }
        busy_wait_us(20);
    }
    pins_release();

    if (bapr_moved)
    {
        printf("  WARNING: BAPR_IN changed during the test, so the latch clock was not\r\n"
               "  quiet and the result is not reliable: put 1 k to 5 V on J1 A20 (BAPR).\r\n");
    }
    if (fails == 0u)
    {
        printf("hwtest loop: PASS (%u/%u patterns)\r\n", count, count);
        return true;
    }
    printf("hwtest loop: FAIL (%u of %u patterns wrong). Bits:\r\n", fails, count);
    for (i = 0u; i < 24u; i++)
    {
        uint32_t m = 1u << i;

        if ((bad_any & m) == 0u)
        {
            continue;
        }
        printf("  BD%-2u J1-%-4s %s\r\n", i, BD_J1[i],
               ((ok_high & m) == 0u) ? "never reads 1: stuck low, open, or driver/latch fault" :
               ((ok_low & m) == 0u)  ? "never reads 0: stuck high or open input" :
                                       "wrong in some patterns: shorted to a neighbour bit?");
    }
    return false;
}

/* Control-line loopback: GPIO -> U12 -> MOSFET -> bus line -> U10/U11 -> GPIO.
 * Needs a pull-up (1 k to 5 V) on each J1 pin, as the backplane would give. */
static bool test_ctl(void)
{
    unsigned i;
    unsigned fails = 0u;

    if (!need_bench())
    {
        return false;
    }
    pins_take();
    printf("hwtest ctl: control lines (needs 1 k to 5 V on each J1 pin listed)\r\n");
    for (i = 0u; i < CONTROL_COUNT; i++)
    {
        const ctl_line *c = &CONTROLS[i];
        int released;
        int asserted;

        if (c->in < 0)
        {
            continue;
        }
        gpio_put(c->out, 1);
        vTaskDelay(pdMS_TO_TICKS(2));
        released = gpio_get((unsigned)c->in) ? 1 : 0;
        gpio_put(c->out, 0);
        vTaskDelay(pdMS_TO_TICKS(2));
        asserted = gpio_get((unsigned)c->in) ? 1 : 0;
        gpio_put(c->out, 1);

        if (released == 0 && asserted == 1)
        {
            printf("  %-6s J1-%-4s PASS\r\n", c->name, c->j1);
        }
        else
        {
            fails++;
            printf("  %-6s J1-%-4s FAIL  released reads %d (want 0), asserted reads %d (want 1)%s\r\n",
                   c->name, c->j1, released, asserted,
                   (released != 0) ? "  - pull-up missing?" : "");
        }
    }
    pins_release();
    printf("  BREQ (J1-C12, J8-1) and BINT10-13 have no read-back: use 'hwtest assert BREQ'\r\n"
           "  and 'hwtest int' with a meter or the Logic16.\r\n");
    printf("hwtest ctl: %s\r\n", (fails == 0u) ? "PASS" : "FAIL");
    return fails == 0u;
}

/* Hold one control line asserted, for a meter or the analyser. */
static void test_assert(const char *name, const char *seconds_text)
{
    unsigned seconds = parse_seconds(seconds_text);
    unsigned i;

    if (!need_bench())
    {
        return;
    }
    for (i = 0u; i < CONTROL_COUNT; i++)
    {
        if (name != NULL && strcasecmp(name, CONTROLS[i].name) == 0)
        {
            break;
        }
    }
    if (i == CONTROL_COUNT)
    {
        printf("usage: hwtest assert BAPR|BDRY|BINPUT|BDAP|BREQ [seconds]\r\n");
        return;
    }
    pins_take();
    gpio_put(CONTROLS[i].out, 0);
    printf("hwtest assert: %s pulled low at J1-%s / J8-%s for %u s (any key stops)\r\n",
           CONTROLS[i].name, CONTROLS[i].j1, CONTROLS[i].j8, seconds);
    (void)hold(seconds);
    pins_release();
    printf("hwtest assert: released.\r\n");
}

/* Assert BINT10-13 by mask (bit 0 = BINT10) through U16 and the MOSFETs. */
static void test_int(const char *mask_text, const char *seconds_text)
{
    unsigned seconds = parse_seconds(seconds_text);
    uint8_t mask;
    unsigned b;

    if (!need_bench())
    {
        return;
    }
    if (mask_text == NULL)
    {
        printf("usage: hwtest int <mask 0x0-0xF, bit 0 = BINT10> [seconds]\r\n");
        return;
    }
    mask = (uint8_t)(strtoul(mask_text, NULL, 0) & NDB_INTLATCH_BINT_MASK);

    pins_take();
    u16_write(mask);
    gpio_put(NDB_PIN_OE_INT, 0);
    printf("hwtest int: mask 0x%x for %u s (any key stops)\r\n", mask, seconds);
    for (b = 0u; b < 4u; b++)
    {
        printf("  BINT1%u J1-%-4s J8-%s  %s\r\n", b, BINT_J1[b], BINT_J8[b],
               (mask & (1u << b)) ? "pulled LOW" : "released (high with a pull-up)");
    }
    (void)hold(seconds);
    gpio_put(NDB_PIN_OE_INT, 1);
    u16_write(0u);
    pins_release();
    printf("hwtest int: released.\r\n");
}

/* Block one daisy chain (U14, on 5V_BUS: needs bench 5 V on J1). */
static void test_daisy(const char *which, const char *seconds_text)
{
    unsigned seconds = parse_seconds(seconds_text);
    unsigned pin;
    const char *in_name;
    const char *in_j1;
    const char *out_j1;
    const char *out_j8;

    if (!need_bench())
    {
        return;
    }
    if (which != NULL && strcasecmp(which, "grant") == 0)
    {
        pin = NDB_PIN_OE_DAISY_GRANT;
        in_name = "INGRANT";
        in_j1 = "A23";
        out_j1 = "C23";
        out_j8 = "7";
    }
    else if (which != NULL && strcasecmp(which, "ident") == 0)
    {
        pin = NDB_PIN_OE_DAISY_IDENT;
        in_name = "INIDENT";
        in_j1 = "A22";
        out_j1 = "C22";
        out_j8 = "6";
    }
    else
    {
        printf("usage: hwtest daisy grant|ident [seconds]\r\n");
        return;
    }

    pins_take();
    printf("hwtest daisy: %s chain PASSING: OUT (J1-%s, J8-%s) follows IN (J1-%s). Now %s reads %s.\r\n",
           which, out_j1, out_j8, in_j1, in_name,
           gpio_get(pin == NDB_PIN_OE_DAISY_GRANT ? NDB_PIN_INGRANT_IN : NDB_PIN_INIDENT_IN)
               ? "asserted" : "released");
    gpio_put(pin, 1);
    printf("hwtest daisy: %s chain BLOCKED for %u s: OUT stays released (high) whatever IN does.\r\n"
           "  U14 runs on 5V_BUS: give bench 5 V on J1 A2/C2. Any key stops.\r\n", which, seconds);
    (void)hold(seconds);
    pins_release();
    printf("hwtest daisy: passing again, pins released.\r\n");
}

#if !NDM_ENABLE_LINK
/* Reset the ESP32-S3 through ESP_RESET_n (GPIO2): low 20 ms, then released. */
static void test_esp(void)
{
    int rdy_before;

    if (!need_bench())
    {
        return;
    }
    init_in(NDB_PIN_LINK_RDY);
    rdy_before = gpio_get(NDB_PIN_LINK_RDY) ? 1 : 0;
    gpio_init(NDB_PIN_ESP_RESET_N);
    gpio_put(NDB_PIN_ESP_RESET_N, 0);
    gpio_set_dir(NDB_PIN_ESP_RESET_N, GPIO_OUT);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_dir(NDB_PIN_ESP_RESET_N, GPIO_IN);     /* release: never drive it high */
    printf("hwtest esp: ESP_RESET_n pulsed low 20 ms and released (the S3 mini restarts;\r\n"
           "  its USB disconnects and returns). RDY (GPIO1) read %d before.\r\n", rdy_before);
}
#endif

static void usage(void)
{
    printf("hwtest - bench test of a new LOKI board. BENCH ONLY: never in a running ND.\r\n"
           "  hwtest pins              read the bus inputs once (no drive)\r\n"
           "  hwtest watch             print bus input changes until a key (no drive)\r\n"
           "  hwtest bench             allow the drive tests below (once per boot)\r\n"
           "  hwtest loop              BD loopback self-test: latches, drivers, all 24 bits\r\n"
           "  hwtest ctl               BAPR/BDRY/BINPUT/BDAP MOSFET + input loopback\r\n"
           "  hwtest all               loop + ctl\r\n"
           "  hwtest bd <hex> [s]      hold a 24-bit value on BD0-23 (meter at J1)\r\n"
           "  hwtest assert <line> [s] hold BAPR|BDRY|BINPUT|BDAP|BREQ low\r\n"
           "  hwtest int <mask> [s]    hold BINT10-13 (bit 0 = BINT10) low\r\n"
           "  hwtest daisy grant|ident [s]  block one daisy chain (needs 5 V on J1)\r\n"
#if !NDM_ENABLE_LINK
           "  hwtest esp               reset the ESP32-S3 (ESP_RESET_n)\r\n"
#endif
           "  Held drives stop after [s] seconds (default %u, max %u) or at any key.\r\n"
           "  Set-up: Olimex on its USB is enough for loop. ctl needs 1 k to 5 V on J1\r\n"
           "  A18, A19, A20 and C18; loop needs at least A20 (BAPR) pulled up.\r\n",
           HOLD_DEFAULT_S, HOLD_MAX_S);
}

void handle_hwtest(const char *args)
{
    char buf[96];
    char *word[4] = { NULL, NULL, NULL, NULL };
    int n;

    strncpy(buf, (args != NULL) ? args : "", sizeof(buf) - 1u);
    buf[sizeof(buf) - 1u] = '\0';
    n = split(buf, word, 4);

    if (n == 0 || strcasecmp(word[0], "help") == 0)
    {
        usage();
    }
    else if (strcasecmp(word[0], "pins") == 0)
    {
        test_pins();
    }
    else if (strcasecmp(word[0], "watch") == 0)
    {
        test_watch();
    }
    else if (strcasecmp(word[0], "bench") == 0)
    {
        s_bench = true;
        printf("hwtest: drive tests allowed until reboot. The card must NOT be in a running ND:\r\n"
               "  these tests put levels on BD0-23 and the control lines.\r\n");
    }
    else if (strcasecmp(word[0], "loop") == 0)
    {
        (void)test_loop();
    }
    else if (strcasecmp(word[0], "ctl") == 0)
    {
        (void)test_ctl();
    }
    else if (strcasecmp(word[0], "all") == 0)
    {
        if (need_bench())
        {
            bool loop_ok = test_loop();
            bool ctl_ok = test_ctl();

            printf("hwtest all: loop %s, ctl %s\r\n", loop_ok ? "PASS" : "FAIL", ctl_ok ? "PASS" : "FAIL");
        }
    }
    else if (strcasecmp(word[0], "bd") == 0)
    {
        test_bd(word[1], word[2]);
    }
    else if (strcasecmp(word[0], "assert") == 0)
    {
        test_assert(word[1], word[2]);
    }
    else if (strcasecmp(word[0], "int") == 0)
    {
        test_int(word[1], word[2]);
    }
    else if (strcasecmp(word[0], "daisy") == 0)
    {
        test_daisy(word[1], word[2]);
    }
#if !NDM_ENABLE_LINK
    else if (strcasecmp(word[0], "esp") == 0)
    {
        test_esp();
    }
#endif
    else
    {
        printf("hwtest: unknown test '%s'\r\n", word[0]);
        usage();
    }
}
