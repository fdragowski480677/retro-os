/* siotest.c - the SIO bus: disk images, the drive commands and the wire
 * protocol, as a program that talks to POKEY itself sees them.
 *
 * The test plays the computer: it asserts the command line, sends command
 * frames through sio_byte_out(), lets machine time pass and collects what
 * the drive sends through pokey_serial_in(), with the cycle of each byte. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "machine.h"
#include "pokey.h"
#include "sio.h"
#include "pack.h"
#include "../kernel/sio.c"

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the machine around the drives ------------------------------------------ */

uint32_t mach_clock;
static struct { uint32_t when; void (*fn)(void); } event[EV_COUNT];

void mach_schedule(int ev, uint32_t when, void (*fn)(void))
{
    event[ev].when = when;
    event[ev].fn = fn;
}

void mach_cancel(int ev) { event[ev].fn = 0; }

void tape_motor(int on) { (void)on; }
void pack_touch(const void *p, uint32_t len) { (void)p; (void)len; }
int pack_present(void) { return 1; }    /* there is a pack: D1: always answers */

static uint8_t got[2000];
static uint32_t got_at[2000];
static unsigned got_bit[2000];
static int ngot;

void pokey_serial_in(uint8_t byte, unsigned cycles_per_bit)
{
    got[ngot] = byte;
    got_at[ngot] = mach_clock;
    got_bit[ngot++] = cycles_per_bit;
}

/* let time pass until `cycles` after now, running the events on the way */
static void wait(uint32_t cycles)
{
    uint32_t end = mach_clock + cycles;
    for (;;) {
        int best = -1;
        for (int i = 0; i < EV_COUNT; i++)
            if (event[i].fn && (int32_t)(event[i].when - end) <= 0 &&
                (best < 0 || (int32_t)(event[i].when - event[best].when) < 0))
                best = i;
        if (best < 0)
            break;
        mach_clock = event[best].when;
        void (*fn)(void) = event[best].fn;
        event[best].fn = 0;
        fn();
    }
    mach_clock = end;
}

/* a byte leaves POKEY: it takes 10 bit times */
static void send(uint8_t b, unsigned bit)
{
    wait(10 * bit);
    sio_byte_out(b, bit);
}

/* the whole command frame, as the OS sends it; the line goes up afterwards */
static void command(uint8_t dev, uint8_t cmd, unsigned aux, unsigned bit, int checksum_error)
{
    uint8_t f[5] = { dev, cmd, (uint8_t)aux, (uint8_t)(aux >> 8) };
    f[4] = (uint8_t)(checksum(f, 4) + checksum_error);
    ngot = 0;
    sio_line_command(1);
    wait(2000);
    for (int i = 0; i < 5; i++)
        send(f[i], bit);
    wait(1500);
    sio_line_command(0);
}

static void frame_from_computer(const uint8_t *p, int n, int checksum_error, unsigned bit)
{
    wait(20000);
    for (int i = 0; i < n; i++)
        send(p[i], bit);
    send((uint8_t)(checksum(p, n) + checksum_error), bit);
}

/* ---- images -------------------------------------------------------------------- */

static uint8_t img[16 + 184320 + 4096];

static uint32_t make_atr(int secsize, int sectors, int padded)
{
    uint32_t bytes = secsize == 128 ? (uint32_t)sectors * 128
                   : padded ? (uint32_t)sectors * (uint32_t)secsize
                            : 384 + (uint32_t)(sectors - 3) * (uint32_t)secsize;
    memset(img, 0, sizeof img);
    img[0] = 0x96; img[1] = 0x02;
    img[2] = (uint8_t)(bytes / 16); img[3] = (uint8_t)(bytes / 16 >> 8); img[6] = (uint8_t)(bytes / 16 >> 16);
    img[4] = (uint8_t)secsize; img[5] = (uint8_t)(secsize >> 8);
    for (uint32_t i = 0; i < bytes; i++)
        img[16 + i] = (uint8_t)(i * 7 + i / 128);
    return 16 + bytes;
}

static void expect_frame(int at, int n, const uint8_t *p, const char *what)
{
    expect(ngot >= at + n + 1, "%s: only %d bytes came", what, ngot);
    if (ngot < at + n + 1)
        return;
    expect(!memcmp(got + at, p, (size_t)n), "%s: the data is wrong", what);
    expect(got[at + n] == checksum(p, n), "%s: checksum %02X", what, got[at + n]);
}

