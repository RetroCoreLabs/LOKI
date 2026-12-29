/**************************************************************************
** HOST TEST - ndm_config_cmd.c: boot order and the `config` command     **
**                                                                       **
** Runs the firmware's own configuration logic against a fake board:    **
** a 4 KB flash sector, an SD card with one file, a media layer that     **
** records attach / eject, and a console that collects the text. The     **
** board table ndm_config_hw_port is defined here, as ndm_config_fw.c    **
** defines it on the board.                                              **
**                                                                       **
**  1. Blank flash, no card: factory set + the old /ndm.cfg images,      **
**     copied to flash at boot (lock-out write), images opened.          **
**  2. The next boot reads the flash copy, writes nothing.               **
**  3. Blank flash, a card with /loki.cfg: read from the card.           **
**  4. Edits change SAVED only; device changes warn about a restart;     **
**     the unsaved note until `config save`.                             **
**  5. `config save`: a write with the other core held off, read back.   **
**  6. A failed flash write and a bad read-back are reported, and the    **
**     change stays unsaved.                                             **
**  7. `config image` opens / ejects at once on a running device; a     **
**     file that will not open stays in the configuration.               **
**  8. A floppy swap from the media layer goes into SAVED and RUNNING.   **
**  9. sd-save / sd-load, with and without a card or the file.           **
** 10. restart: the board restart is called; unsaved changes noted.      **
** 11. Bad arguments, and "\r\n" line ends in `config`.                  **
** 12. The help: every page is there and fits a terminal, and every       **
**     command in it, and in docs/CONFIGURATION.md, does what it says.    **
***************************************************************************/
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "td_test.h"
#include "ndm_config.h"
#include "ndm_config_fw.h"
#include "ndm_config_port.h"
#include "ndm_media.h"

/* ---- fake console ------------------------------------------------------- */

static char   g_out[16384];
static size_t g_out_len;

static void fake_out(const char *text)
{
    size_t n = strlen(text);
    if (g_out_len + n >= sizeof(g_out))
        n = sizeof(g_out) - 1u - g_out_len;
    memcpy(&g_out[g_out_len], text, n);
    g_out_len += n;
    g_out[g_out_len] = '\0';
}

static void out_clear(void)
{
    g_out_len = 0u;
    g_out[0]  = '\0';
}

static bool said(const char *s)
{
    return strstr(g_out, s) != NULL;
}

/* ---- fake flash --------------------------------------------------------- */

#define SECTOR 4096u
static uint8_t g_flash[SECTOR];
static int     g_flash_writes;
static bool    g_flash_last_booting;
static int     g_flash_fail_rc;     /* != 0: the write fails with this code */
static bool    g_flash_flip;        /* write, then flip one bit (bad read-back) */
static bool    g_flash_other;       /* write a VALID record of other text */

static void flash_blank(void)
{
    memset(g_flash, 0xFF, sizeof(g_flash));
}

static const uint8_t *fake_flash_sector(size_t *size)
{
    *size = SECTOR;
    return g_flash;
}

static int fake_flash_write(const uint8_t *rec, size_t len, bool booting)
{
    g_flash_writes++;
    g_flash_last_booting = booting;
    if (g_flash_fail_rc != 0)
        return g_flash_fail_rc;
    flash_blank();
    memcpy(g_flash, rec, len);
    if (g_flash_flip)
        g_flash[len - 1u] ^= 0x01u;
    if (g_flash_other)
    {   /* a good record, but not what was asked for */
        static const char other[] = "device terminal 1\n";
        (void)ndm_config_record_build(g_flash, SECTOR, other, sizeof(other) - 1u);
    }
    return 0;
}

/* ---- fake SD card ------------------------------------------------------- */

static bool   g_card;
static bool   g_file;
static char   g_file_text[4096];
static size_t g_file_len;

static ndm_cfg_sd_result fake_sd_read(const char *path, uint8_t *buf, size_t max, size_t *got)
{
    *got = 0u;
    if (!g_card)
        return NDM_CFG_SD_NO_CARD;
    if (!g_file || strcmp(path, NDM_CONFIG_SD_PATH) != 0)
        return NDM_CFG_SD_NOT_FOUND;
    *got = (g_file_len < max) ? g_file_len : max;
    memcpy(buf, g_file_text, *got);
    return NDM_CFG_SD_OK;
}

