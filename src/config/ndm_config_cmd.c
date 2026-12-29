/**************************************************************************
** LOKI CONFIGURATION - the logic: boot order, `config` command, warnings **
**                                                                        **
** See ndm_config_fw.h for what RUNNING and SAVED are and where each copy **
** is stored. This file touches no hardware: the flash, the SD card, the  **
** console and the restart are reached through ndm_config_hw_port         **
** (ndm_config_port.h). It was split out of ndm_config_fw.c unchanged so  **
** the host test (test/host/test_config_cmd.c) runs the same code as the  **
** firmware.                                                              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdarg.h>
#include <stdio.h>      /* vsnprintf / snprintf only - text goes out through the port */
#include <string.h>
#include <stdlib.h>
#include <strings.h>

#include "ndm_config.h"
#include "ndm_config_fw.h"
#include "ndm_config_port.h"
#if NDM_ENABLE_BUSSIM
#include "nd_devices.h"
#endif

#if NDM_ENABLE_FAT
#include "ndm_media.h"
#endif

#define PORT (&ndm_config_hw_port)

static ndm_config g_running;
static ndm_config g_saved;
static bool       g_unsaved;           /* SAVED differs from the flash copy */
static bool       g_in_command;        /* `config image` is at it: it tells about "unsaved" itself */

/* One buffer for the text form: flash record (header + text) and SD file. */
static uint8_t g_rec[NDM_CFG_REC_HDR + NDM_CFG_TEXT_MAX];

const ndm_config *ndm_config_running(void)
{
    return &g_running;
}

/* ---- messages --------------------------------------------------------------- */

/* printf to the console through the port. Lines longer than the buffer are
 * cut; every message here is far shorter. */
static void say(const char *fmt, ...)
{
    char line[320];
    va_list ap;

    va_start(ap, fmt);
    (void)vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    PORT->out(line);
}

static void print_err(void *ctx, unsigned line, const char *why)
{
    say("  %s line %u: %s (line skipped)\r\n", (const char *)ctx, line, why);
}

static void warn_restart(void)
{
    if (ndm_config_needs_restart(&g_running, &g_saved))
        say("  ** Devices or memory differ from what LOKI is running. They take effect\r\n"
            "  ** at the next LOKI restart ('config save', then 'config restart' or a\r\n"
            "  ** power cycle). A running SINTRAN is not told either way: restart\r\n"
            "  ** SINTRAN too, or it will use the old device set.\r\n");
}

static void warn_unsaved(void)
{
    if (g_unsaved)
        say("  (unsaved: type 'config save' to keep this over a power cut)\r\n");
}

/* ---- flash ------------------------------------------------------------------- */

static bool flash_read(ndm_config *c)
{
    size_t size = 0u;
    const uint8_t *rec = PORT->flash_sector(&size);
    const char *text;
    size_t len;

    if (!ndm_config_record_check(rec, size, &text, &len))
        return false;
    if (ndm_config_parse(c, text, len, print_err, "flash") != 0u)
        say("  flash configuration had bad lines (see above)\r\n");
    return true;
}

/* Build the record of `c` in g_rec. @return its length, 0 if too big. */
static size_t build_record(const ndm_config *c)
{
    char  *text = (char *)&g_rec[NDM_CFG_REC_HDR];
    size_t n    = ndm_config_write(c, text, NDM_CFG_TEXT_MAX);

    if (n == 0u)
        return 0u;
    return ndm_config_record_build(g_rec, sizeof(g_rec), text, n);   /* in place */
}

/* @param booting true = core 1 not started, scheduler not running. */
static bool flash_save(const ndm_config *c, bool booting)
{
    size_t len = build_record(c);
    int rc;

    if (len == 0u)
    {
        say("  configuration too large for the flash record\r\n");
        return false;
    }
    rc = PORT->flash_write(g_rec, len, booting);
    if (rc != 0)
    {
        say("  flash write FAILED (%d); the flash copy is unchanged or blank\r\n", rc);
        return false;
    }
    {   /* read it back */
        ndm_config back;
        if (!flash_read(&back) || !ndm_config_equal(&back, c))
        {
            say("  flash read-back does NOT match what was written\r\n");
            return false;
        }
    }
    return true;
}

