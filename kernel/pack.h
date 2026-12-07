/* pack.h - the "disk" in drive D1: a pack of program files at the end of the
 * boot disk (made by tools/mkpack.py from games/ and samples/). You can save
 * files in it: they are kept in memory and written back to the boot disk a
 * second after the last change (blk.h), so they are there after a restart.
 *
 * The boot loader copies the pack to 1 MiB; the host simulator loads the
 * file named by $RETRO_PACK. Layout, in 512-byte sectors:
 *
 *   0-8     table A      each table: a header of 32 bytes, "RETROPAK",
 *   9-17    table B      u32 generation, u16 count, u16 version (2), u32
 *                        size of the pack, u32 CRC-32, 8 reserved; then 128
 *                        entries of 32 bytes: name[12], u32 offset, u32
 *                        size, u8 flags, 11 reserved. The CRC covers the
 *                        header (its CRC field 0) and all the entries.
 *   18...   the files    each starts on a sector; free space is whatever
 *                        no entry covers
 *
 * Of the two tables the valid one with the higher generation counts. A
 * change is written in this order: the sectors of new file data (into free
 * space no table uses), then the other table with generation + 1. Power
 * failing at any point leaves either the old state or the new one. Names are
 * 8.3, upper case; entries are sorted by name. */
#ifndef PACK_H
#define PACK_H
#include <stdint.h>

#define PACK_ADDR 0x100000
#define PACK_MAX_FILES 128

enum { PACK_LOCKED = 1,         /* flags of an entry */
       PACK_SAVED = 2 };        /* made on this disk, not by mkpack.py: `make` keeps it */

void pack_init(void);
/* The pack is `bytes` bytes in memory at `ram` (a multiple of 512), the
 * sector `lba` of the boot disk. Used by pack_init() and tests. */
void pack_attach(uint8_t *ram, uint32_t bytes, uint32_t lba);
int  pack_present(void);                      /* there is a pack with a valid table */
int  pack_count(void);
const char *pack_name(int i);                 /* "NAME.EXT" */
const uint8_t *pack_data(int i, uint32_t *len);
int  pack_find(const char *name);             /* wildcards * and ?; -1 if none */
int  pack_match(const char *pattern, const char *name);

/* A file as the D: device reads it (BASIC and 6502 programs) */
struct pack_file {
    const uint8_t *p;
    uint32_t len, pos;
    int open;
};
int  pack_getc(struct pack_file *f, uint8_t *c);  /* 1, or 136 at the end */

/* ---- changing the pack ---- */
/* Put a file in the pack, replacing one of the same name. Returns 1, or an
 * Atari error: 162 disk full (no free space that long), 169 directory full. */
int  pack_save(const char *name, const uint8_t *data, uint32_t len);
int  pack_delete(int i);
int  pack_rename(int i, const char *to);      /* 1, or 165 if the name is taken */
int  pack_locked(int i);
void pack_lock(int i, int on);
uint32_t pack_free(void);                     /* bytes not used by any file */
/* a disk image inside the pack was changed in place: write it back too */
void pack_touch(const void *p, uint32_t len);
/* once a frame: writes changes back to the disk when they are a second old */
void pack_service(void);
int  pack_unsaved(void);                      /* changes not yet on the disk */

#endif