static ndm_cfg_sd_result fake_sd_write(const char *path, const uint8_t *buf, size_t len)
{
    if (!g_card)
        return NDM_CFG_SD_NO_CARD;
    if (strcmp(path, NDM_CONFIG_SD_PATH) != 0 || len >= sizeof(g_file_text))
        return NDM_CFG_SD_ERROR;
    memcpy(g_file_text, buf, len);
    g_file_text[len] = '\0';
    g_file_len = len;
    g_file     = true;
    return NDM_CFG_SD_OK;
}

/* ---- fake restart -------------------------------------------------------- */

static int g_restarts;
static void fake_restart(void) { g_restarts++; }

static bool g_ram_in_use;
static bool fake_ram_in_use(void) { return g_ram_in_use; }

const ndm_config_port ndm_config_hw_port = {
    fake_flash_sector,
    fake_flash_write,
    fake_sd_read,
    fake_sd_write,
    fake_out,
    fake_restart,
    fake_ram_in_use
};

/* ---- fake media layer ----------------------------------------------------- *
 * The controller table is the one in ndm_media.c (name, units, thumbwheel). */

typedef struct { const char *name; uint8_t units; uint8_t tw; } fake_ctrl;
static const fake_ctrl CTRL[NDM_CTRL_COUNT] = {
    { "floppy", 4, 0 }, { "smd", 4, 0 }, { "scsi", 7, 0 }, { "wd", 2, 0 },
    { "floppy", 4, 1 }, { "smd", 4, 1 }, { "smd", 4, 2 }, { "smd", 4, 3 },
    { "wd", 2, 1 }, { "scsi", 7, 1 }, { "scsi", 7, 2 }, { "scsi", 7, 3 },
};

static char g_unit[NDM_CTRL_COUNT][8][NDM_CFG_PATH_MAX];  /* "" = empty */
static ndm_media_change_fn g_hook;
static int g_attaches, g_ejects, g_config_loads;

int ndm_media_slot(const char *kind, uint8_t tw)
{
    int i;
    if (kind != NULL && strcmp(kind, "winchester") == 0)
        kind = "wd";
    for (i = 0; i < NDM_CTRL_COUNT; i++)
        if (kind != NULL && strcmp(kind, CTRL[i].name) == 0 && CTRL[i].tw == tw)
            return i;
    return -1;
}

uint8_t ndm_media_ctrl_tw(ndm_ctrl ctrl)      { return CTRL[ctrl].tw; }
uint8_t ndm_media_ctrl_units(ndm_ctrl ctrl)   { return CTRL[ctrl].units; }
const char *ndm_media_ctrl_name(ndm_ctrl ctrl) { return CTRL[ctrl].name; }
void ndm_media_set_change_hook(ndm_media_change_fn fn) { g_hook = fn; }

const char *ndm_media_attached(ndm_ctrl ctrl, uint8_t unit)
{
    return (g_unit[ctrl][unit][0] != '\0') ? g_unit[ctrl][unit] : NULL;
}

const char *ndm_media_ctrl_folder(ndm_ctrl ctrl)
{
    static char f[16];
    snprintf(f, sizeof f, "/%s", CTRL[ctrl].name);
    return f;
}
/* The same file under another name: "ALIAS.IMG" is what floppy 0 drive 1 has. */
static bool g_alias;
bool ndm_media_elsewhere(ndm_ctrl ctrl, uint8_t unit, const char *filename, char *where, size_t n)
{
    (void)ctrl; (void)unit;
    if (!g_alias || strcmp(filename, "ALIAS.IMG") != 0)
        return false;
    snprintf(where, n, "floppy controller 0, drive 1");
    return true;
}

/* A name starting "missing" will not open. */
static bool open_unit(ndm_ctrl ctrl, uint8_t unit, const char *name)
{
    g_attaches++;
    if (strncmp(name, "missing", 7) == 0)
        return false;
    strcpy(g_unit[ctrl][unit], name);
    return true;
}

bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename)
{
    return open_unit(ctrl, unit, filename);
}

bool ndm_media_attach_quiet(ndm_ctrl ctrl, uint8_t unit, const char *filename)
{
    return open_unit(ctrl, unit, filename);
}

bool ndm_media_eject(ndm_ctrl ctrl, uint8_t unit)
{
    g_ejects++;
    g_unit[ctrl][unit][0] = '\0';
    return true;
}

/* The old /ndm.cfg names floppy unit 0 and SMD unit 1. */
void ndm_media_config_load(void)
{
    g_config_loads++;
    strcpy(g_unit[NDM_CTRL_FLOPPY][0], "OLDFLOP.IMG");
    strcpy(g_unit[NDM_CTRL_SMD][1], "OLDSMD.IMG");
}

/* ---- helpers --------------------------------------------------------------- */

static void board_reset(void)
{
    flash_blank();
    g_flash_writes = 0;
    g_flash_fail_rc = 0;
    g_flash_flip = false;
    g_flash_other = false;
    g_card = false;
    g_file = false;
    g_file_len = 0u;
    g_restarts = 0;
    memset(g_unit, 0, sizeof(g_unit));
    g_hook = NULL;
    g_attaches = g_ejects = g_config_loads = 0;
    out_clear();
}

static void boot(void)
{
    ndm_config_boot();
    ndm_config_attach_images();
}

/* The SAVED copy, read back by parsing what `config` prints. */
static bool saved_has(const char *line)
{
    out_clear();
    ndm_config_command("");
    return said(line);
}

static bool running_has(const char *line)
{
    out_clear();
    ndm_config_command("running");
    return said(line);
}

/* Parse the flash record the way the next boot will. */
static bool flash_holds(const char *line)
{
    const char *text;
    size_t len;
    static char copy[SECTOR + 1u];

    if (!ndm_config_record_check(g_flash, SECTOR, &text, &len))
        return false;
    memcpy(copy, text, len);
    copy[len] = '\0';
    return strstr(copy, line) != NULL;
}

/* ---- the tests --------------------------------------------------------------- */

static void test_first_boot(void)
{
    board_reset();
    boot();
    CHECK(said("config: loaded from factory settings + old /ndm.cfg"), "1: first boot source");
    CHECK(said("config: copied to flash"), "1: copied to flash");
    CHECK_EQ(g_flash_writes, 1, "1: one flash write");
    CHECK(g_flash_last_booting, "1: boot write locks out interrupts, no other core");
    CHECK_EQ(g_config_loads, 1, "1: old /ndm.cfg read once");
    CHECK(flash_holds("image floppy 0 0 OLDFLOP.IMG"), "1: floppy image in flash");
    CHECK(flash_holds("image smd 0 1 OLDSMD.IMG"), "1: smd image in flash");
    CHECK(flash_holds("device terminal 1"), "1: factory devices in flash");
    CHECK(g_hook != NULL, "1: media change hook set");
    CHECK_EQ(g_attaches, 0, "1: imported images already open, not opened again");
}

static void test_boot_from_flash(void)
{
    /* flash from test 1 */
    out_clear();
    g_flash_writes = 0;
    g_config_loads = 0;
    memset(g_unit, 0, sizeof(g_unit));
    boot();
    CHECK(said("config: loaded from flash"), "2: flash is the source");
    CHECK_EQ(g_flash_writes, 0, "2: nothing written");
    CHECK_EQ(g_config_loads, 0, "2: old /ndm.cfg not read");
    CHECK_EQ(g_attaches, 2, "2: both images opened");
    CHECK(strcmp(g_unit[NDM_CTRL_SMD][1], "OLDSMD.IMG") == 0, "2: smd unit 1 opened");
}