/* ---- SD card ------------------------------------------------------------------ */

#if NDM_ENABLE_FAT
static bool sd_read(ndm_config *c, const char *path, bool quiet)
{
    size_t got = 0u;
    ndm_cfg_sd_result r = PORT->sd_read(path, g_rec, NDM_CFG_TEXT_MAX, &got);

    if (r == NDM_CFG_SD_OK)
    {
        (void)ndm_config_parse(c, (const char *)g_rec, got, print_err, (void *)path);
        return true;
    }
    if (!quiet)
    {
        if (r == NDM_CFG_SD_NO_CARD)
            say("  no SD card\r\n");
        else if (r == NDM_CFG_SD_NOT_FOUND)
            say("  %s not found\r\n", path);
    }
    return false;
}

static bool sd_write(const ndm_config *c)
{
    size_t n = ndm_config_write(c, (char *)g_rec, NDM_CFG_TEXT_MAX);
    ndm_cfg_sd_result r;

    if (n == 0u)
    {
        say("  no SD card\r\n");
        return false;
    }
    r = PORT->sd_write(NDM_CONFIG_SD_PATH, g_rec, n);
    if (r == NDM_CFG_SD_NO_CARD)
        say("  no SD card\r\n");
    return r == NDM_CFG_SD_OK;
}

/* Image change from the media layer (console floppy swap, ESP32, ...). */
static void on_media_change(ndm_ctrl ctrl, uint8_t unit, const char *name)
{
    const char *kname = ndm_media_ctrl_name(ctrl);
    ndm_kind k = NDM_KIND_NONE;
    unsigned i;

    for (i = 1u; i < NDM_KIND_COUNT; i++)
        if (strcmp(ndm_kind_name((ndm_kind)i), kname) == 0)
            k = (ndm_kind)i;
    if (strcmp(kname, "wd") == 0)
        k = NDM_KIND_WINCHESTER;
    if (k == NDM_KIND_NONE)
        return;
#if NDM_ENABLE_BUSSIM
    if (k == NDM_KIND_FLOPPY)
        nd_devices_new_diskette(ndm_media_ctrl_tw(ctrl), unit);
    if (k == NDM_KIND_SCSI)
        nd_devices_scsi_image(ndm_media_ctrl_tw(ctrl), unit, name);
#endif
    (void)ndm_config_set_image(&g_running, k, ndm_media_ctrl_tw(ctrl), unit, name);
    if (ndm_config_set_image(&g_saved, k, ndm_media_ctrl_tw(ctrl), unit, name) == NULL)
    {
#if NDM_ENABLE_BUSSIM
        if (k == NDM_KIND_SCSI && name != NULL)
        {
            const nd_scsi_drive_kind drive = nd_devices_scsi_drive(ndm_media_ctrl_tw(ctrl), unit);
            const nd_scsi_drive_kind want  = nd_devices_scsi_kind_of(name);

            if (drive == ND_SCSI_DRIVE_NONE)
                say("  SCSI ID %u has no drive yet: it is there after `config save` and a restart\r\n",
                    (unsigned)unit);
            else if (drive != want)
                say("  SCSI ID %u is a %s drive and this is a %s image: empty until `config save` "
                    "and a restart\r\n", (unsigned)unit,
                    drive == ND_SCSI_DRIVE_TAPE ? "tape" : "disc",
                    want == ND_SCSI_DRIVE_TAPE ? "tape" : "disc");
        }
#endif
        g_unsaved = true;
        if (!g_in_command)
            warn_unsaved();
    }
}
#endif

#if NDM_ENABLE_FAT
/* The same file from the top ("/floppy/X.IMG"): a name alone is in the folder of
 * its kind. */
