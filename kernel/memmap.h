/* memmap.h - the 64 KiB Atari RAM. Addresses are in atari.h. */
#ifndef MEMMAP_H
#define MEMMAP_H
#include <stdint.h>
#include "atari.h"

uint8_t atari_random(void);       /* POKEY RANDOM */

#endif