int main(void)
{
    uint8_t sec[512], want[512];

    /* a single-density disk in D1: */
    uint32_t len = make_atr(128, 720, 0);
    expect(disk_mount(1, img, len), "SD ATR mounts");
    expect(disk_sectors(1) == 720 && disk_sector_size(1) == 128, "SD geometry");

    /* ---- status, the way acid800 asks ---- */
    command(0x31, 0x53, 0, 94, 0);
    wait(200000);
    expect(ngot == 7, "status: %d bytes came", ngot);
    expect(got[0] == 'A' && got[1] == 'C', "status: ACK and complete, got %02X %02X", got[0], got[1]);
    expect(got[2] & 0x10, "status: motor on");
    expect(!(got[2] & 0x20) && !(got[2] & 0x08), "status: single density, not protected");
    expect(got[6] == checksum(got + 2, 4), "status: checksum");
    expect(got_at[0] > 400 + 0 && got_at[0] < 16 * 1773, "ACK comes after the command line goes up");
    expect(got_at[1] - got_at[0] >= 444 + 250 * 2, "complete at least 0.25 ms after the ACK");
    expect(got_at[3] - got_at[2] == 924 && got_at[6] - got_at[5] == 924, "status bytes back to back at 19200 baud: %u",
           got_at[3] - got_at[2]);
    expect(got_bit[2] == 92, "bit time of the answer: %u", got_bit[2]);

    /* ---- read a sector ---- */
    disk_read(1, 77, want);
    command(0x31, 0x52, 77, 94, 0);
    wait(400000);
    expect(ngot == 2 + 129 && got[0] == 'A' && got[1] == 'C', "read: %d bytes", ngot);
    expect_frame(2, 128, want, "read sector 77");

    /* sector 0 and beyond the end: NAK, nothing else */
    command(0x31, 0x52, 0, 94, 0);
    wait(100000);
    expect(ngot == 1 && got[0] == 'N', "sector 0 is NAKed (%d bytes, %02X)", ngot, got[0]);
    command(0x31, 0x52, 721, 94, 0);
    wait(100000);
    expect(ngot == 1 && got[0] == 'N', "sector 721 is NAKed");
    command(0x31, 0x00, 0, 94, 0);
    wait(100000);
    expect(ngot == 1 && got[0] == 'N', "command 0 is NAKed");

    /* frames that are not for a drive, or are broken, get no answer at all */
    command(0x32, 0x53, 0, 94, 0);
    wait(100000);
    expect(ngot == 0, "D2: is empty and silent");
    command(0x31, 0x53, 0, 94, 1);
    wait(100000);
    expect(ngot == 0, "a command frame with a bad checksum is ignored");
    command(0x40, 0x53, 0, 94, 0);
    wait(100000);
    expect(ngot == 0, "nobody is device $40");

    /* ---- write a sector ---- */
    memset(sec, 0xA5, 128);
    command(0x31, 0x57, 5, 94, 0);
    wait(30000);
    expect(ngot == 1 && got[0] == 'A', "write: command ACK");
    frame_from_computer(sec, 128, 0, 94);
    wait(100000);
    expect(ngot == 3 && got[1] == 'A' && got[2] == 'C', "write: data ACK and complete (%d bytes)", ngot);
    disk_read(1, 5, want);
    expect(!memcmp(want, sec, 128), "the sector was written");

    /* a damaged data frame is NAKed and nothing is written */
    memset(sec, 0x11, 128);
    command(0x31, 0x50, 6, 94, 0);
    wait(30000);
    frame_from_computer(sec, 128, 1, 94);
    wait(100000);
    expect(ngot == 2 && got[1] == 'N', "bad data checksum is NAKed (%d bytes)", ngot);
    disk_read(1, 6, want);
    expect(memcmp(want, sec, 128) != 0, "a damaged frame does not reach the disk");
    command(0x31, 0x53, 0, 94, 0);
    wait(200000);
    expect(got[2] & 2, "the status shows the data frame error");

    /* ---- write protect ---- */
    disk_protect(1, 1);
    memset(sec, 0x22, 128);
    command(0x31, 0x57, 7, 94, 0);
    wait(30000);
    frame_from_computer(sec, 128, 0, 94);
    wait(100000);
    expect(ngot == 3 && got[2] == 'E', "protected: ACK, ACK, then an error byte (%d bytes, %02X)", ngot, got[2]);
    disk_read(1, 7, want);
    expect(memcmp(want, sec, 128) != 0, "protected disk is not written");
    command(0x31, 0x53, 0, 94, 0);
    wait(200000);
    expect(got[2] & 8, "status shows write protect");
    disk_protect(1, 0);

    /* ---- high speed: the answer follows the speed of the command ---- */
    command(0x31, 0x3F, 0, 34, 0);
    wait(100000);
    expect(ngot == 4 && got[0] == 'A' && got[1] == 'C' && got[2] == 0x0A, "high speed index: %d bytes", ngot);
    expect(got_bit[0] == 34 && got_bit[2] == 34, "answered at command speed: %u", got_bit[2]);
    expect(got_at[3] - got_at[2] == 340, "high speed bytes: %u cycles apart", got_at[3] - got_at[2]);

    /* ---- format ---- */
    command(0x31, 0x21, 0, 94, 0);
    wait(800000);
    expect(ngot == 2 + 129 && got[1] == 'C', "format: %d bytes", ngot);
    disk_read(1, 100, want);
    expect(!memcmp(want, (uint8_t[128]){0}, 128), "format clears the disk");
    command(0x31, 0x22, 0, 94, 0);
    wait(1000);
    expect(ngot == 1 && got[0] == 'N', "an SD disk is not formatted in enhanced density");

    /* ---- the same through SIOV ---- */
    uint8_t buf[512];
    struct sio_req r = { .dev = 0x31, .cmd = 0x52, .aux1 = 9, .aux2 = 0, .dir = 0x40, .len = 128, .data = buf };
    memset(buf, 0x77, sizeof buf);
    expect(sio_command_frame(&r) == 1 && r.got == 128, "SIOV read");
    memset(buf, 0x33, 128);
    r.cmd = 0x57;
    expect(sio_command_frame(&r) == 1, "SIOV write");
    disk_read(1, 9, want);
    expect(!memcmp(want, buf, 128), "SIOV wrote the sector");
    r.cmd = 0x52; r.aux1 = 0;
    expect(sio_command_frame(&r) == 139, "SIOV: sector 0 is a NAK");
    r.dev = 0x32;
    expect(sio_command_frame(&r) == 138, "SIOV: no drive 2 is a timeout");
    r.dev = 0x31; r.cmd = 0x57; r.aux1 = 9;
    disk_protect(1, 1);
    expect(sio_command_frame(&r) == 144, "SIOV: write protected is a device error");
    disk_protect(1, 0);
    r.cmd = 0x53; r.len = 4; r.dir = 0x40;
    expect(sio_command_frame(&r) == 1 && r.got == 4 && (buf[0] & 0x10), "SIOV status");

    /* ---- the other image formats ---- */
    len = make_atr(256, 720, 0);
    expect(disk_mount(2, img, len), "DD ATR mounts");
    expect(disk_sectors(2) == 720 && disk_sector_size(2) == 256, "DD geometry %d x %d", disk_sectors(2), disk_sector_size(2));
    expect(disk_read(2, 3, want) == 128 && !memcmp(want, img + 16 + 256, 128), "DD: sector 3 has 128 bytes");
    expect(disk_read(2, 4, want) == 256 && !memcmp(want, img + 16 + 384, 256), "DD: sector 4 starts after 384 bytes");
    expect(disk_read(2, 720, want) == 256 && !memcmp(want, img + 16 + 384 + 716 * 256, 256), "DD: last sector");
    expect(disk_read(2, 721, want) == 0, "DD: no sector 721");
    command(0x32, 0x52, 4, 94, 0);
    wait(400000);
    expect(ngot == 2 + 257 && got[0] == 'A', "DD read over the wire: %d bytes", ngot);
    command(0x32, 0x53, 0, 94, 0);
    wait(200000);
    expect(got[2] & 0x20, "status shows double density");
    command(0x32, 0x4E, 0, 94, 0);
    wait(200000);
    expect(ngot == 2 + 13 && got[2] == 40 && got[5] == 18 && got[7] == 4 && got[8] == 1, "PERCOM block of a DD disk");

    len = make_atr(256, 720, 1);        /* the boot sectors are 256 bytes long in the file */
    expect(disk_mount(3, img, len) && disk_sectors(3) == 720, "padded DD ATR mounts");
    expect(disk_read(3, 2, want) == 128 && !memcmp(want, img + 16 + 256, 128), "padded DD: sector 2");
    expect(disk_read(3, 4, want) == 256 && !memcmp(want, img + 16 + 3 * 256, 256), "padded DD: sector 4");

    len = make_atr(512, 300, 0);
    expect(disk_mount(4, img, len) && disk_sector_size(4) == 512 && disk_sectors(4) == 300, "512-byte ATR");
    expect(disk_read(4, 5, want) == 512 && !memcmp(want, img + 16 + 384 + 512, 512), "512: sector 5");
    command(0x34, 0x52, 5, 94, 0);
    wait(500000);
    expect(ngot == 2 + 513, "512-byte read over the wire: %d bytes", ngot);

    len = make_atr(128, 1040, 0);
    expect(disk_mount(1, img, len) && disk_sectors(1) == 1040, "enhanced density ATR");
    command(0x31, 0x53, 0, 94, 0);
    wait(200000);
    expect(got[2] & 0x80, "status shows enhanced density");
    command(0x31, 0x4E, 0, 94, 0);
    wait(200000);
    expect(got[2] == 40 && got[5] == 26, "PERCOM block of an ED disk");
    command(0x31, 0x22, 0, 94, 0);
    wait(800000);
    expect(ngot == 2 + 129 && got[1] == 'C', "ED disks format with $22");

    /* XFD: nothing but sectors */
    uint8_t *xfd = img + 16;
    img[0] = img[1] = 0;                /* no ATR header any more */
    expect(disk_mount(2, xfd, 92160) && disk_sectors(2) == 720 && disk_sector_size(2) == 128, "90K XFD");
    expect(disk_read(2, 1, want) == 128 && !memcmp(want, xfd, 128), "XFD: sector 1");
    expect(disk_mount(2, img, 133120) && disk_sectors(2) == 1040, "130K XFD");
    expect(disk_mount(2, img, 184320) && disk_sectors(2) == 720 && disk_sector_size(2) == 256, "180K XFD");
    expect(disk_read(2, 3, want) == 128 && !memcmp(want, img + 512, 128), "XFD DD: boot sectors keep 256-byte slots");
    expect(disk_read(2, 4, want) == 256 && !memcmp(want, img + 768, 256), "XFD DD: sector 4");
    expect(!disk_mount(2, img, 1000), "a file of no known size is no disk");

    /* an image with the write protect flag */
    len = make_atr(128, 720, 0);
    img[15] = 0x10;
    expect(disk_mount(2, img, len) && disk_protected(2), "the ATR header can write protect");
    memset(sec, 1, 128);
    expect(disk_write(2, 3, sec) == 0, "no writes to a protected image");

    /* blank disks */
    expect(disk_mount_blank(3, 128, 720) && disk_sectors(3) == 720, "blank SD");
    expect(disk_mount_blank(3, 256, 720) && disk_sector_size(3) == 256, "blank DD");
    expect(disk_mount_blank(3, 128, 1040) && disk_sectors(3) == 1040, "blank ED");
    uint32_t flen;
    const uint8_t *f = disk_file(3, &flen);
    expect(f && flen == 16 + 133120 && f[0] == 0x96, "a blank disk saves as an ATR (%u bytes)", flen);
    disk_eject(3);
    expect(!disk_present(3), "ejected");

    /* a boot disk takes D1: and gives it back */
    len = make_atr(128, 720, 0);
    expect(disk_mount_boot(img, len) && disk_sectors(1) == 720, "boot disk in D1:");
    disk_eject_boot();
    expect(disk_sectors(1) == 1040, "D1: has its own disk again");

    /* no disk in D1: the pack answers a status command and nothing else */
    disk_eject(1);
    command(0x31, 0x53, 0, 94, 0);
    wait(200000);
    expect(ngot == 7 && got[1] == 'C', "the pack drive answers status");
    command(0x31, 0x52, 1, 94, 0);
    wait(200000);
    expect(ngot == 1 && got[0] == 'N', "the pack has no sectors");

    /* a new command line cuts the old answer short */
    disk_mount(1, img, make_atr(128, 720, 0));
    command(0x31, 0x52, 1, 94, 0);
    wait(10000);
    sio_line_command(1);
    int n = ngot;
    wait(400000);
    expect(ngot == n, "asserting the command line stops a running answer");
    sio_line_command(0);
    sio_reset();

    printf("sio: %d passed, %d failed\n", checks - failed, failed);
    return failed != 0;
}
