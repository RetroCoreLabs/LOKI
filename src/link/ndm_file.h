/**************************************************************************
** COMPANION LINK - files on LOKI's SD card, for the ESP32                **
**                                                                        **
** FILE_* messages (docs/COMPANION-LINK.md section 6.5), both ends:       **
**   RP2350: ndm_file_srv, owns the card and decides what is allowed;     **
**   ESP32:  ndm_file_cli, used by the FTP server.                        **
**                                                                        **
** One operation at a time. A file, or a folder's list, is a stream of    **
** FILE_DATA. The receiving end says with FILE_ROOM how far the sender    **
** may go, so neither end is ever sent more than it can hold. Every       **
** message carries the TAG of the operation it belongs to; anything with  **
** another TAG is old and dropped.                                        **
**                                                                        **
** THE ND-100 COMES FIRST. Card access happens only in ndm_file_srv_work()**
** (a task of the lowest priority on core 0), at most NDM_FILE_CHUNK      **
** bytes at a time, and before each one ops->wait_turn() stands back      **
** while an emulated disc has work for the card. Core 1, which answers    **
** the bus, never comes here.                                             **
**                                                                        **
** Plain C11, no SDK; tested on the PC (test_ftp.c).                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_FILE_H
#define NDM_FILE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "ndm_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_FILE_PATH_MAX   200u
#define NDM_FILE_CHUNK     4096u    /* one card access                         */
#define NDM_FILE_RING      8192u    /* two of them; a power of two             */

typedef enum { NDM_FILE_READ = 1, NDM_FILE_WRITE = 2, NDM_FILE_LIST = 3 } ndm_file_mode;

#define NDM_FILE_IS_FOLDER  0x01u
#define NDM_FILE_IS_RO      0x02u
#define NDM_FILE_IS_USED    0x04u   /* attached to an emulated drive           */

typedef struct
{
    uint8_t  flags;
    uint32_t size;                  /* 0xFFFFFFFF: 4 GB or more                */
    uint32_t time;                  /* as on the card: FAT date << 16 | time; 0 = none */
    char     name[256];             /* only in a list                          */
} ndm_file_info;

/* In a list each entry is: u8 flags, u32 size, u32 time, u8 name length, name. */
#define NDM_FILE_ENTRY_HDR 10u
#define NDM_FILE_ENTRY_MAX (NDM_FILE_ENTRY_HDR + 255u)

/* ---- RP2350 end ------------------------------------------------------------ */
/* Card access; each returns 0 or an ndm_link_err_code. */
typedef struct
{
    void    (*lock)(void *ctx);                 /* against the link task       */
    void    (*unlock)(void *ctx);
    void    (*wait_turn)(void *ctx);            /* until the ND needs no disc  */
    void    (*changed)(void *ctx);              /* there is something to send  */
    uint8_t (*open)(void *ctx, uint8_t mode, uint32_t start, const char *path, ndm_file_info *info);
    uint8_t (*read)(void *ctx, uint8_t *to, uint32_t n, uint32_t *got);
    uint8_t (*write)(void *ctx, const uint8_t *from, uint32_t n);
    uint8_t (*next)(void *ctx, ndm_file_info *entry);       /* name "" = end   */
    /* keep = false: throw a half written file away */
    uint8_t (*close)(void *ctx, bool keep);
    uint8_t (*stat)(void *ctx, const char *path, ndm_file_info *info);
    uint8_t (*remove)(void *ctx, const char *path);
    uint8_t (*rename)(void *ctx, const char *from, const char *to);
    uint8_t (*mkdir)(void *ctx, const char *path);
} ndm_file_ops;

typedef enum
{
    NDM_FS_IDLE = 0,
    NDM_FS_ASKED,       /* ndm_file_srv_work() has to start it                 */
    NDM_FS_STREAM,      /* open: data moves                                    */
    NDM_FS_ENDING       /* closed; the rest of the data, then the result       */
} ndm_file_srv_state;

typedef struct
{
    const ndm_file_ops *ops;
    void               *ctx;
    ndm_file_srv_state  state;
    uint8_t             type, tag, mode;
    uint32_t            start;
    char                path[NDM_FILE_PATH_MAX + 1u];
    char                path2[NDM_FILE_PATH_MAX + 1u];
    bool                is_open;    /* the worker's: the card side is open     */
    bool                drop;       /* the ESP restarted or gave up            */
    bool                closing, keep;
    bool                opened_due;
    ndm_file_info       info;
    uint8_t             status;
    uint32_t            head, tail; /* stream positions: put in, taken out     */
    uint32_t            room;       /* how far the sender may go               */
    bool                refuse_due;
    uint8_t             refuse_tag, refuse_status;
    uint8_t             ring[NDM_FILE_RING];
} ndm_file_srv;

