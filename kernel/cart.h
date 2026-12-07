/* cart.h - cartridges: plain ROMs of 2K to 16K and the bank-switched ones listed
 * in cart.c (Williams, Express, Diamond, SpartaDOS X, Atarimax, XEGS, MegaCart,
 * Phoenix, Blizzard). */
#ifndef CART_H
#define CART_H
#include <stdint.h>

#define CART_RAW_2K 1002        /* types of raw ROM files, which have no CAR header */
#define CART_RAW_4K 1004

int  cart_type_supported(int type, uint32_t len);   /* CAR header type */
const char *cart_type_name(int type);               /* "XEGS 64K", "" if unknown */
int  cart_raw_type(uint32_t len);                   /* a ROM image of 2K, 4K, 8K or 16K: its type, else 0 */
void cart_remove(void);
void cart_insert(const uint8_t *data, uint32_t len, int type);
int  cart_present(void);                /* plugged in and switched on (TRIG3) */
uint16_t cart_start(void);              /* lowest cartridge address, $C000 if none */

/* $8000-$BFFF: 1 and the byte in *v if the cartridge answers at `a`. */
int  cart_read(uint16_t a, uint8_t *v);
/* 1 if the cartridge, not RAM, gets writes at `a`. */
int  cart_write(uint16_t a, uint8_t v);
/* $D500-$D5FF, both reads and writes. Returns what a read sees. */
uint8_t cart_control(uint16_t a, uint8_t v, int write);

#endif