static void test_boot_from_card(void)
{
    const char *text = "device terminal 1\ndevice floppy 0\nimage floppy 0 2 CARD.IMG\n";

    board_reset();
    g_card = true;
    g_file = true;
    strcpy(g_file_text, text);
    g_file_len = strlen(text);
    boot();
    CHECK(said("config: loaded from SD card /loki.cfg"), "3: card is the source");
    CHECK_EQ(g_config_loads, 0, "3: old /ndm.cfg not read");
    CHECK(flash_holds("image floppy 0 2 CARD.IMG"), "3: copied to flash");
    CHECK(!flash_holds("device smd 0"), "3: card's device set, not the factory one");
    CHECK(strcmp(g_unit[NDM_CTRL_FLOPPY][2], "CARD.IMG") == 0, "3: image opened");
}

static void test_edit_and_save(void)
{
    board_reset();
    boot();
    out_clear();
    ndm_config_command("device add terminal 5");
    CHECK(said("  ok"), "4: add accepted");
    CHECK(said("take effect"), "4: restart warning");
    CHECK(said("(unsaved"), "4: unsaved note");
    CHECK(saved_has("device terminal 5"), "4: in SAVED");
    CHECK(!running_has("device terminal 5"), "4: not in RUNNING");
    CHECK(!flash_holds("device terminal 5"), "4: not in flash yet");
    CHECK(saved_has("(unsaved"), "4: `config` repeats the unsaved note");

    g_flash_writes = 0;
    out_clear();
    ndm_config_command("save");
    CHECK(said("  saved"), "5: saved");
    CHECK_EQ(g_flash_writes, 1, "5: one write");
    CHECK(!g_flash_last_booting, "5: console save holds the other core off");
    CHECK(flash_holds("device terminal 5"), "5: in flash");
    CHECK(said("take effect"), "5: still needs a restart");
    CHECK(!saved_has("(unsaved"), "5: no unsaved note after the save");
}

/* The flash is not written under a running ND-100 that uses LOKI's memory. */
static void test_save_refused(void)
{
    board_reset();
    boot();
    ndm_config_command("device add terminal 7");

    g_ram_in_use   = true;
    g_flash_writes = 0;
    out_clear();
    ndm_config_command("save");
    CHECK(said("NOT saved") && said("save force"), "5b: refused, and says how to do it anyway");
    CHECK_EQ(g_flash_writes, 0, "5b: flash not touched");
    CHECK(saved_has("(unsaved"), "5b: still unsaved");
    ndm_config_command("save forse");
    CHECK_EQ(g_flash_writes, 0, "5b: a mistyped word does not save");

    out_clear();
    ndm_config_command("save force");
    CHECK(said("  saved"), "5b: saved with force");
    CHECK_EQ(g_flash_writes, 1, "5b: one write");
    g_ram_in_use = false;

    ndm_config_command("device remove terminal 7");
    ndm_config_command("save");
    CHECK_EQ(g_flash_writes, 2, "5b: memory at rest, saved as always");
}

static void test_flash_failures(void)
{
    board_reset();
    boot();
    ndm_config_command("device add terminal 6");

    g_flash_fail_rc = -4;
    out_clear();
    ndm_config_command("save");
    CHECK(said("flash write FAILED (-4)"), "6: write failure reported");
    CHECK(!said("  saved"), "6: not reported saved");
    CHECK(saved_has("(unsaved"), "6: still unsaved");

    g_flash_fail_rc = 0;
    g_flash_flip = true;
    out_clear();
    ndm_config_command("save");
    CHECK(said("read-back does NOT match"), "6: bad read-back reported");
    CHECK(saved_has("(unsaved"), "6: still unsaved after a bad read-back");
    g_flash_flip = false;

    g_flash_other = true;
    out_clear();
    ndm_config_command("save");
    CHECK(said("read-back does NOT match"), "6: a good record with other contents is caught");
    CHECK(!said("  saved"), "6: and not reported saved");
    g_flash_other = false;
}

