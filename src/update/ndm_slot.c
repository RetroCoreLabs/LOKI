/**************************************************************************
** PROGRAM SLOT. See ndm_slot.h.                                          **
**                                                                        **
** The numbers below are those of pico-sdk's boot/picobin.h.              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_slot.h"
#include "libxmsg/auth/auth_hash.h"

#define BLOCK_START        0xFFFFDED3u
#define ITEM_IMAGE_TYPE    0x42u        /* first item of an IMAGE_DEF; one word  */
#define TYPE_MASK          0x770Fu      /* chip, CPU, kind of image              */
#define TYPE_RP2350_ARM    0x1001u      /* RP2350, Arm, a program                */
#define TYPE_ON_TRIAL_HIGH 0x80u        /* in the upper byte of the flags        */

static uint32_t word_at(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

uint32_t ndm_slot_image_flags(const uint8_t *first)
{
    uint32_t i;

    for (i = 0u; i + 8u <= NDM_SLOT_SECTOR; i += 4u)
    {
        if (word_at(&first[i]) != BLOCK_START || first[i + 4u] != ITEM_IMAGE_TYPE || first[i + 5u] != 1u)
            continue;
        if (((first[i + 6u] | ((uint32_t)first[i + 7u] << 8)) & TYPE_MASK) == TYPE_RP2350_ARM)
            return i + 6u;
    }
    return 0u;
}

bool ndm_slot_holds_program(const uint8_t *first, bool *on_trial)
{
    uint32_t f = ndm_slot_image_flags(first);

    *on_trial = f != 0u && (first[f + 1u] & TYPE_ON_TRIAL_HIGH) != 0u;
    return f != 0u;
}

static bool put(const ndm_slot_ops *ops, void *ctx, uint32_t off, const uint8_t *buf)
{
    return ops->erase(ctx, off) && ops->write(ctx, off, buf)
           && memcmp(ops->at(ctx, off), buf, NDM_SLOT_SECTOR) == 0;
}

/* One sector of the file; behind its end the flash stays as erased. */
static bool take(const ndm_slot_ops *ops, void *ctx, uint32_t off, uint32_t size, uint8_t *buf,
                 AuthSha256 *sum)
{
    uint32_t n = size - off;

    if (n > NDM_SLOT_SECTOR)
        n = NDM_SLOT_SECTOR;
    memset(buf, 0xFF, NDM_SLOT_SECTOR);
    if (!ops->source(ctx, off, buf, n))
        return false;
    auth_sha256_update(sum, buf, n);
    return true;
}

ndm_slot_status ndm_slot_write(const ndm_slot_ops *ops, void *ctx, uint32_t slot_size, uint32_t size,
                               const uint8_t sha[32], uint8_t *first, uint8_t *buf)
{
    AuthSha256 sum;
    uint8_t    got[AUTH_SHA256_SIZE];
    uint32_t   off, flags;

    if (size > slot_size)
        return NDM_SLOT_TOO_BIG;
    if (size < NDM_SLOT_SECTOR)
        return NDM_SLOT_NOT_LOKI;
    auth_sha256_init(&sum);
    if (!take(ops, ctx, 0u, size, first, &sum))
        return NDM_SLOT_READ;
    flags = ndm_slot_image_flags(first);
    if (flags == 0u)
        return NDM_SLOT_NOT_LOKI;
    if (!ops->erase(ctx, 0u))
        return NDM_SLOT_FLASH;
    for (off = NDM_SLOT_SECTOR; off < size; off += NDM_SLOT_SECTOR)
    {
        if (!ops->progress(ctx, off, size))
            return NDM_SLOT_STOPPED;
        if (!take(ops, ctx, off, size, buf, &sum))
            return NDM_SLOT_READ;
        if (!put(ops, ctx, off, buf))
            return NDM_SLOT_FLASH;
    }
    auth_sha256_final(&sum, got);
    if (memcmp(got, sha, sizeof(got)) != 0)
        return NDM_SLOT_SUM;
    first[flags + 1u] |= TYPE_ON_TRIAL_HIGH;
    if (!put(ops, ctx, 0u, first))
        return NDM_SLOT_FLASH;
    (void)ops->progress(ctx, size, size);
    return NDM_SLOT_OK;
}
