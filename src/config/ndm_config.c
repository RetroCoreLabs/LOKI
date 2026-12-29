/**************************************************************************
** LOKI CONFIGURATION - see ndm_config.h.                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include <stdarg.h>

#include "ndm_config.h"

/* ---- kinds: what each NDDeviceCore init accepts ------------------------ *
 * min_tw, max_tw and the IOX bases are read from the cores' thumbwheel switches:
 *   terminal    nd_terminal.c    TERM_DEFS[]  (52 rows; 0 and 1 are the same)
 *   lineprinter nd_lineprinter.c LP_DEFS[]    (0430, 0434)
 *   tape400     nd_tape400.c     0400, 0404
 *   floppy      nd_floppy_dma.c  01560, 01570; drive select 2 bits = 4 units
 *   smd         nd_smd.c         01540, 01550, 0540, 0550; ND_SMD_MAX_UNITS 4
 *   winchester  nd_winchester.c  0500, 0510; ND_WD_MAX_UNITS 2
 *   scsi        nd_scsi.c        0144300, 0144400, 0144500, 0144600; a unit is a SCSI
 *                                ID, 0 to 6 (7 is the controller itself)
 *   hdlc        nd_hdlc.c        thumbwheels 1..5: 01640, 01660, .. 01740
 * test/host/test_config.c checks both limits against the real init functions. */
typedef struct
{
    const char *name;
    uint8_t     min_tw;
    uint8_t     max_tw;
    uint8_t     units;
} kind_desc;

static const kind_desc KIND[NDM_KIND_COUNT] = {
    { NULL,          0u, 0u,  0u },
    { "terminal",    0u, 51u, 0u },
    { "lineprinter", 0u, 1u,  0u },
    { "tape",        0u, 1u,  0u },
    { "floppy",      0u, 1u,  4u },
    { "smd",         0u, 3u,  4u },
    { "winchester",  0u, 1u,  2u },
    { "hdlc",        1u, 5u,  0u },
    { "scsi",        0u, 3u,  7u },
};

static const uint16_t TERM_BASE[52] = {
    0300, 0300, 0310, 0320, 0330, 0340, 0350, 0360, 0370,
    01300, 01310, 01320, 01330,
    /* rows 12..51 are not needed for a base readout beyond these; 0 = look
     * it up in the core (ndm_kind_iox reports 0 and callers show "?") */
};

const char *ndm_kind_name(ndm_kind k)
{
    return ((unsigned)k < NDM_KIND_COUNT) ? KIND[k].name : NULL;
}

uint8_t ndm_kind_min_tw(ndm_kind k)
{
    return ((unsigned)k < NDM_KIND_COUNT) ? KIND[k].min_tw : 0u;
}

uint8_t ndm_kind_max_tw(ndm_kind k)
{
    return ((unsigned)k < NDM_KIND_COUNT) ? KIND[k].max_tw : 0u;
}

uint8_t ndm_kind_units(ndm_kind k)
{
    return ((unsigned)k < NDM_KIND_COUNT) ? KIND[k].units : 0u;
}

uint16_t ndm_kind_iox(ndm_kind k, uint8_t tw)
{
    static const uint16_t LP[2] = { 0430, 0434 };
    static const uint16_t TP[2] = { 0400, 0404 };
    static const uint16_t FL[2] = { 01560, 01570 };
    static const uint16_t SM[4] = { 01540, 01550, 0540, 0550 };
    static const uint16_t WD[2] = { 0500, 0510 };
    static const uint16_t SC[4] = { 0144300, 0144400, 0144500, 0144600 };
    static const uint16_t HD[6] = { 0, 01640, 01660, 01700, 01720, 01740 };

    if (tw < ndm_kind_min_tw(k) || tw > ndm_kind_max_tw(k))
        return 0u;
    switch (k)
    {
    case NDM_KIND_TERMINAL:    return TERM_BASE[tw];
    case NDM_KIND_LINEPRINTER: return LP[tw];
    case NDM_KIND_TAPE400:     return TP[tw];
    case NDM_KIND_FLOPPY:      return FL[tw];
    case NDM_KIND_SMD:         return SM[tw];
    case NDM_KIND_WINCHESTER:  return WD[tw];
    case NDM_KIND_HDLC:        return HD[tw];
    case NDM_KIND_SCSI:        return SC[tw];
    default:                   return 0u;
    }
}