static void full_name(ndm_kind k, uint8_t tw, const char *path, char *out, size_t n)
{
    int slot = ndm_media_slot(ndm_kind_name(k), tw);

    snprintf(out, n, "%s%s%s", (path[0] == '/' || slot < 0) ? "" : ndm_media_ctrl_folder((ndm_ctrl)slot),
             (path[0] == '/' || slot < 0) ? "" : "/", path);
}

/* One file in two drives would be destroyed: is it in another one, in the
 * configuration or in LOKI as it runs? Says so if it is. */
static bool in_second_drive(ndm_kind k, uint8_t tw, uint8_t unit, const char *path)
{
    char     name[NDM_CFG_PATH_MAX + 16u], other[NDM_CFG_PATH_MAX + 16u], where[48];
    int      slot = ndm_media_slot(ndm_kind_name(k), tw);
    unsigned i;

    full_name(k, tw, path, name, sizeof name);
    for (i = 0u; i < g_saved.img_count; i++)
    {
        const ndm_cfg_image *im = &g_saved.img[i];

        if (im->kind == (uint8_t)k && im->tw == tw && im->unit == unit)
            continue;
        full_name((ndm_kind)im->kind, im->tw, im->path, other, sizeof other);
        if (strcasecmp(name, other) == 0)
        {
            say("  not done: %s is already in %s controller %u, %s %u.\r\n"
                "  Two drives writing one file would destroy it. Take it out there first:\r\n"
                "    config image %s %u %u -\r\n", path, ndm_kind_name((ndm_kind)im->kind), (unsigned)im->tw,
                (im->kind == (uint8_t)NDM_KIND_SCSI) ? "SCSI ID" : "drive", (unsigned)im->unit,
                ndm_kind_name((ndm_kind)im->kind), (unsigned)im->tw, (unsigned)im->unit);
            return true;
        }
    }
    /* What runs can differ from the configuration (a controller just removed),
     * and one file can have two names; the card tells. */
    if (slot >= 0 && ndm_media_elsewhere((ndm_ctrl)slot, unit, path, where, sizeof where))
    {
        say("  not done: LOKI has %s open in %s.\r\n"
            "  Take it out there first. If you removed that controller: config save, config restart\r\n",
            path, where);
        return true;
    }
    return false;
}
#endif

/* ---- boot ---------------------------------------------------------------------- */

void ndm_config_boot(void)
{
    const char *from = "flash";

    if (!flash_read(&g_saved))
    {
#if NDM_ENABLE_FAT
        if (sd_read(&g_saved, NDM_CONFIG_SD_PATH, true))
        {
            from = "SD card " NDM_CONFIG_SD_PATH;
        }
        else
        {
            /* First boot: the factory device set plus the images the old
             * /ndm.cfg and the default names give (opened now, recorded). */
            unsigned c;
            uint8_t u;
            ndm_config_defaults(&g_saved);
            ndm_media_config_load();
            for (c = 0u; c < (unsigned)NDM_CTRL_COUNT; c++)
                for (u = 0u; u < ndm_media_ctrl_units((ndm_ctrl)c); u++)
                {
                    const char *n = ndm_media_attached((ndm_ctrl)c, u);
                    const char *kn = ndm_media_ctrl_name((ndm_ctrl)c);
                    ndm_kind k = (strcmp(kn, "floppy") == 0) ? NDM_KIND_FLOPPY :
                                 (strcmp(kn, "smd") == 0) ? NDM_KIND_SMD :
                                 (strcmp(kn, "scsi") == 0) ? NDM_KIND_SCSI :
                                 (strcmp(kn, "wd") == 0) ? NDM_KIND_WINCHESTER : NDM_KIND_NONE;
                    if (n != NULL && k != NDM_KIND_NONE)
                        (void)ndm_config_set_image(&g_saved, k, ndm_media_ctrl_tw((ndm_ctrl)c), u, n);
                }
            from = "factory settings + old /ndm.cfg";
        }
#else
        ndm_config_defaults(&g_saved);
        from = "factory settings";
#endif
        /* Keep it: core 1 is not running yet, so the flash write is safe. */
        if (flash_save(&g_saved, true))
            say("config: copied to flash\r\n");
    }
    g_running = g_saved;
    g_unsaved = false;
    say("config: loaded from %s\r\n", from);
}

