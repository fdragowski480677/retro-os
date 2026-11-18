/* memmap.h - the 64 KiB Atari memory: RAM, ROM and hardware registers.
 * Addresses are in atari.h. */
#ifndef MEMMAP_H
#define MEMMAP_H
#include <stdint.h>
#include "atari.h"

void memmap_cold(void);           /* power on: clear RAM, install ROM font */
void memmap_warm(void);           /* RESET: OS variables back to defaults  */
uint8_t peek(uint16_t addr);      /* with hardware registers               */
void poke(uint16_t addr, uint8_t value);   /* ROM is read-only            */
void memmap_vbi(void);            /* 50 times a second, from the timer IRQ */
void memmap_service(void);        /* deferred work, called when idle       */
uint8_t atari_random(void);       /* POKEY RANDOM                          */

#endif
