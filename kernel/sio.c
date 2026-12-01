/* sio.c - the SIO bus (see sio.h). */
#include "sio.h"
#include "lib.h"

#define UNITS 4
static struct drive {
    uint8_t *img;                       /* sector data, after the 16-byte header */
    uint32_t bytes;
    int secsize, sectors;
} drive[UNITS];

int disk_mount(int unit, uint8_t *data, uint32_t len)
{
    struct drive *d = &drive[unit - 1];
    d->img = 0;
    if (len < 16 || data[0] != 0x96 || data[1] != 0x02)
        return 0;
    uint32_t bytes = ((uint32_t)data[2] | (uint32_t)data[3] << 8 | (uint32_t)data[6] << 16) * 16;
    if (bytes > len - 16)
        bytes = len - 16;
    d->img = data + 16;                 /* writes go to the in-memory copy */
    d->bytes = bytes;
    d->secsize = data[4] | data[5] << 8;
    if (d->secsize != 256 && d->secsize != 512)
        d->secsize = 128;
    d->sectors = d->secsize == 128 ? (int)(bytes / 128)
               : (int)(bytes < 384 ? bytes / 128 : 3 + (bytes - 384) / (uint32_t)d->secsize);
    return 1;
}

void disk_eject(int unit)       { drive[unit - 1].img = 0; }
int  disk_present(int unit)     { return unit >= 1 && unit <= UNITS && drive[unit - 1].img != 0; }
int  disk_sector_size(int unit) { return disk_present(unit) ? drive[unit - 1].secsize : 128; }

/* where sector s starts, and its size; -1 if there is no such sector */
static long locate(int unit, int s, int *size)
{
    if (!disk_present(unit))
        return -1;
    struct drive *d = &drive[unit - 1];
    long off;
    if (s < 1 || s > d->sectors)
        return -1;
    if (d->secsize == 128 || s <= 3) {
        *size = 128;
        off = (long)(s - 1) * 128;
    } else {
        *size = d->secsize;
        off = 384 + (long)(s - 4) * d->secsize;
    }
    if (off + *size > (long)d->bytes)
        return -1;
    return off;
}

int disk_read(int unit, int s, uint8_t *buf)
{
    int size;
    long off = locate(unit, s, &size);
    if (off < 0)
        return 0;
    memcpy(buf, drive[unit - 1].img + off, (size_t)size);
    return size;
}

int disk_write(int unit, int s, const uint8_t *buf)
{
    int size;
    long off = locate(unit, s, &size);
    if (off < 0)
        return 0;
    memcpy(drive[unit - 1].img + off, buf, (size_t)size);
    return size;
}

static uint8_t disk_command(int unit, struct sio_req *r)
{
    struct drive *d = &drive[unit - 1];
    int s = r->aux1 | r->aux2 << 8, size = 0;
    uint8_t buf[512];
    switch (r->cmd) {
    case 0x52:                              /* read sector */
        size = disk_read(unit, s, buf);
        if (!size)
            return 144;
        memcpy(r->data, buf, r->len < size ? r->len : (size_t)size);
        return 1;
    case 0x50: case 0x57:                   /* put / write sector */
        if (locate(unit, s, &size) < 0)
            return 144;
        disk_read(unit, s, buf);
        memcpy(buf, r->data, r->len < size ? r->len : (size_t)size);
        disk_write(unit, s, buf);
        return 1;
    case 0x53: {                            /* status */
        uint8_t st[4] = { (uint8_t)(d->secsize == 128 ? 0x10 : 0x30), 0xFF, 0xE0, 0x00 };
        memcpy(r->data, st, r->len < 4 ? r->len : 4);
        return 1;
    }
    case 0x21: case 0x22:                   /* format */
        memset(d->img, 0, d->bytes);
        memset(r->data, 0xFF, r->len);
        return 1;
    default:
        return 139;                         /* device NAK */
    }
}

uint8_t sio_command_frame(struct sio_req *r)
{
    int unit = r->dev - 0x30;
    if (unit < 1 || unit > UNITS || !disk_present(unit))
        return 138;                         /* nobody answers: timeout */
    return disk_command(unit, r);
}

void sio_line_command(int asserted) { (void)asserted; }
void sio_line_motor(int on)         { (void)on; }
void sio_byte_out(uint8_t byte, unsigned cycles_per_bit) { (void)byte; (void)cycles_per_bit; }