static ndm_kind kind_from(const char *s, size_t n)
{
    unsigned k;
    for (k = 1u; k < NDM_KIND_COUNT; k++)
        if (strlen(KIND[k].name) == n && strncmp(KIND[k].name, s, n) == 0)
            return (ndm_kind)k;
    /* the old /ndm.cfg name */
    if (n == 2u && strncmp(s, "wd", 2u) == 0)
        return NDM_KIND_WINCHESTER;
    return NDM_KIND_NONE;
}

/* ---- editing --------------------------------------------------------------- */

static int find_dev(const ndm_config *c, ndm_kind k, uint8_t tw)
{
    unsigned i;
    for (i = 0u; i < c->dev_count; i++)
        if (c->dev[i].kind == (uint8_t)k && c->dev[i].tw == tw)
            return (int)i;
    return -1;
}

static int find_img(const ndm_config *c, ndm_kind k, uint8_t tw, uint8_t unit)
{
    unsigned i;
    for (i = 0u; i < c->img_count; i++)
        if (c->img[i].kind == (uint8_t)k && c->img[i].tw == tw && c->img[i].unit == unit)
            return (int)i;
    return -1;
}

/* Terminal thumbwheels 0 and 1 are the same address: one or the other. */
static bool same_address(ndm_kind k, uint8_t a, uint8_t b)
{
    if (k == NDM_KIND_TERMINAL && a <= 1u && b <= 1u)
        return true;
    return a == b;
}

const char *ndm_config_add_device(ndm_config *c, ndm_kind k, uint8_t tw)
{
    unsigned i;

    if (ndm_kind_name(k) == NULL)
        return "unknown device kind";
    if (tw < ndm_kind_min_tw(k) || tw > ndm_kind_max_tw(k))
        return "thumbwheel out of range for this device";
    for (i = 0u; i < c->dev_count; i++)
        if (c->dev[i].kind == (uint8_t)k && same_address(k, c->dev[i].tw, tw))
            return "a device of this kind already uses that address";
    if (c->dev_count >= NDM_CFG_MAX_DEVICES)
        return "device table full";
    c->dev[c->dev_count].kind = (uint8_t)k;
    c->dev[c->dev_count].tw   = tw;
    c->dev_count++;
    return NULL;
}

bool ndm_config_remove_device(ndm_config *c, ndm_kind k, uint8_t tw)
{
    int d = find_dev(c, k, tw);
    unsigned i, o;

    if (d < 0)
        return false;
    memmove(&c->dev[d], &c->dev[d + 1], (c->dev_count - (unsigned)d - 1u) * sizeof(c->dev[0]));
    c->dev_count--;
    for (i = 0u, o = 0u; i < c->img_count; i++)
        if (!(c->img[i].kind == (uint8_t)k && c->img[i].tw == tw))
            c->img[o++] = c->img[i];
    c->img_count = (uint8_t)o;
    return true;
}

const char *ndm_config_set_image(ndm_config *c, ndm_kind k, uint8_t tw, uint8_t unit,
                                 const char *path)
{
    int i = find_img(c, k, tw, unit);

    if (ndm_kind_units(k) == 0u)
        return "this device has no disc units";
    if (unit >= ndm_kind_units(k))
        return "unit out of range for this device";
    if (find_dev(c, k, tw) < 0)
        return "no such controller (add the device first)";
    if (path == NULL || path[0] == '\0')
    {
        if (i >= 0)
        {
            memmove(&c->img[i], &c->img[i + 1], (c->img_count - (unsigned)i - 1u) * sizeof(c->img[0]));
            c->img_count--;
        }
        return NULL;
    }
    if (strlen(path) >= NDM_CFG_PATH_MAX)
        return "file name too long";
    if (strchr(path, ' ') != NULL || strchr(path, '\t') != NULL)
        return "file name with a space";
    if (i < 0)
    {
        if (c->img_count >= NDM_CFG_MAX_IMAGES)
            return "image table full";
        i = c->img_count++;
        c->img[i].kind = (uint8_t)k;
        c->img[i].tw   = tw;
        c->img[i].unit = unit;
    }
    strcpy(c->img[i].path, path);
    return NULL;
}

