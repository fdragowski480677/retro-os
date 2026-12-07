/* sio.c - the SIO bus: the disk drives and their conversation with POKEY
 * (see sio.h).
 *
 * The drive commands live here once. The OS's SIOV runs them in one go
 * (sio_command_frame); a program that talks to POKEY itself gets the real
 * protocol (manual chapter 9): a 5-byte command frame while the command
 * line is low, then ACK or NAK, an optional data frame each way, a
 * "complete" or "error" byte, all at 19200 baud (or as fast as the command
 * frame was sent, like a drive with a high speed mode) with the pauses of a
 * real drive. */
#include "sio.h"
#include "lib.h"
#include "machine.h"
#include "pack.h"
#include "pokey.h"
#include "tape.h"

#define UNITS 4

/* ---- disk images ---------------------------------------------------------- */

static struct drive {
    uint8_t *raw, *img;                 /* the file; the first sector in it */
    uint32_t rawlen, bytes;             /* its length; bytes of sectors */
    uint16_t secsize;                   /* of sectors 4 and up */
    int sectors;
    uint8_t padded;                     /* sectors 1-3 are secsize long in the file */
    uint8_t protect;
    uint8_t err;                        /* status bits left by the last command */
} drive[UNITS + 1];                     /* the last one: a boot disk in D1: */

static uint8_t blank_image[UNITS][16 + 184320];

static struct drive *slot(int unit)
{
    if (unit < 1 || unit > UNITS)
        return 0;
    if (unit == 1 && drive[UNITS].img)
        return &drive[UNITS];
    return drive[unit - 1].img ? &drive[unit - 1] : 0;
}

static void set_geometry(struct drive *d, uint32_t bytes, int secsize, int xfd)
{
    d->bytes = bytes;
    d->secsize = (uint16_t)secsize;
    d->padded = 0;
    if (secsize == 128) {
        d->sectors = (int)(bytes / 128);
        return;
    }
    if (xfd || (bytes - 384) % (uint32_t)secsize != 0) {
        /* the three boot sectors are as long as the others (XFD, and the
         * ATRs of some programs): they still carry only 128 bytes of data */
        d->padded = 1;
        d->sectors = (int)(bytes / (uint32_t)secsize);
    } else {
        d->sectors = bytes < 384 ? (int)(bytes / 128) : 3 + (int)((bytes - 384) / (uint32_t)secsize);
    }
}

/* Fill in a drive from a file. Returns 1 if it is an image. */
static int mount_in(struct drive *d, uint8_t *data, uint32_t len)
{
    memset(d, 0, sizeof *d);
    if (len >= 16 && data[0] == 0x96 && data[1] == 0x02) {
        uint32_t bytes = ((uint32_t)data[2] | (uint32_t)data[3] << 8 | (uint32_t)data[6] << 16) * 16;
        int secsize = data[4] | data[5] << 8;
        if (secsize != 128 && secsize != 256 && secsize != 512)
            secsize = 128;
        if (bytes > len - 16)
            bytes = len - 16;
        d->img = data + 16;
        d->protect = (uint8_t)((data[15] & 0x10) != 0 || data[15] == 1);
        set_geometry(d, bytes, secsize, 0);
    } else if (len == 92160 || len == 133120 || len == 184320) {
        d->img = data;
        set_geometry(d, len, len == 184320 ? 256 : 128, 1);
    } else {
        return 0;
    }
    d->raw = data;
    d->rawlen = len;
    return 1;
}

int disk_mount(int unit, uint8_t *data, uint32_t len)
{
    if (unit < 1 || unit > UNITS)
        return 0;
    return mount_in(&drive[unit - 1], data, len);
}

int disk_mount_blank(int unit, int secsize, int sectors)
{
    if (unit < 1 || unit > UNITS || (secsize != 128 && secsize != 256 && secsize != 512))
        return 0;
    uint32_t bytes = secsize == 128 ? (uint32_t)sectors * 128 : 384 + (uint32_t)(sectors - 3) * (uint32_t)secsize;
    if (sectors < 4 || bytes > sizeof blank_image[0] - 16)
        return 0;
    uint8_t *h = blank_image[unit - 1];
    memset(h, 0, 16 + bytes);
    h[0] = 0x96;
    h[1] = 0x02;
    h[2] = (uint8_t)(bytes / 16);
    h[3] = (uint8_t)(bytes / 16 >> 8);
    h[4] = (uint8_t)secsize;
    h[5] = (uint8_t)(secsize >> 8);
    h[6] = (uint8_t)(bytes / 16 >> 16);
    return disk_mount(unit, h, 16 + bytes);
}

void disk_eject(int unit)
{
    if (unit >= 1 && unit <= UNITS)
        drive[unit - 1].img = 0;
}