static void test_image_command(void)
{
    board_reset();
    boot();   /* factory set: floppy 0 and smd 0 run */
    g_attaches = 0;
    out_clear();
    ndm_config_command("image floppy 0 3 NEW.IMG");
    CHECK(said("floppy controller 0, drive 3: NEW.IMG"), "7: says in words where it went");
    CHECK(said("  ok"), "7: accepted");
    CHECK(strcmp(g_unit[NDM_CTRL_FLOPPY][3], "NEW.IMG") == 0, "7: opened at once");
    CHECK(!said("take effect"), "7: images need no restart");
    CHECK(saved_has("image floppy 0 3 NEW.IMG"), "7: in SAVED");

    out_clear();
    ndm_config_command("image floppy 0 3 -");
    CHECK_EQ(g_ejects, 1, "7: '-' ejects");
    CHECK(!saved_has("image floppy 0 3"), "7: cleared in SAVED");

    out_clear();
    ndm_config_command("image smd 0 2 missing.img");
    CHECK(said("cannot open missing") && said("The name is kept"), "7: open failure reported");
    CHECK(saved_has("image smd 0 2 missing.img"), "7: kept in SAVED");

    out_clear();
    g_attaches = 0;
    ndm_config_command("device add floppy 1");
    ndm_config_command("image floppy 1 0 LATER.IMG");
    CHECK_EQ(g_attaches, 0, "7: device not running yet: not opened");
}

static void test_one_file_two_drives(void)
{
    board_reset();
    boot();
    ndm_config_command("image floppy 0 0 ONE.IMG");
    g_attaches = 0;
    out_clear();
    ndm_config_command("image floppy 0 1 one.img");
    CHECK(said("not done") && said("floppy controller 0, drive 0") && said("config image floppy 0 0 -"),
          "7b: refused, and says where it is");
    ndm_config_command("image smd 0 0 /floppy/ONE.IMG");
    CHECK_EQ(g_attaches, 0, "7b: not by its whole path in another kind either");
    CHECK(!saved_has("image floppy 0 1") && !saved_has("image smd 0 0"), "7b: nothing changed");
    ndm_config_command("device add floppy 1");
    ndm_config_command("image floppy 1 2 ONE.IMG");
    CHECK(!saved_has("image floppy 1 2"), "7b: nor on a controller that does not run yet");
    out_clear();
    ndm_config_command("image smd 0 0 ONE.IMG");
    CHECK(said("  ok"), "7b: the same name in another folder is another file");
    out_clear();
    ndm_config_command("image floppy 0 0 ONE.IMG");
    CHECK(said("  ok"), "7b: again in its own drive");
    ndm_config_command("image floppy 0 0 -");
    ndm_config_command("image floppy 0 1 ONE.IMG");
    CHECK(saved_has("image floppy 0 1 ONE.IMG"), "7b: moved");
    g_alias = true;
    out_clear();
    ndm_config_command("image floppy 0 2 ALIAS.IMG");
    g_alias = false;
    CHECK(said("not done") && said("drive 1"), "7b: another name of the same file");
    CHECK(!saved_has("ALIAS.IMG"), "7b: not kept");
}

static void test_media_swap(void)
{
    board_reset();
    boot();
    out_clear();
    g_hook(NDM_CTRL_FLOPPY, 1, "SWAP.IMG");
    CHECK(said("(unsaved"), "8: swap marks unsaved");
    CHECK(saved_has("image floppy 0 1 SWAP.IMG"), "8: in SAVED");
    CHECK(running_has("image floppy 0 1 SWAP.IMG"), "8: in RUNNING");
    g_hook(NDM_CTRL_FLOPPY, 1, NULL);
    CHECK(!saved_has("image floppy 0 1"), "8: eject clears SAVED");
    out_clear();
    g_hook(NDM_CTRL_SCSI, 0, "S.IMG");
    CHECK(!said("(unsaved"), "8: no SCSI controller configured: nothing to keep");
    ndm_config_command("device add scsi 0");
    out_clear();
    g_hook(NDM_CTRL_SCSI, 0, "S.IMG");
    CHECK(said("(unsaved"), "8: with one it is kept");
    CHECK(saved_has("image scsi 0 0 S.IMG"), "8: in SAVED");
}

