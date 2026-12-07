/* Shared between the boot loader and the kernel: where the loader leaves
 * what it found out from the BIOS before it left real mode. */
#ifndef BOOTINFO_H
#define BOOTINFO_H

#define BOOTINFO_ADDR 0x500   /* free low memory just above the BIOS data area */
#define VBEINFO_ADDR  0x600   /* 256-byte buffer for the VESA mode information */

/* The kernel's zero-initialised data starts at 16 MiB (kernel/linker.ld):
 * below this much RAM entry.S shows a message instead of crashing. */
#define MIN_RAM_MB    20

/* The disk: LBA 0 is the boot sector, then stage 2 (the rest of the boot
 * loader), then the kernel, then the disk pack. */
#define STAGE2_SECTORS 4

/* offsets in struct bootinfo, for the assembly code */
#define BI_EXT_KB     0
#define BI_EXT_64K    4
#define BI_FB_ADDR    8
#define BI_FB_PITCH   12
#define BI_FB_WIDTH   14
#define BI_FB_HEIGHT  16
#define BI_FB_BPP     18
#define BI_RED        19      /* size, position of the red bits; then green, blue */
#define BI_GREEN      21
#define BI_BLUE       23
#define BI_PACK_LBA   28
#define BI_PACK_SECTORS 32

#ifndef __ASSEMBLER__
#include <stdint.h>
struct bootinfo {
    uint32_t ext_kb_1m_16m;   /* +0  KiB of RAM between 1 MiB and 16 MiB  */
    uint32_t ext_64k_16m;     /* +4  64 KiB blocks of RAM above 16 MiB   */
    uint32_t fb_addr;         /* +8  linear framebuffer, 0 = VGA mode 13h */
    uint16_t fb_pitch;        /* +12 bytes per scan line                 */
    uint16_t fb_width;        /* +14                                     */
    uint16_t fb_height;       /* +16                                     */
    uint8_t  fb_bpp;          /* +18 bits per pixel: 8 = palette, else direct colour */
    uint8_t  red_size, red_pos, green_size, green_pos, blue_size, blue_pos;   /* +19 */
    uint8_t  pad[3];
    uint32_t pack_lba;        /* +28 where the disk pack starts on the disk, in sectors */
    uint32_t pack_sectors;    /* +32 and how long it is */
} __attribute__((packed));
#endif

#endif
