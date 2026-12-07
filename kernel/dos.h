/* dos.h - the D: device: files on the disks in drives D1:-D4:.
 *
 * It is the handler CIO calls for D:, once for BASIC and for 6502 programs.
 * A disk image in a drive holds a DOS 2.0 / 2.5 file system (single or
 * enhanced density: VTOC, directory, files as chains of sectors with their
 * links in the last three bytes); D1: with no image in the drive is the
 * pack of program files on the boot disk (pack.h).
 *
 * n is the IOCB number, 0-7: each channel has its own open file. All
 * functions return 1 or an Atari error number: 138 no such drive, 144
 * device error, 162 disk full, 164 file number mismatch, 165 bad file name,
 * 167 file locked, 169 directory full, 170 file not found, 171 bad POINT. */
#ifndef DOS_H
#define DOS_H
#include <stdint.h>

void dos_reset(void);                   /* close everything (power on, RESET) */
/* spec is what the program wrote after the device letter ("D1:NAME.EXT" or
 * "D:" is passed whole); aux1 as for OPEN: 4 read, 6 directory, 8 write,
 * 9 append, 12 update. */
int  dos_open(int n, const uint8_t *spec, int len, uint8_t aux1);
int  dos_open_data(int n, const uint8_t *data, uint32_t len);   /* a read-only file in memory */
int  dos_close(int n);
int  dos_get(int n, uint8_t *c);
int  dos_put(int n, uint8_t c);
/* the drive's four status bytes (what STATUS puts in DVSTAT) */
int  dos_status(int n, uint8_t st[4]);
/* XIO: 32 rename ("D:OLD,NEW"), 33 delete, 35 lock, 36 unlock, 254 format
 * (these take a file name), 37 POINT and 38 NOTE (aux is AUX3-AUX5: the
 * sector number, low byte first, and the byte in it). */
int  dos_special(int n, uint8_t cmd, const uint8_t *spec, int len, uint8_t aux[3]);

/* DOS 2.0 / 2.5 file system on a disk, for tools and tests: an empty,
 * formatted disk (boot sectors, VTOC, directory) in the sectors of a drive. */
int  dos_format(int unit);

#endif