const char *ndm_config_image(const ndm_config *c, ndm_kind k, uint8_t tw, uint8_t unit)
{
    int i = find_img(c, k, tw, unit);
    return (i >= 0) ? c->img[i].path : NULL;
}

const char *ndm_config_set_memory(ndm_config *c, bool on, uint32_t start, uint32_t size)
{
    if (!on)
    {
        c->mem_on = false;
        return NULL;
    }
    if (size == 0u)
        return "memory size 0";
    if ((start % NDM_MEM_UNIT_WORDS) != 0u || (size % NDM_MEM_UNIT_WORDS) != 0u)
        return "memory start and size must be multiples of 040000 (16K words)";
    if (start >= NDM_MEM_MAX_WORDS || size > NDM_MEM_MAX_WORDS - start)
        return "memory runs past 16M words (the 24-bit ND address)";
    c->mem_on    = true;
    c->mem_start = start;
    c->mem_size  = size;
    return NULL;
}

void ndm_config_defaults(ndm_config *c)
{
    uint8_t tw;

    memset(c, 0, sizeof(*c));
    for (tw = 1u; tw <= 4u; tw++)
        (void)ndm_config_add_device(c, NDM_KIND_TERMINAL, tw);
    (void)ndm_config_add_device(c, NDM_KIND_LINEPRINTER, 0u);
    (void)ndm_config_add_device(c, NDM_KIND_FLOPPY, 0u);
    (void)ndm_config_add_device(c, NDM_KIND_SMD, 0u);
}

/* ---- text ------------------------------------------------------------------ */

typedef struct
{
    const char *p;
    size_t      n;
} tok;

static unsigned split(const char *s, size_t len, tok *t, unsigned max)
{
    unsigned n = 0u;
    size_t i = 0u;

    while (i < len && n < max)
    {
        while (i < len && (s[i] == ' ' || s[i] == '\t'))
            i++;
        if (i >= len)
            break;
        t[n].p = &s[i];
        while (i < len && s[i] != ' ' && s[i] != '\t')
            i++;
        t[n].n = (size_t)(&s[i] - t[n].p);
        n++;
    }
    return n;
}

static bool tok_is(const tok *t, const char *w)
{
    return t->n == strlen(w) && strncmp(t->p, w, t->n) == 0;
}

/* Whole token as a number. 0-prefixed = octal (ND values), else decimal. */
static bool tok_num(const tok *t, uint32_t *out)
{
    char b[16];
    char *end;
    unsigned long v;

    if (t->n == 0u || t->n >= sizeof(b))
        return false;
    memcpy(b, t->p, t->n);
    b[t->n] = '\0';
    if (!isdigit((unsigned char)b[0]))
        return false;
    v = strtoul(b, &end, (b[0] == '0') ? 8 : 10);
    if (*end != '\0' || v > 0xFFFFFFFFul)
        return false;
    *out = (uint32_t)v;
    return true;
}

