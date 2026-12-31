/**************************************************************************
** HOST TEST - new firmware for LOKI itself: the release's list           **
** (ndm_fw_list.c) and writing the free slot (ndm_slot.c), with a flash   **
** that fails or loses power at every step.                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_fw_list.h"
#include "ndm_slot.h"
#include "libxmsg/auth/auth_hash.h"

#define SEC   NDM_SLOT_SECTOR
#define SLOT  (8u * SEC)
#define SIZE  (5u * SEC + 1234u)

static uint8_t  F[SLOT], IMG[SLOT], first[SEC], buf[SEC];
static uint8_t  sha[32];
static unsigned steps, stop_at;      /* flash steps; the power goes at this one */
static bool     bad_bit;             /* one bit does not take                   */
static uint32_t fail_read;           /* the card fails from here; 0 = never     */
static uint32_t quit_at;             /* the user stops here; 0 = never          */
static uint32_t last_done;

static bool src(void *c, uint32_t off, uint8_t *to, uint32_t n)
{
    (void)c;
    if (fail_read != 0u && off + n > fail_read) return false;
    memcpy(to, &IMG[off], n);
    return true;
}
static bool er(void *c, uint32_t off)
{
    (void)c;
    if (off % SEC != 0u || off >= SLOT) { CHECK(false, "erase outside"); return false; }
    if (++steps == stop_at) { memset(&F[off], 0xFF, SEC / 2u); return false; }
    memset(&F[off], 0xFF, SEC);
    return true;
}
static bool wr(void *c, uint32_t off, const uint8_t *b)
{
    uint32_t i, n = SEC;
    (void)c;
    if (++steps == stop_at) n = 256u;
    for (i = 0u; i < n; i++) F[off + i] &= b[i];      /* flash: only 1 -> 0 */
    if (bad_bit && off == 2u * SEC) F[off + 77u] ^= 4u;
    return n == SEC;
}
static const uint8_t *at(void *c, uint32_t off) { (void)c; return &F[off]; }
static bool prog(void *c, uint32_t done, uint32_t size)
{
    (void)c;
    CHECK(done <= size && done >= last_done, "progress goes up");
    last_done = done;
    return quit_at == 0u || done < quit_at;
}
static const ndm_slot_ops OPS = { src, er, wr, at, prog };

static void image(void)
{
    static const uint8_t def[] = { 0xD3,0xDE,0xFF,0xFF, 0x42,0x01,0x21,0x10, 0xFF,0x01,0,0, 0,0,0,0, 0x79,0x35,0x12,0xAB };
    uint32_t i;

    for (i = 0u; i < SLOT; i++) IMG[i] = (uint8_t)rand();
    memcpy(&IMG[0x138], def, sizeof(def));
    auth_sha256(IMG, SIZE, sha);
}

/* An older program is in the slot. */
static void fresh(void)
{
    memset(F, 0x5A, sizeof(F));
    memcpy(F, IMG, SEC);
    steps = 0u; stop_at = 0u; bad_bit = false; fail_read = 0u; quit_at = 0u; last_done = 0u;
}
static ndm_slot_status go(void) { last_done = 0u; return ndm_slot_write(&OPS, NULL, SLOT, SIZE, sha, first, buf); }
static bool program_there(void) { bool t; return ndm_slot_holds_program(F, &t); }