static void test_card_commands(void)
{
    board_reset();
    boot();
    out_clear();
    ndm_config_command("sd-save");
    CHECK(said("no SD card"), "9: sd-save without a card");
    CHECK(said("FAILED to write /loki.cfg"), "9: reported failed");

    g_card = true;
    out_clear();
    ndm_config_command("sd-load");
    CHECK(said("/loki.cfg not found"), "9: sd-load without the file");

    out_clear();
    ndm_config_command("sd-save");
    CHECK(said("written to /loki.cfg"), "9: sd-save");
    CHECK(strstr(g_file_text, "device smd 0") != NULL, "9: file holds SAVED");

    strcpy(g_file_text, "device terminal 1\ndevice tape 0\n");
    g_file_len = strlen(g_file_text);
    out_clear();
    ndm_config_command("sd-load");
    CHECK(said("loaded /loki.cfg"), "9: sd-load");
    CHECK(said("take effect"), "9: device change warns");
    CHECK(saved_has("device tape 0"), "9: SAVED from the card");
    CHECK(!saved_has("device smd 0"), "9: SAVED replaced");
    CHECK(running_has("device smd 0"), "9: RUNNING untouched");

    g_card = false;
    out_clear();
    ndm_config_command("sd-load");
    CHECK(said("no SD card"), "9: sd-load without a card");
}

static void test_restart(void)
{
    board_reset();
    boot();
    out_clear();
    ndm_config_command("restart");
    CHECK_EQ(g_restarts, 1, "10: board restart called");
    CHECK(!said("unsaved changes are lost"), "10: nothing unsaved");
    ndm_config_command("defaults");
    out_clear();
    ndm_config_command("restart");
    CHECK(said("unsaved changes are lost"), "10: unsaved changes noted");
    CHECK_EQ(g_restarts, 2, "10: second restart");
}

static void test_arguments(void)
{
    size_t i;

    board_reset();
    boot();
    out_clear();
    ndm_config_command("device add printer 0");
    CHECK(said("'printer' is not a kind") && said("lineprinter"), "11: unknown kind: the kinds are named");
    out_clear();
    ndm_config_command("device add terminal 0x5");
    CHECK(said("number from 0 to 51"), "11: hex refused");
    out_clear();
    ndm_config_command("device add lineprinter 7");
    CHECK(said("number from 0 to 1"), "11: thumbwheel out of range: the range is told");
    out_clear();
    ndm_config_command("device add terminal 1");
    CHECK(said("refused:") && said("config help trouble"), "11: a taken address, and where to read on");
    out_clear();
    ndm_config_command("device add");
    CHECK(said("the form is: config device add <kind>"), "11: too few words");
    out_clear();
    ndm_config_command("image smd 0 9 X.IMG");
    CHECK(said("the second the drive, 0 to 3"), "11: no such drive");
    out_clear();
    ndm_config_command("image terminal 1 0 X.IMG");
    CHECK(said("no disc units"), "11: a terminal takes no image");
    out_clear();
    ndm_config_command("memory 0400000 0200000");
    CHECK(said("  ok") || said("refused:"), "11: octal memory arguments parsed");
    out_clear();
    ndm_config_command("whatever");
    CHECK(said("does not know 'whatever'") && said("config help <word>"), "11: an unknown word gets the first help page");

    out_clear();
    ndm_config_command("");
    for (i = 0u; i < g_out_len; i++)
        if (g_out[i] == '\n' && (i == 0u || g_out[i - 1u] != '\r'))
            break;
    CHECK(i == g_out_len, "11: every line ends in \\r\\n");
    CHECK(said("device terminal 1   # IOX 0300\r\n"), "11: shows the devices with their IOX base");
}

/* Type the commands of a page: the lines that start with `before` and have no
 * <...> in them, up to " #". Images that are not there would not be refused, only
 * noted, so that counts as wrong too. @return how many were typed. */
