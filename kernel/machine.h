/* machine.h - the 65XE as a 6502 machine: runs real Atari programs.
 *
 * Binary files (.XEX/.COM), boot disks (.ATR) and cartridges (.CAR/.ROM)
 * run on an emulated 6502 with ANTIC, GTIA, POKEY and PIA, under an OS
 * ROM whose entry points (CIO, SIO, the vertical blank, the interrupt
 * vectors ...) are implemented by RETRO OS itself (xos.c). */
#ifndef MACHINE_H
#define MACHINE_H
#include <stdint.h>

extern int machine_active;

enum { MACHINE_EXIT = 1,        /* the program went back to DOS */
       MACHINE_POWER = 2 };     /* Shift+F5: the computer was switched off */

/* Run a program file until it exits. Returns MACHINE_EXIT/MACHINE_POWER,
 * or -1 if the file is not a kind of program the machine knows. RAM is
 * saved before and restored after, so a BASIC program survives. */
int  machine_run(const char *name, const uint8_t *data, uint32_t len);

void machine_key(int code);       /* keyboard.c: an Atari key code */
void machine_break(void);         /* the BREAK key */
int  machine_key_pending(void);   /* keys not yet delivered to the 6502 */
void machine_idle(void);          /* C code waits: keep frames going */

/* for the OS (xos.c) */
uint8_t bus_read(uint16_t addr);
void bus_write(uint16_t addr, uint8_t v);
void machine_stop(int reason);
void machine_hw_reset(void);
int  machine_cart_type(int type, uint32_t len);   /* 1 if supported */
void machine_insert_cart(const uint8_t *data, uint32_t len, int type);
uint16_t machine_cart_start(void);                /* lowest cartridge address */
extern uint8_t pokey_irqst, pokey_irqen, pokey_kbcode;

#endif