static void list(void)
{
    static const char T[] =
        "# LOKI\r\n"
        "version 0.2.0\r\n"
        "loki.bin.old 1 x y\n"
        "loki.bin 1337612 00112233445566778899aabbccddeeffFFEEDDCCBBAA99887766554433221100 c10f71c5aa01\r\n"
        "loki-esp.bin 923664 0000000000000000000000000000000000000000000000000000000000000001 1a2b3c4d";
    char        v[NDM_FL_VERSION_MAX + 1u];
    ndm_fl_file f;

    printf("1. the list\n");
    CHECK(ndm_fl_version(T, v), "version");
    CHECK_STR_EQ(v, "0.2.0", "version");
    CHECK(ndm_fl_find(T, "loki.bin", &f), "loki.bin");
    CHECK(f.size == 1337612u && f.sha[0] == 0u && f.sha[1] == 0x11u && f.sha[15] == 0xFFu && f.sha[31] == 0u, "all of it");
    CHECK_STR_EQ(f.build, "c10f71c5aa01", "build, without the line end");
    CHECK(ndm_fl_find(T, "loki-esp.bin", &f) && f.sha[31] == 1u, "the last line, no line end");
    CHECK_STR_EQ(f.build, "1a2b3c4d", "build");
    CHECK(!ndm_fl_find(T, "loki", &f) && !ndm_fl_find("", "loki.bin", &f), "not there");
    CHECK(!ndm_fl_version("<html>version</html>", v) && !ndm_fl_version("version", v) &&
          !ndm_fl_version("version 1.2.3.4.5.6.7.8.9", v), "not a list");
    CHECK(!ndm_fl_find("a 12 00 b", "a", &f), "short sum");
    CHECK(!ndm_fl_find("a 0 0000000000000000000000000000000000000000000000000000000000000001 b", "a", &f), "no size");
    CHECK(!ndm_fl_find("a 4294967297 0000000000000000000000000000000000000000000000000000000000000001 b", "a", &f), "too large");
    CHECK(!ndm_fl_find("a 12 000000000000000000000000000000000000000000000000000000000000000g b", "a", &f), "not hex");
    CHECK(!ndm_fl_find("a 12 0000000000000000000000000000000000000000000000000000000000000001", "a", &f), "no build");
    CHECK(!ndm_fl_find("a 12 0000000000000000000000000000000000000000000000000000000000000001 \x1b[2J", "a", &f), "no control characters");
}

int main(void)
{
    uint32_t i;
    bool     trial;
    unsigned all;

    srand(1);
    list();

    printf("2. a program\n");
    image();
    fresh();
    CHECK_EQ(ndm_slot_image_flags(IMG), 0x13Eu, "found");
    CHECK_EQ(go(), NDM_SLOT_OK, "written");
    all = steps;
    CHECK(ndm_slot_holds_program(F, &trial) && trial, "on trial");
    F[0x13Fu] &= 0x7Fu;
    CHECK(memcmp(F, IMG, SIZE) == 0, "else the same bytes");
    for (i = SIZE; i < 6u * SEC; i++) if (F[i] != 0xFFu) break;
    CHECK_EQ(i, 6u * SEC, "erased behind it");
    CHECK_EQ(F[6u * SEC], 0x5Au, "the rest of the slot untouched");
    CHECK_EQ(last_done, SIZE, "progress to the end");

    printf("3. the power goes at every step\n");
    for (i = 1u; i <= all; i++)
    {
        fresh();
        stop_at = i;
        CHECK_EQ(go(), NDM_SLOT_FLASH, "told");
        /* The last step writes the first sector. Cut short it can look like a
         * program, but one on trial: the chip starts that only when asked, and
         * nobody asks after a failure. */
        if (i > 1u && i < all) CHECK(!program_there(), "no half program in the slot");
    }

    printf("4. what goes wrong\n");
    fresh(); bad_bit = true;
    CHECK_EQ(go(), NDM_SLOT_FLASH, "read back different"); CHECK(!program_there(), "not a program");
    fresh(); fail_read = 3u * SEC;
    CHECK_EQ(go(), NDM_SLOT_READ, "card"); CHECK(!program_there(), "not a program");
    fresh(); fail_read = 1u;
    CHECK_EQ(go(), NDM_SLOT_READ, "card at once"); CHECK(program_there(), "the old one is still there");
    fresh(); quit_at = 2u * SEC;
    CHECK_EQ(go(), NDM_SLOT_STOPPED, "stopped"); CHECK(!program_there(), "not a program");
    fresh(); IMG[4u * SEC] ^= 1u;
    CHECK_EQ(go(), NDM_SLOT_SUM, "one bit in the file"); CHECK(!program_there(), "not a program");
    IMG[4u * SEC] ^= 1u;
    fresh();
    CHECK_EQ(ndm_slot_write(&OPS, NULL, SLOT, SLOT + 1u, sha, first, buf), NDM_SLOT_TOO_BIG, "too big");
    CHECK_EQ(ndm_slot_write(&OPS, NULL, SLOT, 100u, sha, first, buf), NDM_SLOT_NOT_LOKI, "too small");
    IMG[0x13Fu] = 0x11u;                         /* RISC-V */
    CHECK_EQ(go(), NDM_SLOT_NOT_LOKI, "another processor's");
    IMG[0x13Fu] = 0x10u; IMG[0x138u] = 0u;
    CHECK_EQ(go(), NDM_SLOT_NOT_LOKI, "no mark at all");
    CHECK(program_there() && steps == 0u, "the flash was left alone");

    TD_DONE();
}