static const char *parse_line(ndm_config *c, const char *s, size_t len)
{
    tok t[6];
    unsigned n;
    uint32_t a, b, u;
    ndm_kind k;
    const char *eq = memchr(s, '=', len);

    /* old /ndm.cfg form: "floppy.1 = /floppy/X.IMG" */
    if (eq != NULL)
    {
        const char *dot = memchr(s, '.', (size_t)(eq - s));
        tok key, unit, val;
        if (dot == NULL)
            return "'=' line without kind.unit";
        if (split(s, (size_t)(dot - s), &key, 1u) != 1u ||
            split(dot + 1, (size_t)(eq - dot - 1), &unit, 1u) != 1u ||
            split(eq + 1, (size_t)(s + len - eq - 1), &val, 1u) != 1u)
            return "bad kind.unit = file line";
        k = kind_from(key.p, key.n);
        if (k == NDM_KIND_NONE || !tok_num(&unit, &u) || u > 255u)
            return "bad kind or unit";
        {
            char path[NDM_CFG_PATH_MAX];
            if (val.n >= sizeof(path))
                return "file name too long";
            memcpy(path, val.p, val.n);
            path[val.n] = '\0';
            if (find_dev(c, k, 0u) < 0)
                (void)ndm_config_add_device(c, k, 0u);
            return ndm_config_set_image(c, k, 0u, (uint8_t)u, path);
        }
    }

    n = split(s, len, t, 6u);
    if (n == 0u)
        return NULL;
    if (tok_is(&t[0], "device"))
    {
        if (n != 3u)
            return "expected: device <kind> <thumbwheel>";
        k = kind_from(t[1].p, t[1].n);
        if (k == NDM_KIND_NONE)
            return "unknown device kind";
        if (!tok_num(&t[2], &a) || a > 255u)
            return "bad thumbwheel";
        return ndm_config_add_device(c, k, (uint8_t)a);
    }
    if (tok_is(&t[0], "memory"))
    {
        if (n == 2u && tok_is(&t[1], "off"))
            return ndm_config_set_memory(c, false, 0u, 0u);
        if (n != 3u || !tok_num(&t[1], &a) || !tok_num(&t[2], &b))
            return "expected: memory <start> <size>  (words, octal)  or  memory off";
        return ndm_config_set_memory(c, true, a, b);
    }
    if (tok_is(&t[0], "image"))
    {
        char path[NDM_CFG_PATH_MAX];
        if (n != 5u)
            return "expected: image <kind> <thumbwheel> <unit> <file>";
        k = kind_from(t[1].p, t[1].n);
        if (k == NDM_KIND_NONE || !tok_num(&t[2], &a) || a > 255u ||
            !tok_num(&t[3], &u) || u > 255u)
            return "bad kind, thumbwheel or unit";
        if (t[4].n >= sizeof(path))
            return "file name too long";
        memcpy(path, t[4].p, t[4].n);
        path[t[4].n] = '\0';
        return ndm_config_set_image(c, k, (uint8_t)a, (uint8_t)u, path);
    }
    return "unknown line";
}

unsigned ndm_config_parse(ndm_config *c, const char *text, size_t len,
                          ndm_config_err_fn err, void *ctx)
{
    size_t i = 0u;
    unsigned line = 0u, bad = 0u;

    memset(c, 0, sizeof(*c));
    while (i < len)
    {
        size_t s = i, e;
        const char *why;

        while (i < len && text[i] != '\n')
            i++;
        e = i;
        if (i < len)
            i++;
        line++;
        if (e > s && text[e - 1] == '\r')
            e--;
        {
            const char *h = memchr(&text[s], '#', e - s);
            if (h != NULL)
                e = (size_t)(h - text);
        }
        why = parse_line(c, &text[s], e - s);
        if (why != NULL)
        {
            bad++;
            if (err != NULL)
                err(ctx, line, why);
        }
    }
    return bad;
}

typedef struct
{
    char  *buf;
    size_t size, len;
    bool   full;
} out;

