/* blk.h - the disk RETRO OS booted from, in 512-byte sectors.
 *
 * ata.c implements this on real (and QEMU's) IDE/ATA hardware; where there
 * is no such disk, or in the host simulator, the functions of blk.c answer
 * "no". The kernel only ever writes where blk_allow() has said it may: the
 * boot sector, the kernel and everything else on the disk are safe from
 * a bug here. All functions return 1 on success and 0 on failure. */
#ifndef BLK_H
#define BLK_H
#include <stdint.h>

int  blk_ready(void);                                   /* the boot disk was found */
int  blk_read(uint32_t lba, void *buf, unsigned sectors);
int  blk_write(uint32_t lba, const void *buf, unsigned sectors);
void blk_allow(uint32_t first, uint32_t count);         /* writes only in this range */

#endif
