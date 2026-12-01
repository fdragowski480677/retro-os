/* sio.h - the SIO bus and its devices: disk drives D1:-D4: holding ATR
 * images (and, later, the cassette recorder).
 *
 * Two ways in: sio_command_frame() is the whole transaction in one call,
 * for the OS's SIOV; the sio_line_*()/sio_byte_out() calls are the wires
 * themselves, for programs that drive POKEY's serial port directly. */
#ifndef SIO_H
#define SIO_H
#include <stdint.h>

/* ---- disk drives (unit 1-4) ---- */
int  disk_mount(int unit, uint8_t *image, uint32_t len);   /* an ATR file; 1 = ok */
void disk_eject(int unit);
int  disk_present(int unit);
int  disk_sector_size(int unit);
/* Read/write one sector; returns bytes moved, 0 if there is no such sector. */
int  disk_read(int unit, int sector, uint8_t *buf);
int  disk_write(int unit, int sector, const uint8_t *buf);

/* ---- SIOV: one complete operation ---- */
struct sio_req {
    uint8_t dev, cmd, aux1, aux2;       /* dev = $31 for D1: */
    uint8_t dir;                        /* DSTATS: $40 read, $80 write, 0 none */
    uint16_t len;
    uint8_t *data;                      /* len bytes, read or written */
};
uint8_t sio_command_frame(struct sio_req *r);   /* 1 = ok, else an SIO error */

/* ---- the wires ---- */
void sio_line_command(int asserted);    /* PIA CB2 */
void sio_line_motor(int on);            /* PIA CA2 */
void sio_byte_out(uint8_t byte, unsigned cycles_per_bit);   /* POKEY sent a byte */

#endif
