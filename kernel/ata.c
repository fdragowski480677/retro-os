/* ata.c - the boot disk through ATA PIO (see blk.h).
 *
 * The four places an IDE disk can be (primary and secondary channel,
 * master and slave) are asked who they are with IDENTIFY. The boot disk is
 * the one whose first sector is the one the BIOS loaded to 0x7C00. Data
 * moves through the data port, a word at a time, with the disk's
 * interrupts switched off: slow, but it needs nothing else to work. Disks
 * behind an AHCI controller do not answer here, and then there is no disk
 * for us (blk_ready() says 0).
 *
 * Every wait has a limit, and the first call to any blk_ function looks for
 * the disk, so nothing happens at all unless something wants it. */
#include "blk.h"
#include "io.h"
#include "lib.h"
#include "pci.h"

#define R_DATA    0
#define R_COUNT   2
#define R_LBA0    3
#define R_LBA1    4
#define R_LBA2    5
#define R_DRIVE   6
#define R_STATUS  7             /* read; writing it sends a command */
#define ST_ERR    0x01
#define ST_DRQ    0x08
#define ST_DF     0x20
#define ST_BSY    0x80

#define TIMEOUT_US 5000000u     /* the longest wait: a disk that has to spin up */

struct drive {
    uint16_t base, ctl;
    uint8_t slave;
    int lba48;
    uint64_t sectors;
};

static struct drive drives[4];
static int ndrives, boot = -1, probed;
static uint32_t allow_first, allow_count;

extern const uint8_t boot_sector[] __asm__("bootsector_at_7c00");

/* The boot sector changes a few of its own variables while it runs (the
 * disk address packet, the drive number), about 20 bytes of the 510: a disk
 * whose first sector differs in more places than this is another disk. */
#define BOOT_SECTOR_WOBBLE 32

static int is_boot_sector(const uint8_t *sector)
{
    int different = 0;
    for (int i = 0; i < 510; i++)
        different += sector[i] != boot_sector[i];
    return different <= BOOT_SECTOR_WOBBLE && sector[510] == 0x55 && sector[511] == 0xAA;
}

/* ---- the controller ---------------------------------------------------------- */

static void delay400ns(const struct drive *d)
{
    for (int i = 0; i < 4; i++)
        inb(d->ctl);
}

/* wait until the busy bit is clear; the status then, or -1 */
static int wait_idle(const struct drive *d, uint32_t us)
{
    for (uint32_t i = 0; i < us; i++) {
        uint8_t s = inb(d->base + R_STATUS);
        if (!(s & ST_BSY))
            return s;
        io_wait();
    }
    return -1;
}

/* wait for the disk to want or have data: 1 yes, 0 error or timeout */
static int wait_data(const struct drive *d)
{
    for (uint32_t i = 0; i < TIMEOUT_US; i++) {
        uint8_t s = inb(d->base + R_STATUS);
        if (!(s & ST_BSY)) {
            if (s & (ST_ERR | ST_DF))
                return 0;
            if (s & ST_DRQ)
                return 1;
        }
        io_wait();
    }
    return 0;
}

static void select(const struct drive *d, uint8_t high)
{
    outb(d->base + R_DRIVE, (uint8_t)(high | d->slave << 4));
    delay400ns(d);
}

/* ---- finding the disks --------------------------------------------------------- */

static void identify(uint16_t base, uint16_t ctl, int slave)
{
    struct drive d = { base, ctl, (uint8_t)slave, 0, 0 };
    if (ndrives >= 4 || inb(base + R_STATUS) == 0xFF)       /* nothing on this channel */
        return;
    outb(ctl, 2);                                           /* no interrupts, please */
    select(&d, 0xA0);
    outb(base + R_COUNT, 0);
    outb(base + R_LBA0, 0);
    outb(base + R_LBA1, 0);
    outb(base + R_LBA2, 0);
    outb(base + R_STATUS, 0xEC);                            /* IDENTIFY */
    delay400ns(&d);
    uint8_t s = inb(base + R_STATUS);
    if (s == 0 || s == 0xFF)                                /* no such drive */
        return;
    if (wait_idle(&d, 1000000) < 0)
        return;
    if (inb(base + R_LBA1) || inb(base + R_LBA2))           /* ATAPI or SATA: not a disk we can use */
        return;
    if (!wait_data(&d))
        return;
    uint16_t id[256];
    insw(base + R_DATA, id, 256);
    d.lba48 = (id[83] >> 10) & 1;
    d.sectors = d.lba48 ? (uint64_t)id[100] | (uint64_t)id[101] << 16 |
                          (uint64_t)id[102] << 32 | (uint64_t)id[103] << 48
                        : (uint64_t)id[60] | (uint64_t)id[61] << 16;
    if (d.sectors)
        drives[ndrives++] = d;
}

