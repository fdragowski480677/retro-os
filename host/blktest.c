/* blktest.c - a kernel that only exercises ata.c, for tools/qemu_matrix.py.
 *
 * It is linked with the real ata.c, pci.c and blk.c and booted from a real
 * (QEMU) disk. Each check leaves its result in blktest_result[] - 1 passed,
 * 2 failed, 3 skipped - and blktest_done becomes 1 at the end; the test on
 * the host reads them out of memory. */
#include <stdint.h>
#include "bootinfo.h"
#include "blk.h"
#include "lib.h"

extern const struct bootinfo bootinfo;      /* linker.ld puts it at BOOTINFO_ADDR */

uint8_t blktest_result[16];
volatile uint32_t blktest_done;

static uint8_t a[512 * 200], b[512 * 200], c[512 * 200];

static void check(int n, int ok) { blktest_result[n] = ok ? 1 : 2; }

static void fill(uint8_t *p, unsigned n, unsigned salt)
{
    for (unsigned i = 0; i < n; i++)
        p[i] = (uint8_t)(i * 7 + (i >> 9) * 13 + salt);
}

void kmain(void)
{
    int ready = blk_ready();
    check(0, ready);                                        /* the boot disk was found */
    if (ready) {
        check(1, blk_read(0, a, 1) && a[510] == 0x55 && a[511] == 0xAA);
        check(2, blk_read(1 + STAGE2_SECTORS, a, 1) && !memcmp(a, (void *)0x10000, 512));    /* the kernel */

        blk_read(1000, a, 1);                               /* nothing may be written yet */
        fill(b, 512, 1);
        check(3, !blk_write(1000, b, 1));
        blk_read(1000, c, 1);
        check(4, !memcmp(a, c, 512));

        blk_allow(1024, 1000);
        fill(a, 512 * 64, 2);                               /* 64 sectors, one command */
        check(5, blk_write(1024, a, 64) && blk_read(1024, b, 64) && !memcmp(a, b, 512 * 64));
        fill(a, 512 * 200, 3);                              /* 200: more than one command */
        check(6, blk_write(1100, a, 200) && blk_read(1100, b, 200) && !memcmp(a, b, 512 * 200));

        blk_read(2024, a, 1);                               /* just outside: refused, unharmed */
        fill(b, 512 * 2, 4);
        int r = blk_write(2024, b, 1) | blk_write(1023, b, 1) | blk_write(2023, b, 2);
        blk_read(2024, c, 1);
        check(7, !r && !memcmp(a, c, 512));
        blk_read(1023, a, 1);
        check(8, !blk_write(1023, b, 1) && blk_read(1023, c, 1) && !memcmp(a, c, 512));

        check(9, blk_read(1, a, 200) && blk_read(1, b, 100) && blk_read(101, b + 512 * 100, 100) &&
                 !memcmp(a, b, 512 * 200));                 /* the same, in two parts */
        check(10, !blk_read(0xFFFFFFF0u, a, 1));            /* beyond the end of any disk */

        if (!blk_read(0x10000400u, a, 1)) {                 /* a disk of less than 128 GiB */
            blktest_result[11] = 3;
        } else {                                            /* LBA48 */
            blk_allow(0x10000400u, 16);
            fill(b, 512 * 4, 5);
            check(11, blk_write(0x10000400u, b, 4) && blk_read(0x10000400u, c, 4) &&
                      !memcmp(b, c, 512 * 4) && blk_read(0x10000000u, a, 1));
        }
    }
    /* where the boot loader says the disk pack starts: its header is there */
    check(12, blk_read(bootinfo.pack_lba, a, 1) && !memcmp(a, "RETROPAK", 8) && bootinfo.pack_sectors == 1);
    blktest_done = 1;
    for (;;)
        __asm__ volatile ("cli; hlt");
}
