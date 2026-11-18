/* Shared between the boot sector and the kernel: where the boot sector
 * leaves information it got from the BIOS before leaving real mode. */
#ifndef BOOTINFO_H
#define BOOTINFO_H

#define BOOTINFO_ADDR 0x500   /* free low memory just above the BIOS data area */

#ifndef __ASSEMBLER__
#include <stdint.h>
struct bootinfo {
    uint32_t ext_kb_1m_16m;   /* KiB of RAM between 1 MiB and 16 MiB  */
    uint32_t ext_64k_16m;     /* 64 KiB blocks of RAM above 16 MiB   */
};
#endif

#endif
