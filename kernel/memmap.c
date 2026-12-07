/* memmap.c - the 64 KiB of Atari RAM.
 *
 * vmem[] is the RAM of the 65XE, the memory BASIC's program and the OS's
 * variables live in. What the 6502 sees at an address (ROM, hardware
 * registers, a cartridge) is decided by machine.c: bus_read() and
 * bus_write() give that view to C code, which PEEK and POKE use. */
#include "memmap.h"
#include "machine.h"
#include "pokey.h"

uint8_t vmem[65536];

/* RANDOM changes with every cycle: let a few go by, so that BASIC's
 * next try gets another number. */
uint8_t atari_random(void)
{
    machine_spend(7);
    return pokey_random();
}