void ndm_file_srv_init(ndm_file_srv *s, const ndm_file_ops *ops, void *ctx);
/* These three under the lock (the link task holds it). */
bool ndm_file_srv_handle(ndm_file_srv *s, const ndm_link_msg *m);
void ndm_file_srv_fill(ndm_file_srv *s, ndm_link_payload *p);
void ndm_file_srv_peer_reset(ndm_file_srv *s);
/** One step of card work, NOT under the lock. @return false: nothing to do. */
bool ndm_file_srv_work(ndm_file_srv *s);

/** The same file? Card names do not tell upper from lower case. */
bool ndm_file_path_same(const char *a, const char *b);
/** Is `path` the folder `dir`, or inside it? */
bool ndm_file_path_in(const char *path, const char *dir);

/* ---- ESP32 end ------------------------------------------------------------- */
typedef enum { NDM_FC_IDLE = 0, NDM_FC_WAIT, NDM_FC_STREAM, NDM_FC_ENDED } ndm_file_cli_state;

typedef struct
{
    ndm_file_cli_state state;
    uint8_t            type, tag, mode;
    bool               due;
    uint8_t            req[NDM_LINK_MSG_MAX_DATA];
    uint16_t           req_len;
    uint8_t            status;      /* when ENDED: 0 or an ndm_link_err_code   */
    ndm_file_info      info;        /* after OPENED, or a stat                 */
    bool               close_due, close_keep, close_sent;
    uint32_t           head, tail, room, room_sent;
    uint8_t            ring[NDM_FILE_RING];
} ndm_file_cli;

#define NDM_FC_LINK_LOST 100u       /* status: the RP2350 restarted            */

void ndm_file_cli_init(ndm_file_cli *c);
/** Start an operation. @return false while another one runs. */
bool ndm_file_cli_open(ndm_file_cli *c, ndm_file_mode mode, uint32_t start, const char *path);
bool ndm_file_cli_stat(ndm_file_cli *c, const char *path);
bool ndm_file_cli_remove(ndm_file_cli *c, const char *path);
bool ndm_file_cli_rename(ndm_file_cli *c, const char *from, const char *to);
bool ndm_file_cli_mkdir(ndm_file_cli *c, const char *path);

/** Data of a file or list being read. ENDED does not mean all was taken:
 *  read until this gives 0. */
size_t ndm_file_cli_read(ndm_file_cli *c, uint8_t *to, size_t n);
/** @return how much was taken; the rest when there is room again. */
size_t ndm_file_cli_write(ndm_file_cli *c, const uint8_t *from, size_t n);
/** End it: a written file is kept or thrown away; reading stops. Then wait
 *  for ENDED. */
void ndm_file_cli_close(ndm_file_cli *c, bool keep);

/** Data that ndm_file_cli_read() can give now. */
size_t ndm_file_cli_waiting(const ndm_file_cli *c);

/* ---- for the servers on top of it (FTP, SFTP) ---- */
/** `cwd` + what was typed, without "." and "..", into out[NDM_FILE_PATH_MAX + 1].
 *  @return false: too long, or a character no name on the card may have. */
bool ndm_file_path_make(char *out, const char *cwd, const char *typed);
/** What went wrong, for a person. */
const char *ndm_file_why(uint8_t status);
/** The next entry of a folder being read. @return false: not all of it is here
 *  yet (or, once ENDED, there are no more). */
bool ndm_file_cli_entry(ndm_file_cli *c, ndm_file_info *e);
/** An entry as a line of `ls -l`, with no line end. @return its length. */
int  ndm_file_ls_line(char *to, size_t cap, const ndm_file_info *e);
#define NDM_FILE_LS_MAX 320u        /* 48 + a name of 255 letters              */

bool ndm_file_cli_handle(ndm_file_cli *c, const ndm_link_msg *m);
void ndm_file_cli_fill(ndm_file_cli *c, ndm_link_payload *p);
void ndm_file_cli_peer_reset(ndm_file_cli *c);

#ifdef __cplusplus
}
#endif

#endif /* NDM_FILE_H */