int disk_mount_boot(uint8_t *data, uint32_t len)
{
    return mount_in(&drive[UNITS], data, len);
}

void disk_eject_boot(void)
{
    drive[UNITS].img = 0;
}

int disk_present(int unit)     { return slot(unit) != 0; }
int disk_sector_size(int unit) { struct drive *d = slot(unit); return d ? d->secsize : 128; }
int disk_sectors(int unit)     { struct drive *d = slot(unit); return d ? d->sectors : 0; }
int disk_protected(int unit)   { struct drive *d = slot(unit); return d && d->protect; }

void disk_protect(int unit, int on)
{
    struct drive *d = slot(unit);
    if (d)
        d->protect = (uint8_t)(on != 0);
}

const uint8_t *disk_file(int unit, uint32_t *len)
{
    struct drive *d = slot(unit);
    if (!d)
        return 0;
    *len = d->rawlen;
    return d->raw;
}

/* where sector s starts, and how many bytes it carries; -1 if there is none */
static long locate(struct drive *d, int s, int *size)
{
    long off;
    if (s < 1 || s > d->sectors)
        return -1;
    if (s <= 3 && d->secsize != 128) {
        *size = 128;
        off = (long)(s - 1) * (d->padded ? d->secsize : 128);
    } else if (d->secsize == 128) {
        *size = 128;
        off = (long)(s - 1) * 128;
    } else {
        *size = d->secsize;
        off = d->padded ? (long)(s - 1) * d->secsize : 384 + (long)(s - 4) * d->secsize;
    }
    return off + *size > (long)d->bytes ? -1 : off;
}

int disk_read(int unit, int s, uint8_t *buf)
{
    struct drive *d = slot(unit);
    int size;
    long off = d ? locate(d, s, &size) : -1;
    if (off < 0)
        return 0;
    memcpy(buf, d->img + off, (size_t)size);
    return size;
}

int disk_write(int unit, int s, const uint8_t *buf)
{
    struct drive *d = slot(unit);
    int size;
    long off = d ? locate(d, s, &size) : -1;
    if (off < 0 || d->protect)
        return 0;
    memcpy(d->img + off, buf, (size_t)size);
    pack_touch(d->img + off, (uint32_t)size);      /* an image in the pack is saved with it */
    return size;
}

/* ---- the drive's commands -------------------------------------------------- */

enum { DIR_NONE, DIR_IN, DIR_OUT };     /* data frame: to the computer, from it */
enum { ST_CMD = 1, ST_DATA = 2, ST_WRITE = 4 };     /* error bits of the status byte */

#define HIGH_SPEED_DIVISOR 0x0A         /* the answer to $3F */

/* The disk of unit 1 with no image in it is the pack of program files: the
 * drive is there and says so, but has no sectors to read. */
static int drive_here(int unit)
{
    return slot(unit) || (unit == 1 && pack_present());
}

/* Is the command one this drive knows? If so, which way does data go, and
 * how long is the data frame? */
static int command_ok(int unit, uint8_t cmd, int sector, int *dir, int *len)
{
    struct drive *d = slot(unit);
    int size;
    if (cmd == 0x53) {
        *dir = DIR_IN;
        *len = 4;
        return 1;
    }
    if (!d)
        return 0;
    switch (cmd) {
    case 0x52:
        *dir = DIR_IN;
        break;
    case 0x50: case 0x57:
        *dir = DIR_OUT;
        break;
    case 0x21:                          /* format: a list of bad sectors comes back */
        *dir = DIR_IN;
        *len = d->secsize;
        return 1;
    case 0x22:                          /* format with enhanced density */
        *dir = DIR_IN;
        *len = 128;
        return d->sectors == 1040;
    case 0x4E: *dir = DIR_IN;  *len = 12; return 1;     /* read / write the PERCOM block */
    case 0x4F: *dir = DIR_OUT; *len = 12; return 1;
    case 0x3F: *dir = DIR_IN;  *len = 1;  return 1;     /* the high speed divisor */
    default:
        return 0;
    }
    if (locate(d, sector, &size) < 0)
        return 0;
    *len = size;
    return 1;
}

static void percom_block(struct drive *d, uint8_t *b)
{
    int spt = d->sectors == 1040 ? 26 : 18, tracks = d->sectors / spt, sides = 0;
    if (tracks > 45) {
        tracks /= 2;
        sides = 1;
    }
    b[0] = (uint8_t)(tracks ? tracks : 1);
    b[1] = 1;
    b[2] = (uint8_t)(spt >> 8);
    b[3] = (uint8_t)spt;
    b[4] = (uint8_t)sides;
    b[5] = d->secsize == 128 && d->sectors != 1040 ? 0 : 4;     /* FM or MFM */
    b[6] = (uint8_t)(d->secsize >> 8);
    b[7] = (uint8_t)d->secsize;
    b[8] = 0xFF;                        /* the drive is on line */
    b[9] = b[10] = b[11] = 0;
}

