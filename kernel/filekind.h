/* filekind.h - what kind of program or disk a file is. The one place that
 * decides it, for the disk menu, machine_run() and the OS. */
#ifndef FILEKIND_H
#define FILEKIND_H
#include <stdint.h>

enum { FK_UNKNOWN,
       FK_XEX,          /* a binary file (FF FF header): .XEX .COM .OBJ */
       FK_DISK,         /* a disk image: ATR (header) or XFD (a size of a disk) */
       FK_CAR,          /* a cartridge with a CART header, of a type cart.c knows */
       FK_ROM,          /* a raw cartridge image of 2K to 16K, named *.ROM */
       FK_CAS,          /* a tape image: FUJI header */
       FK_BASIC,        /* a BASIC program saved with SAVE */
       FK_LISTING };    /* a BASIC program listed with LIST: lines of text */

/* The contents decide; the name only for a raw ROM (which has no header). */
int  file_kind(const char *name, const uint8_t *data, uint32_t len);
const char *file_kind_text(int kind);       /* "BINARY FILE", "BOOT DISK" ... */

#endif
