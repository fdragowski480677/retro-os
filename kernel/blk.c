/* blk.c - the disk when there is none: every function says "no". ata.c
 * defines the real ones, which win over these (they are weak). */
#include "blk.h"

__attribute__((weak)) int blk_ready(void)
{
    return 0;
}

__attribute__((weak)) int blk_read(uint32_t lba, void *buf, unsigned sectors)
{
    (void)lba; (void)buf; (void)sectors;
    return 0;
}

__attribute__((weak)) int blk_write(uint32_t lba, const void *buf, unsigned sectors)
{
    (void)lba; (void)buf; (void)sectors;
    return 0;
}

__attribute__((weak)) void blk_allow(uint32_t first, uint32_t count)
{
    (void)first; (void)count;
}
