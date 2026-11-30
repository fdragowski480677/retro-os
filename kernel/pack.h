/* pack.h - the "disk" in drive D1: a pack of program files appended to
 * the boot image (made by tools/mkpack.py from the games/ folder).
 *
 * The boot sector copies it to 1 MiB; the host simulator loads the file
 * named by $RETRO_PACK. Layout: "RETROPAK", u16 count, 6 bytes reserved,
 * then count entries of 32 bytes (name[12], u32 offset, u32 size, 12
 * reserved), then the files. Names are 8.3, upper case. */
#ifndef PACK_H
#define PACK_H
#include <stdint.h>

#define PACK_ADDR 0x100000

void pack_init(void);
int  pack_count(void);
const char *pack_name(int i);                 /* "NAME.EXT" */
const uint8_t *pack_data(int i, uint32_t *len);
int  pack_find(const char *name);             /* wildcards * and ?; -1 if none */
int  pack_match(const char *pattern, const char *name);

/* Files of the disk as the D: device reads them (BASIC and 6502 programs) */
struct pack_file {
    const uint8_t *p;
    uint32_t len, pos;
    int open;
};
/* "D1:NAME.EXT" (or "NAME.EXT") -> "NAME.EXT" in upper case */
void pack_spec_name(const uint8_t *spec, int len, char *name, int max);
/* aux1 as for OPEN: 4 read, 6 directory, 8 write. Returns 1 or an Atari
 * error: 170 file not found, 144 the disk is write protected. */
int  pack_open(struct pack_file *f, const char *name, int aux1);
int  pack_getc(struct pack_file *f, uint8_t *c);  /* 1, or 136 at the end */

#endif