/* Run a command; buf holds the data frame from the computer and takes the
 * one for it. Returns 1 (complete) or 144 (error). */
static uint8_t execute(int unit, uint8_t cmd, int sector, uint8_t *buf, int len)
{
    struct drive *d = slot(unit);
    switch (cmd) {
    case 0x52:
        disk_read(unit, sector, buf);
        d->err = 0;
        return 1;
    case 0x50: case 0x57:
        if (d->protect) {
            d->err = ST_WRITE;
            return 144;
        }
        disk_write(unit, sector, buf);
        d->err = 0;
        return 1;
    case 0x53: {
        /* the pack: a drive that holds nothing a program could read */
        uint8_t st = 0x18;
        if (d)
            st = (uint8_t)(0x10 | (d->secsize != 128 ? 0x20 : 0) | (d->sectors == 1040 ? 0x80 : 0) |
                           (d->protect ? 0x08 : 0) | d->err);
        buf[0] = st;
        buf[1] = 0xFF;                  /* the disk controller's status, inverted */
        buf[2] = 0xE0;                  /* time to wait for a format */
        buf[3] = 0;
        return 1;
    }
    case 0x21: case 0x22:
        if (d->protect) {
            d->err = ST_WRITE;
            memset(buf, 0xFF, (size_t)len);
            return 144;
        }
        memset(d->img, 0, d->bytes);
        pack_touch(d->img, d->bytes);
        memset(buf, 0xFF, (size_t)len);  /* no bad sectors */
        d->err = 0;
        return 1;
    case 0x4E:
        percom_block(d, buf);
        return 1;
    case 0x4F:
        return 1;                       /* the image keeps its shape */
    case 0x3F:
        buf[0] = HIGH_SPEED_DIVISOR;
        return 1;
    }
    return 144;
}

uint8_t sio_command_frame(struct sio_req *r)
{
    int unit = r->dev - 0x30, dir, len, sector = r->aux1 | r->aux2 << 8;
    uint8_t buf[520];
    if (unit < 1 || unit > UNITS || !drive_here(unit))
        return 138;                         /* nobody answers: timeout */
    if (!command_ok(unit, r->cmd, sector, &dir, &len)) {
        if (slot(unit))
            slot(unit)->err = ST_CMD;
        return 139;
    }
    memset(buf, 0, sizeof buf);
    if (dir == DIR_OUT)
        memcpy(buf, r->data, r->len < len ? r->len : (size_t)len);
    uint8_t st = execute(unit, r->cmd, sector, buf, len);
    if (dir == DIR_IN) {
        r->got = (uint16_t)len;
        memcpy(r->data, buf, r->len < len ? r->len : (size_t)len);
    }
    return st;
}

/* ---- the wires --------------------------------------------------------------
 *
 * Times are machine cycles (1 ms = 1773). The pauses are those of a 1050:
 * the answer to a command comes about 0.4 ms after the command line goes
 * up, "complete" at least 0.25 ms after the ACK. */

#define T_ACK        710                /* command line up -> ACK or NAK */
#define T_DATA_ACK   1800               /* end of a data frame -> ACK or NAK */
#define T_COMPLETE   700                /* ACK -> complete, for a quick command */
#define T_SECTOR     8900               /* ... for a sector: 5 ms */
#define T_WRITE      21000              /* ... for a write: 12 ms */
#define T_FORMAT     355000             /* ... for a format: 0.2 s */
#define T_FRAME      540                /* complete -> first byte of a data frame */
#define NORMAL_BYTE  924                /* a byte at 19200 baud: 10 bits of 92.4 cycles */
#define MAX_FRAME    520

static struct {
    uint8_t cmdline;                    /* the command line is low */
    uint8_t nframe, frame[5];           /* the command frame so far */
    unsigned cmd_bit;                   /* cycles per bit of its first byte */

    uint8_t waiting;                    /* a data frame from the computer is due */
    uint8_t unit, cmd;
    int sector, len, have;
    uint8_t data[MAX_FRAME + 1];

    uint8_t out[MAX_FRAME + 4];         /* the answer: bytes to send, */
    uint32_t gap[MAX_FRAME + 4];        /* the pause before each, in cycles */
    int n, pos;
    unsigned bit, byte_time;            /* of the speed the command came at */
    uint32_t next;                      /* when the next byte starts */
} bus;

static uint8_t checksum(const uint8_t *p, int n)
{
    unsigned sum = 0;
    for (int i = 0; i < n; i++) {
        sum += p[i];
        sum = (sum & 0xFF) + (sum >> 8);
    }
    return (uint8_t)sum;
}

