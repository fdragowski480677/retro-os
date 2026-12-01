/* cart.h - cartridges: standard 8K/16K and bank-switched ones. */
#ifndef CART_H
#define CART_H
#include <stdint.h>

int  cart_type_supported(int type, uint32_t len);   /* CAR header type */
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