static void emit(out *o, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

static void emit(out *o, const char *fmt, ...)
{
    va_list ap;
    int n;

    if (o->full)
        return;
    va_start(ap, fmt);
    n = vsnprintf(o->buf + o->len, o->size - o->len, fmt, ap);
    va_end(ap);
    if (n < 0 || (size_t)n >= o->size - o->len)
    {
        o->full = true;
        return;
    }
    o->len += (size_t)n;
}

size_t ndm_config_write(const ndm_config *c, char *buf, size_t size)
{
    out o = { buf, size, 0u, false };
    unsigned i;

    if (size == 0u)
        return 0u;
    buf[0] = '\0';
    emit(&o, "# LOKI configuration\n");
    if (c->dev_count > 0u)
        emit(&o, "# device: kind, its number (thumbwheel)\n");
    for (i = 0u; i < c->dev_count; i++)
    {
        uint16_t iox = ndm_kind_iox((ndm_kind)c->dev[i].kind, c->dev[i].tw);
        if (iox != 0u)
            emit(&o, "device %s %u   # IOX %04o\n", ndm_kind_name((ndm_kind)c->dev[i].kind),
                 (unsigned)c->dev[i].tw, (unsigned)iox);
        else
            emit(&o, "device %s %u\n", ndm_kind_name((ndm_kind)c->dev[i].kind),
                 (unsigned)c->dev[i].tw);
    }
    if (c->mem_on)
        emit(&o, "memory 0%lo 0%lo\n", (unsigned long)c->mem_start, (unsigned long)c->mem_size);
    else
        emit(&o, "memory off\n");
    if (c->img_count > 0u)
        emit(&o, "# image: kind, number of the controller, drive on it (scsi: the ID), file\n");
    for (i = 0u; i < c->img_count; i++)
        emit(&o, "image %s %u %u %s\n", ndm_kind_name((ndm_kind)c->img[i].kind),
             (unsigned)c->img[i].tw, (unsigned)c->img[i].unit, c->img[i].path);
    return o.full ? 0u : o.len;
}

bool ndm_config_equal(const ndm_config *a, const ndm_config *b)
{
    unsigned i;
    const char *p;

    if (ndm_config_needs_restart(a, b) || a->img_count != b->img_count)
        return false;
    for (i = 0u; i < a->img_count; i++)
    {
        p = ndm_config_image(b, (ndm_kind)a->img[i].kind, a->img[i].tw, a->img[i].unit);
        if (p == NULL || strcmp(p, a->img[i].path) != 0)
            return false;
    }
    return true;
}

bool ndm_config_needs_restart(const ndm_config *running, const ndm_config *saved)
{
    unsigned i;

    if (running->dev_count != saved->dev_count || running->mem_on != saved->mem_on)
        return true;
    if (running->mem_on && (running->mem_start != saved->mem_start ||
                            running->mem_size != saved->mem_size))
        return true;
    for (i = 0u; i < running->dev_count; i++)
        if (find_dev(saved, (ndm_kind)running->dev[i].kind, running->dev[i].tw) < 0)
            return true;
    return false;
}

/* ---- flash record ------------------------------------------------------------ */

static uint32_t crc32(const uint8_t *d, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    size_t i;
    int b;
    for (i = 0u; i < n; i++)
    {
        c ^= d[i];
        for (b = 0; b < 8; b++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

size_t ndm_config_record_build(uint8_t *rec, size_t size, const char *text, size_t len)
{
    if (len > NDM_CFG_TEXT_MAX || size < NDM_CFG_REC_HDR + len)
        return 0u;
    put32(&rec[0], NDM_CFG_REC_MAGIC);
    put32(&rec[4], NDM_CFG_REC_VERSION);
    put32(&rec[8], (uint32_t)len);
    put32(&rec[12], crc32((const uint8_t *)text, len));
    memmove(&rec[NDM_CFG_REC_HDR], text, len);   /* text may already be there */
    return NDM_CFG_REC_HDR + len;
}

bool ndm_config_record_check(const uint8_t *rec, size_t size, const char **text, size_t *len)
{
    uint32_t n;

    if (size < NDM_CFG_REC_HDR || get32(&rec[0]) != NDM_CFG_REC_MAGIC ||
        get32(&rec[4]) != NDM_CFG_REC_VERSION)
        return false;
    n = get32(&rec[8]);
    if (n > NDM_CFG_TEXT_MAX || n > size - NDM_CFG_REC_HDR)
        return false;
    if (crc32(&rec[NDM_CFG_REC_HDR], n) != get32(&rec[12]))
        return false;
    *text = (const char *)&rec[NDM_CFG_REC_HDR];
    *len  = n;
    return true;
}
