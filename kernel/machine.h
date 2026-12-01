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

/* Time. mach_clock counts machine cycles (1.77 MHz) and wraps; compare
 * with (int32_t)(a - b). A chip asks to be called at an exact cycle; one
 * event of each kind can be pending. */
extern uint32_t mach_clock;
enum mach_event {
    EV_TIMER1, EV_TIMER2, EV_TIMER4,    /* pokey.c */
    EV_SEROUT, EV_SERIN, EV_KEYSCAN, EV_POT, EV_POKEY,
    EV_SIO, EV_SIO2, EV_TAPE,           /* sio.c */
    EV_COUNT
};
void mach_schedule(int ev, uint32_t when, void (*fn)(void));
void mach_cancel(int ev);

int machine_line(void);                 /* scan line being drawn, 0-311 */
int machine_cycle_x(void);              /* machine cycle on it, 0-113 */

#endif