void ndm_config_attach_images(void)
{
#if NDM_ENABLE_FAT
    unsigned i;

    for (i = 0u; i < g_running.img_count; i++)
    {
        const ndm_cfg_image *im = &g_running.img[i];
        int slot = ndm_media_slot(ndm_kind_name((ndm_kind)im->kind), im->tw);

        if (slot < 0)
            continue;
        if (ndm_media_attached((ndm_ctrl)slot, im->unit) != NULL &&
            strcmp(ndm_media_attached((ndm_ctrl)slot, im->unit), im->path) == 0)
            continue;   /* already open (first-boot import) */
        if (!ndm_media_attach_quiet((ndm_ctrl)slot, im->unit, im->path))
            say("config: image %s %u unit %u: cannot open %s\r\n",
                ndm_kind_name((ndm_kind)im->kind), (unsigned)im->tw,
                (unsigned)im->unit, im->path);
    }
    ndm_media_set_change_hook(on_media_change);
#endif
}

/* ---- console ---------------------------------------------------------------------- */

/* The text form, with "\r\n" line ends, in pieces small enough for say(). */
static void show(const ndm_config *c)
{
    size_t n = ndm_config_write(c, (char *)g_rec, NDM_CFG_TEXT_MAX);
    char piece[130];
    size_t i, k = 0u;

    for (i = 0u; i < n; i++)
    {
        if (g_rec[i] == '\n')
            piece[k++] = '\r';
        piece[k++] = (char)g_rec[i];
        if (k >= sizeof(piece) - 3u || i + 1u == n)
        {
            piece[k] = '\0';
            PORT->out(piece);
            k = 0u;
        }
    }
}

static ndm_kind kind_arg(const char *s)
{
    unsigned i;
    if (s == NULL)
        return NDM_KIND_NONE;
    if (strcasecmp(s, "wd") == 0)
        return NDM_KIND_WINCHESTER;
    for (i = 1u; i < NDM_KIND_COUNT; i++)
        if (strcasecmp(s, ndm_kind_name((ndm_kind)i)) == 0)
            return (ndm_kind)i;
    return NDM_KIND_NONE;
}

/* 0-prefixed = octal, else decimal. */
static bool num_arg(const char *s, uint32_t *out)
{
    char *end;
    unsigned long v;
    if (s == NULL || *s == '\0')
        return false;
    v = strtoul(s, &end, (s[0] == '0') ? 8 : 10);
    if (*end != '\0')
        return false;
    *out = (uint32_t)v;
    return true;
}

/* What this firmware will leave out of `c` at the next restart. */
static void note_build(const ndm_config *c)
{
#if NDM_ENABLE_BUSSIM
    const char *fw = nd_devices_can_build(c);
    if (fw != NULL)
        say("  note: %s\r\n", fw);
#else
    (void)c;
    say("  note: this firmware has no device registry (bus simulation off)\r\n");
#endif
}

/* A command that was not understood: the form it should have, and where to read on. */
static void usage(const char *form, const char *word)
{
    say("  the form is: config %s\r\n  config help %s explains it\r\n", form, word);
}

/* The kinds, for somebody who typed another word. */
static void no_such_kind(const char *word)
{
    unsigned k;

    say("  '%s' is not a kind of device. The kinds are:", word);
    for (k = 1u; k < NDM_KIND_COUNT; k++)
        say(" %s", ndm_kind_name((ndm_kind)k));
    say("\r\n  config help devices shows their addresses\r\n");
}

