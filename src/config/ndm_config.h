/**************************************************************************
** LOKI CONFIGURATION - what the card is, kept over power-off            **
**                                                                        **
** Which ND devices LOKI emulates, at which thumbwheel (IOX address),      **
** several controllers of one type, the memory card (on/off, start,       **
** size), and which image on the SD card each disc unit uses.             **
**                                                                        **
** ONE FORMAT: plain text, one item per line, the same in the RP2350's    **
** flash (the master copy, behind a header with a CRC) and in the SD      **
** card file /loki.cfg (for editing on a PC, and as a backup):            **
**                                                                        **
**   # comment                                                            **
**   device terminal 1          kind, thumbwheel                          **
**   device floppy 0                                                      **
**   device floppy 1            a second floppy controller                **
**   memory 010000000 04000000  start and size in words, OCTAL;           **
**                              multiples of 040000 (16K words)           **
**   memory off                                                           **
**   image floppy 0 1 /floppy/CPM.IMG   kind, thumbwheel, unit, file      **
**                                                                        **
** The old /ndm.cfg image lines ("floppy.1 = /floppy/X.IMG") are read as  **
** thumbwheel 0 of that kind.                                             **
**                                                                        **
** A controller is named by kind + thumbwheel; two of the same kind must  **
** have different thumbwheels. Every number is checked against what the   **
** device core accepts (see ndm_config.c; the host test cross-checks it   **
** against the real NDDeviceCore init functions).                         **
**                                                                        **
** Plain C11: no pico-sdk, no FatFs, no flash. Host-tested                **
** (test/host/test_config.c).                                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_CONFIG_H
#define NDM_CONFIG_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    NDM_KIND_NONE = 0,
    NDM_KIND_TERMINAL,
    NDM_KIND_LINEPRINTER,
    NDM_KIND_TAPE400,       /* paper tape reader */
    NDM_KIND_FLOPPY,
    NDM_KIND_SMD,
    NDM_KIND_WINCHESTER,
    NDM_KIND_HDLC,
    NDM_KIND_SCSI,          /* its units are the SCSI IDs */
    NDM_KIND_COUNT
} ndm_kind;

#define NDM_CFG_MAX_DEVICES   16u
#define NDM_CFG_MAX_IMAGES    16u
#define NDM_CFG_PATH_MAX      64u     /* incl. NUL */
#define NDM_CFG_TEXT_MAX    3072u     /* text form, fits the flash sector with its header */

#define NDM_MEM_UNIT_WORDS  040000u   /* the memory card's switch step: 16K words */
#define NDM_MEM_MAX_WORDS   (1024u * NDM_MEM_UNIT_WORDS)   /* 16M words: 24-bit ND address */

typedef struct
{
    uint8_t kind;           /* ndm_kind */
    uint8_t tw;             /* thumbwheel */
} ndm_cfg_device;

typedef struct
{
    uint8_t kind;
    uint8_t tw;
    uint8_t unit;
    char    path[NDM_CFG_PATH_MAX];
} ndm_cfg_image;

typedef struct ndm_config
{
    ndm_cfg_device dev[NDM_CFG_MAX_DEVICES];
    uint8_t        dev_count;
    bool           mem_on;
    uint32_t       mem_start;       /* words */
    uint32_t       mem_size;        /* words */
    ndm_cfg_image  img[NDM_CFG_MAX_IMAGES];
    uint8_t        img_count;
} ndm_config;

/* ---- the device kinds ------------------------------------------------- */

/** Name as written in the text ("terminal", "floppy", ...), or NULL. */
const char *ndm_kind_name(ndm_kind k);

/** Lowest and highest thumbwheel the device core accepts for this kind.
 *  (The HDLC card counts from 1.) */
uint8_t ndm_kind_min_tw(ndm_kind k);
uint8_t ndm_kind_max_tw(ndm_kind k);

/** Disc units per controller (0 = not a disc). */
uint8_t ndm_kind_units(ndm_kind k);

/** IOX base address of kind at thumbwheel (0 if invalid). */
uint16_t ndm_kind_iox(ndm_kind k, uint8_t tw);

/* ---- editing ------------------------------------------------------------ */

/** The factory setting: the device set LOKI has always built (terminals 1-4,
 *  line printer 0, floppy 0, SMD 0), memory off, no images. */
void ndm_config_defaults(ndm_config *c);

/** Add a device. @return NULL on success, else a message saying why not. */
const char *ndm_config_add_device(ndm_config *c, ndm_kind k, uint8_t tw);

/** Remove a device and its images. @return false if there was none. */
bool ndm_config_remove_device(ndm_config *c, ndm_kind k, uint8_t tw);

/** Set (path non-empty) or clear (path NULL or "") the image of a unit.
 *  @return NULL on success, else a message. */
const char *ndm_config_set_image(ndm_config *c, ndm_kind k, uint8_t tw, uint8_t unit,
                                 const char *path);

/** The image of a unit, or NULL. */
const char *ndm_config_image(const ndm_config *c, ndm_kind k, uint8_t tw, uint8_t unit);

/** Memory card on with start and size in words, or off.
 *  @return NULL on success, else a message. */
const char *ndm_config_set_memory(ndm_config *c, bool on, uint32_t start, uint32_t size);

/* ---- text ---------------------------------------------------------------- */

/** Parse text into c (which is cleared first: an empty text is an empty
 *  card). Bad lines are skipped; for each, `err` (if not NULL) is called
 *  with the line number and the reason. @return the number of bad lines. */
typedef void (*ndm_config_err_fn)(void *ctx, unsigned line, const char *why);
unsigned ndm_config_parse(ndm_config *c, const char *text, size_t len,
                          ndm_config_err_fn err, void *ctx);

/** Write c as text into buf. @return length (excluding NUL), or 0 if it did
 *  not fit. */
size_t ndm_config_write(const ndm_config *c, char *buf, size_t size);

/** True if a and b describe the same card (device order ignored). */
bool ndm_config_equal(const ndm_config *a, const ndm_config *b);

/** True if a change from `running` to `saved` needs a restart to take
 *  effect (devices, thumbwheels, memory). Images do not. */
bool ndm_config_needs_restart(const ndm_config *running, const ndm_config *saved);

/* ---- the flash record: header + text ------------------------------------ */

#define NDM_CFG_REC_MAGIC   0x4C4F4B43u   /* "LOKC" */
#define NDM_CFG_REC_VERSION 1u
#define NDM_CFG_REC_HDR     16u

/** Wrap text in a record: magic, version, length, CRC-32 of the text.
 *  The text may already be in place at rec + NDM_CFG_REC_HDR (no second
 *  buffer needed). @return the record length, or 0 if it does not fit. */
size_t ndm_config_record_build(uint8_t *rec, size_t size, const char *text, size_t len);

/** Check a record (e.g. the flash sector). On success *text / *len point
 *  into it. @return false if blank, corrupt or another version. */
bool ndm_config_record_check(const uint8_t *rec, size_t size, const char **text, size_t *len);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CONFIG_H */