static void find_boot_disk(void)
{
    uint16_t pri = 0x1F0, pri_ctl = 0x3F6, sec = 0x170, sec_ctl = 0x376;
    struct pci_dev p;
    if (pci_find(0x01, 0x01, 0, &p)) {                      /* an IDE controller that is not in
                                                               legacy mode has its own ports */
        int io;
        if (p.progif & 1) {
            uint32_t a = pci_bar(&p, 0, &io), c = pci_bar(&p, 1, &io);
            if (io && a && c) {
                pri = (uint16_t)a;
                pri_ctl = (uint16_t)(c + 2);
            }
        }
        if (p.progif & 4) {
            uint32_t a = pci_bar(&p, 2, &io), c = pci_bar(&p, 3, &io);
            if (io && a && c) {
                sec = (uint16_t)a;
                sec_ctl = (uint16_t)(c + 2);
            }
        }
        pci_enable(&p);
    }
    for (int slave = 0; slave < 2; slave++) {
        identify(pri, pri_ctl, slave);
        identify(sec, sec_ctl, slave);
    }
}

/* ---- sectors -------------------------------------------------------------------- */

/* up to 128 sectors; 1 if the disk took the command */
static int command(const struct drive *d, uint32_t lba, unsigned n, int write)
{
    int use48 = lba + n > 0x0FFFFFFFu;
    if (use48 && !d->lba48)
        return 0;
    select(d, use48 ? 0x40 : (uint8_t)(0xE0 | (lba >> 24 & 0x0F)));
    if (wait_idle(d, TIMEOUT_US) < 0)
        return 0;
    if (use48) {
        outb(d->base + R_COUNT, 0);                         /* the high bytes first */
        outb(d->base + R_LBA0, (uint8_t)(lba >> 24));
        outb(d->base + R_LBA1, 0);
        outb(d->base + R_LBA2, 0);
    }
    outb(d->base + R_COUNT, (uint8_t)n);
    outb(d->base + R_LBA0, (uint8_t)lba);
    outb(d->base + R_LBA1, (uint8_t)(lba >> 8));
    outb(d->base + R_LBA2, (uint8_t)(lba >> 16));
    outb(d->base + R_STATUS, write ? (use48 ? 0x34 : 0x30) : (use48 ? 0x24 : 0x20));
    return 1;
}

static int transfer(const struct drive *d, uint32_t lba, void *buf, unsigned count, int write)
{
    uint16_t *w = buf;
    if (d->sectors <= lba || d->sectors - lba < count)
        return 0;
    while (count) {
        unsigned n = count < 128 ? count : 128;
        if (!command(d, lba, n, write))
            return 0;
        for (unsigned i = 0; i < n; i++) {
            if (!wait_data(d))
                return 0;
            if (write)
                outsw(d->base + R_DATA, w, 256);
            else
                insw(d->base + R_DATA, w, 256);
            w += 256;
        }
        if (write) {                                        /* it is on the disk when this is over */
            outb(d->base + R_STATUS, d->lba48 ? 0xEA : 0xE7);
            int s = wait_idle(d, TIMEOUT_US);
            if (s < 0 || (s & (ST_ERR | ST_DF)))
                return 0;
        }
        lba += n;
        count -= n;
    }
    return 1;
}

/* ---- blk.h --------------------------------------------------------------------- */

int blk_ready(void)
{
    if (!probed) {
        probed = 1;
        find_boot_disk();
        uint8_t first[512];
        for (int i = 0; i < ndrives && boot < 0; i++)
            if (transfer(&drives[i], 0, first, 1, 0) && is_boot_sector(first))
                boot = i;
    }
    return boot >= 0;
}

int blk_read(uint32_t lba, void *buf, unsigned sectors)
{
    return blk_ready() && sectors && transfer(&drives[boot], lba, buf, sectors, 0);
}

int blk_write(uint32_t lba, const void *buf, unsigned sectors)
{
    if (!blk_ready() || !sectors || lba < allow_first || lba - allow_first >= allow_count ||
        sectors > allow_count - (lba - allow_first))
        return 0;
    return transfer(&drives[boot], lba, (void *)buf, sectors, 1);
}

void blk_allow(uint32_t first, uint32_t count)
{
    allow_first = first;
    allow_count = count;
}