static void changed(const char *err)
{
    if (err != NULL)
    {
        say("  refused: %s\r\n  config help trouble explains what to do\r\n", err);
        return;
    }
    g_unsaved = true;
    say("  ok\r\n");
    warn_restart();
    warn_unsaved();
}

void ndm_config_command(const char *args)
{
    char buf[160];
    char *tok[7];
    int  n = 0;
    char *p;

    snprintf(buf, sizeof(buf), "%s", (args != NULL) ? args : "");
    for (p = strtok(buf, " \t"); p != NULL && n < 7; p = strtok(NULL, " \t"))
        tok[n++] = p;

    if (n == 0)
    {
        show(&g_saved);
        warn_restart();
        warn_unsaved();
        return;
    }
    if (strcasecmp(tok[0], "running") == 0)
    {
        show(&g_running);
        return;
    }
    if (strcasecmp(tok[0], "help") == 0 || strcmp(tok[0], "?") == 0)
    {
        ndm_config_help(n > 1 ? tok[1] : NULL);
        return;
    }
    if (strcasecmp(tok[0], "device") == 0 &&
        (n != 4 || (strcasecmp(tok[1], "add") != 0 && strcasecmp(tok[1], "remove") != 0)))
    {
        usage("device add <kind> <thumbwheel>   or: device remove <kind> <thumbwheel>", "devices");
        return;
    }
    if (strcasecmp(tok[0], "device") == 0)
    {
        ndm_kind k = kind_arg(tok[2]);
        uint32_t tw;
        if (k == NDM_KIND_NONE)
        {
            no_such_kind(tok[2]);
            return;
        }
        if (!num_arg(tok[3], &tw) || tw < ndm_kind_min_tw(k) || tw > ndm_kind_max_tw(k))
        {
            say("  %s: the thumbwheel is a number from %u to %u\r\n", ndm_kind_name(k),
                (unsigned)ndm_kind_min_tw(k), (unsigned)ndm_kind_max_tw(k));
            return;
        }
        if (strcasecmp(tok[1], "add") == 0)
        {
            const char *why = ndm_config_add_device(&g_saved, k, (uint8_t)tw);
            if (why == NULL)
                note_build(&g_saved);
            changed(why);
        }
        else
        {
            changed(ndm_config_remove_device(&g_saved, k, (uint8_t)tw) ? NULL : "no such device");
        }
        return;
    }
    if (strcasecmp(tok[0], "memory") == 0)
    {
        uint32_t a, b;
        if (n == 2 && strcasecmp(tok[1], "off") == 0)
            changed(ndm_config_set_memory(&g_saved, false, 0u, 0u));
        else if (n == 3 && num_arg(tok[1], &a) && num_arg(tok[2], &b))
        {
            const char *why = ndm_config_set_memory(&g_saved, true, a, b);
            if (why == NULL)
                note_build(&g_saved);
            changed(why);
        }
        else
            usage("memory <start> <size>   or: memory off", "memory");
        return;
    }
    if (strcasecmp(tok[0], "image") == 0 && n != 5)
    {
        usage("image <kind> <controller> <drive> <file>   for example: image scsi 0 4 X.TAP", "discs");
        return;
    }
    if (strcasecmp(tok[0], "image") == 0)
    {
        ndm_kind k = kind_arg(tok[1]);
        uint32_t tw, unit;
        const char *path = (strcmp(tok[4], "-") == 0) ? "" : tok[4];
        const char *why;

        if (k == NDM_KIND_NONE)
        {
            no_such_kind(tok[1]);
            return;
        }
        if (ndm_kind_units(k) == 0u)
        {
            changed("this device has no disc units");
            return;
        }
        if (!num_arg(tok[2], &tw) || !num_arg(tok[3], &unit) || tw > ndm_kind_max_tw(k) ||
            unit >= ndm_kind_units(k))
        {
            say("  %s: the first number is the controller, %u to %u; the second the %s, 0 to %u\r\n", ndm_kind_name(k),
                (unsigned)ndm_kind_min_tw(k), (unsigned)ndm_kind_max_tw(k),
                (k == NDM_KIND_SCSI) ? "SCSI ID" : "drive", (unsigned)ndm_kind_units(k) - 1u);
            return;
        }
#if NDM_ENABLE_FAT
        if (path[0] != '\0' && in_second_drive(k, (uint8_t)tw, (uint8_t)unit, path))
            return;
#endif
        why = ndm_config_set_image(&g_saved, k, (uint8_t)tw, (uint8_t)unit, path);
        if (why != NULL)
        {
            changed(why);
            return;
        }
#if NDM_ENABLE_FAT
        {   /* running too: open it now */
            int slot = ndm_media_slot(ndm_kind_name(k), (uint8_t)tw);
            bool running = false;
            unsigned i;
            for (i = 0u; i < g_running.dev_count; i++)
                if (g_running.dev[i].kind == (uint8_t)k && g_running.dev[i].tw == (uint8_t)tw)
                    running = true;
            if (running && slot >= 0)
            {
                bool ok;

                g_in_command = true;
                ok = (path[0] == '\0') ? ndm_media_eject((ndm_ctrl)slot, (uint8_t)unit)
                                       : ndm_media_attach((ndm_ctrl)slot, (uint8_t)unit, path);
                g_in_command = false;
                if (!ok && path[0] != '\0')
                    say("  cannot open %s: is it on the SD card? The name is kept in the\r\n"
                        "  configuration. config help trouble explains\r\n", path);
            }
        }
#endif
        /* In words, so that the two numbers cannot be mixed up unseen. */
        say("  %s controller %u, %s %u: %s\r\n", ndm_kind_name(k), (unsigned)tw,
            (k == NDM_KIND_SCSI) ? "SCSI ID" : "drive", (unsigned)unit, (path[0] != '\0') ? path : "empty");
        changed(NULL);
        return;
    }
    if (strcasecmp(tok[0], "save") == 0)
    {
        const bool force = n > 1 && strcasecmp(tok[1], "force") == 0;

        if (n > 1 && !force)
        {
            usage("save   or: save force", "save");
            return;
        }
        if (!force && PORT->ram_in_use())
        {
            say("  NOT saved: the ND-100 is using LOKI's memory right now. While the flash is\r\n"
                "  written LOKI answers nothing, and the program there would probably crash.\r\n"
                "  Stop the ND-100 first, or type 'config save force' to save anyway.\r\n");
            return;
        }
        say("  writing flash: LOKI does not answer the ND bus until it is done\r\n");
        if (flash_save(&g_saved, false))
        {
            g_unsaved = false;
            say("  saved\r\n");
            warn_restart();
        }
        return;
    }
#if NDM_ENABLE_FAT
    if (strcasecmp(tok[0], "sd-save") == 0)
    {
        say(sd_write(&g_saved) ? "  written to %s\r\n" : "  FAILED to write %s\r\n",
            NDM_CONFIG_SD_PATH);
        return;
    }
    if (strcasecmp(tok[0], "sd-load") == 0)
    {
        ndm_config c;
        if (sd_read(&c, NDM_CONFIG_SD_PATH, false))
        {
            g_saved   = c;
            g_unsaved = true;
            say("  loaded %s\r\n", NDM_CONFIG_SD_PATH);
            warn_restart();
            warn_unsaved();
        }
        return;
    }
#endif
    if (strcasecmp(tok[0], "defaults") == 0)
    {
        ndm_config_defaults(&g_saved);
        changed(NULL);
        return;
    }
    if (strcasecmp(tok[0], "restart") == 0)
    {
        if (g_unsaved)
            say("  note: unsaved changes are lost; the restart uses the flash copy\r\n");
        say("  restarting LOKI\r\n");
        PORT->restart();
        return;   /* only reached in the host test: the board does not come back */
    }
    say("  config does not know '%s'\r\n\r\n", tok[0]);
    ndm_config_help(NULL);
}