static unsigned type_commands(const char *page, const char *text, const char *before)
{
    const size_t skip  = strlen(before);
    unsigned     typed = 0u;

    while (text != NULL && *text != '\0')
    {
        const char *end = strchr(text, '\n'), *next = (end != NULL) ? end + 1 : NULL;
        size_t      n   = (end != NULL) ? (size_t)(end - text) : strlen(text);
        char        cmd[100];

        if (n > skip && n < sizeof cmd && strncmp(text, before, skip) == 0)
        {
            char *p;

            memcpy(cmd, text + skip, n - skip);
            cmd[n - skip] = '\0';
            if ((p = strstr(cmd, " #")) != NULL)
                *p = '\0';
            for (p = cmd + strlen(cmd); p > cmd && (p[-1] == ' ' || p[-1] == '\r'); p--)
                p[-1] = '\0';
            if (strchr(cmd, '<') == NULL)
            {
                out_clear();
                ndm_config_command(cmd);
                typed++;
                if (said("refused") || said("the form is") || said("does not know") || said("not a kind") ||
                    said("number from") || said("the first number is") || said("cannot open") ||
                    said("FAILED") || said("not found") || said("no SD card"))
                    printf("  %s: config %s\n%s", page, cmd, g_out);
                CHECK(!said("refused") && !said("the form is") && !said("does not know") &&
                      !said("not a kind") && !said("number from") && !said("the first number is") &&
                      !said("cannot open") && !said("FAILED") && !said("not found") && !said("no SD card"),
                      "12: a command from the help works");
            }
        }
        text = next;
    }
    return typed;
}

static void test_help(void)
{
    static char page[16384], doc[65536];
    const char *name;
    unsigned    i, typed = 0u;
    FILE       *f;

    ndm_config_command("help");
    for (i = 0u; (name = ndm_config_help_page(i)) != NULL; i++)
    {
        char   cmd[40];
        size_t c, col = 0u, lines = 0u, widest = 0u;

        out_clear();
        ndm_config_command("help");
        CHECK(said(name), "12: the first page names every page");
        board_reset();
        g_card = true;
        boot();
        ndm_config_command("defaults");
        out_clear();
        snprintf(cmd, sizeof cmd, "help %s", name);
        ndm_config_command(cmd);
        CHECK(g_out_len > 300u && !said("No help"), "12: the page is there");
        strcpy(page, g_out);
        for (c = 0u; page[c] != '\0'; c++)
        {
            CHECK(page[c] != '\n' || (c > 0u && page[c - 1u] == '\r'), "12: line ends");
            if (page[c] == '\n')
            {
                col = 0u;
                lines++;
            }
            else if (page[c] != '\r' && ++col > widest)
                widest = col;
        }
        if (widest > 79u || lines > 48u)
            printf("  %s: %u columns, %u lines\n", name, (unsigned)widest, (unsigned)lines);
        CHECK(widest <= 79u && lines <= 48u, "12: fits a terminal");
        typed += type_commands(name, page, "    config ");
    }
    CHECK(i >= 10u && typed >= 50u, "12: ten pages, commands in them");
    out_clear();
    ndm_config_command("help wd");
    CHECK(said("WINCHESTER"), "12: another word for it");
    out_clear();
    ndm_config_command("help nonsense");
    CHECK(said("No help on that word") && said("config help <word>"), "12: a word without help");

    /* The document: each "### " job starts from the factory setting. */
    f = fopen(CONFIG_DOC, "rb");
    CHECK(f != NULL, "12: docs/CONFIGURATION.md");
    if (f != NULL)
    {
        char *job, *end;

        doc[fread(doc, 1u, sizeof doc - 1u, f)] = '\0';
        fclose(f);
        typed = 0u;
        if ((end = strstr(doc, "\n## Devices and addresses")) != NULL)
            *end = '\0';
        for (job = strstr(doc, "\n### "); job != NULL; job = end)
        {
            end = strstr(job + 1, "\n### ");
            if (end != NULL)
                *end = '\0';
            board_reset();
            g_card = true;
            boot();
            ndm_config_command("sd-save");
            ndm_config_command("defaults");
            typed += type_commands("CONFIGURATION.md", job + 1, "config ");
            if (end != NULL)
                *end = '\n';
        }
        CHECK(typed >= 30u, "12: the document's commands");
    }
}

int main(void)
{
    printf("test_config_cmd: boot order and the config command\n");
    test_first_boot();
    test_boot_from_flash();
    test_boot_from_card();
    test_edit_and_save();
    test_save_refused();
    test_flash_failures();
    test_image_command();
    test_one_file_two_drives();
    test_media_swap();
    test_card_commands();
    test_restart();
    test_arguments();
    test_help();
    TD_DONE();
}