static void send_next(void)
{
    pokey_serial_in(bus.out[bus.pos], bus.bit);
    if (++bus.pos < bus.n) {
        bus.next += bus.byte_time + bus.gap[bus.pos];
        mach_schedule(EV_SIO, bus.next, send_next);
    }
}

static void answer_start(void)
{
    bus.n = bus.pos = 0;
}

static void answer(uint8_t byte, uint32_t gap)
{
    bus.out[bus.n] = byte;
    bus.gap[bus.n++] = gap;
}

/* the frame of an answer: its bytes and the checksum */
static void answer_frame(const uint8_t *p, int n, uint32_t gap)
{
    for (int i = 0; i < n; i++)
        answer(p[i], i ? 0 : gap);
    answer(checksum(p, n), 0);
}

static void answer_go(void)
{
    bus.next = mach_clock + bus.gap[0];
    mach_schedule(EV_SIO, bus.next, send_next);
}

/* The data frame, if any, has been received (or none is needed): run the
 * command and send "complete" or "error", and the data frame for the
 * computer. `first` is the pause before the ACK. */
static void run_command(uint32_t first)
{
    uint8_t cmd = bus.cmd;
    int unit = bus.unit, dir = DIR_NONE, len = 0;
    command_ok(unit, cmd, bus.sector, &dir, &len);
    uint8_t st = execute(unit, cmd, bus.sector, bus.data, len);
    uint32_t t = cmd == 0x21 || cmd == 0x22 ? T_FORMAT
               : cmd == 0x50 || cmd == 0x57 ? T_WRITE
               : cmd == 0x52 ? T_SECTOR : T_COMPLETE;
    answer(0x41, first);
    answer(st == 1 ? 0x43 : 0x45, t);
    if (dir == DIR_IN)
        answer_frame(bus.data, len, T_FRAME);
}

static void command_frame_done(void)
{
    int unit = bus.frame[0] - 0x30;
    if (bus.nframe != 5 || unit < 1 || unit > UNITS || !drive_here(unit))
        return;                         /* not for us, or broken: ignored */
    if (checksum(bus.frame, 4) != bus.frame[4])
        return;
    bus.bit = bus.cmd_bit < 70 ? bus.cmd_bit : 92;     /* a fast command gets a fast answer */
    bus.byte_time = bus.cmd_bit < 70 ? 10 * bus.cmd_bit : NORMAL_BYTE;
    bus.unit = (uint8_t)unit;
    bus.cmd = bus.frame[1];
    bus.sector = bus.frame[2] | bus.frame[3] << 8;
    int dir = DIR_NONE, len = 0;
    answer_start();
    if (!command_ok(unit, bus.cmd, bus.sector, &dir, &len)) {
        if (slot(unit))
            slot(unit)->err = ST_CMD;
        answer(0x4E, T_ACK);
    } else if (dir == DIR_OUT) {
        answer(0x41, T_ACK);
        bus.waiting = 1;
        bus.len = len;
        bus.have = 0;
    } else {
        memset(bus.data, 0, sizeof bus.data);
        run_command(T_ACK);
    }
    answer_go();
}

void sio_reset(void)
{
    mach_cancel(EV_SIO);
    mach_cancel(EV_SIO2);
    tape_motor(0);
    bus.cmdline = bus.nframe = bus.waiting = 0;
    bus.n = bus.pos = 0;
}

void sio_line_command(int asserted)
{
    if (asserted == bus.cmdline)
        return;
    bus.cmdline = (uint8_t)asserted;
    if (asserted) {                     /* a new command: whatever was going on stops */
        mach_cancel(EV_SIO);
        bus.nframe = bus.waiting = 0;
        bus.n = bus.pos = 0;
        return;
    }
    command_frame_done();
}

void sio_line_motor(int on) { tape_motor(on); }

void sio_byte_out(uint8_t byte, unsigned cycles_per_bit)
{
    if (bus.cmdline) {
        if (bus.nframe < 5) {
            if (!bus.nframe)
                bus.cmd_bit = cycles_per_bit;
            bus.frame[bus.nframe] = byte;
        }
        bus.nframe++;                   /* more than 5: the frame is broken */
        if (bus.nframe > 5)
            bus.nframe = 6;
        return;
    }
    if (!bus.waiting)
        return;
    bus.data[bus.have++] = byte;
    if (bus.have < bus.len + 1)
        return;
    bus.waiting = 0;
    answer_start();
    if (checksum(bus.data, bus.len) != bus.data[bus.len]) {
        if (slot(bus.unit))
            slot(bus.unit)->err = ST_DATA;
        answer(0x4E, T_DATA_ACK);
    } else {
        run_command(T_DATA_ACK);
    }
    answer_go();
}
