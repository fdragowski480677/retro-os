/* sio.h - the SIO bus and its devices: disk drives D1:-D4: holding ATR or
 * XFD images, and the cassette recorder (tape.c).
 *
 * Two ways in: sio_command_frame() is the whole transaction in one call,
 * for the OS's SIOV; the sio_line_*()/sio_byte_out() calls are the wires
 * themselves, for programs that drive POKEY's serial port directly. Both
 * run the same drive commands, so what one sees the other sees. */
#ifndef SIO_H
#define SIO_H
#include <stdint.h>

/* ---- disk drives (unit 1-4) ---- */
/* Put an image in a drive: an ATR file (16-byte header; sectors of 128, 256
 * or 512 bytes) or an XFD file (just the sectors; 90K, 130K or 180K). The
 * image stays where it is: writes go straight into it, so it must be RAM.
 * Returns 1 if the file is a disk image. */
int  disk_mount(int unit, uint8_t *image, uint32_t len);
/* An empty disk: secsize 128 or 256 (or 512), sectors up to 1040 (128) or 720. */
int  disk_mount_blank(int unit, int secsize, int sectors);
void disk_eject(int unit);
/* The disk a boot disk (.ATR run from the disk menu) puts in D1: for as long
 * as it runs; the drive's own image comes back after it. */
int  disk_mount_boot(uint8_t *image, uint32_t len);
void disk_eject_boot(void);
int  disk_present(int unit);            /* an image is in the drive */
int  disk_sector_size(int unit);        /* of sectors 4 and up; 128 if no disk */
int  disk_sectors(int unit);
int  disk_protected(int unit);          /* write protect flag (ATR header) */
void disk_protect(int unit, int on);
const uint8_t *disk_file(int unit, uint32_t *len);  /* the image as a file, to save */
/* Read/write one sector; returns bytes moved (128 for sectors 1-3), 0 if
 * there is no such sector or the disk is write protected. */
int  disk_read(int unit, int sector, uint8_t *buf);
int  disk_write(int unit, int sector, const uint8_t *buf);

/* ---- SIOV: one complete operation ---- */
struct sio_req {
    uint8_t dev, cmd, aux1, aux2;       /* dev = $31 for D1: */
    uint8_t dir;                        /* DSTATS: $40 read, $80 write, 0 none */
    uint16_t len;                       /* bytes the caller has room for / sends */
    uint8_t *data;                      /* len bytes, read or written */
    uint16_t got;                       /* out: bytes the device sent */
};
uint8_t sio_command_frame(struct sio_req *r);   /* 1 = ok, else an SIO error:
                                         * 138 no answer, 139 NAK, 144 device error */

/* ---- the wires ---- */
void sio_reset(void);                   /* RESET or power on */
void sio_line_command(int asserted);    /* PIA CB2 */
void sio_line_motor(int on);            /* PIA CA2 */
void sio_byte_out(uint8_t byte, unsigned cycles_per_bit);   /* POKEY sent a byte */

#endif
