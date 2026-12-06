/* Shared between the boot sector and the kernel: where the boot sector
 * leaves information it got from the BIOS before leaving real mode. */
#ifndef BOOTINFO_H
#define BOOTINFO_H

#define BOOTINFO_ADDR 0x500   /* free low memory just above the BIOS data area */
#define VBEINFO_ADDR  0x600   /* 256-byte buffer for the VESA mode information */

/* The kernel's zero-initialised data starts at 16 MiB (kernel/linker.ld):
 * below this much RAM entry.S shows a message instead of crashing. */
#define MIN_RAM_MB    20

#ifndef __ASSEMBLER__
#include <stdint.h>
struct bootinfo {
    uint32_t ext_kb_1m_16m;   /* +0  KiB of RAM between 1 MiB and 16 MiB  */
    uint32_t ext_64k_16m;     /* +4  64 KiB blocks of RAM above 16 MiB   */
    uint32_t fb_addr;         /* +8  linear framebuffer, 0 = VGA mode 13h */
    uint16_t fb_pitch;        /* +12 bytes per scan line                 */
    uint16_t fb_width;        /* +14                                     */
    uint16_t fb_height;       /* +16                                     */
} __attribute__((packed));
#endif

#endif
