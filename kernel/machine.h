/* machine.h - the 65XE as a 6502 machine: runs real Atari programs.
 *
 * Binary files (.XEX/.COM), boot disks (.ATR) and cartridges (.CAR/.ROM)
 * run on an emulated 6502 with ANTIC, GTIA, POKEY and PIA, under an OS
 * ROM whose entry points (CIO, SIO, the vertical blank, the interrupt
 * vectors ...) are implemented by RETRO OS itself (xos.c). */
#ifndef MACHINE_H
#define MACHINE_H
#include <stdint.h>

enum { MACHINE_EXIT = 1,        /* the program went back to DOS */
       MACHINE_POWER = 2 };     /* Shift+F5: the computer was switched off */

/* The machine runs for ever: it is switched on, and the 6502 does the rest
 * (xos.c is the OS in its ROM, which starts BASIC like a cartridge). */
void machine_main(void) __attribute__((noreturn));

/* Put a program medium in (.XEX/.COM, .ATR boot disk, .CAR/.ROM cartridge),
 * save BASIC's RAM and switch off and on. with_basic: BASIC stays on (a DOS
 * disk then boots to READY). Returns -1 if the file is not a kind of
 * program the machine knows; otherwise it does not return. When the program
 * ends (or Shift+F5), RAM comes back and BASIC starts again with its
 * program kept. */
int  machine_run(const char *name, const uint8_t *data, uint32_t len, int with_basic);

void machine_reset(int how) __attribute__((noreturn));  /* 1 = RESET key, 2 = off and on */
void machine_stop(int reason) __attribute__((noreturn)); /* the program is over: see machine_run() */
int  machine_nested(void);        /* C code is waiting for 6502 code */
int  machine_has_medium(void);    /* a program medium is in (BASIC's RAM is saved) */
void machine_rerun(uint16_t pc);  /* leave all C code and go on at pc */

void machine_key(int code);       /* keyboard.c: an Atari key code */
void machine_break(void);         /* the BREAK key */
int  machine_key_pending(void);   /* keys not yet delivered to the 6502 */
void machine_idle(void);          /* C code waits: let a frame pass */

/* For C code that runs inside a ROM trap (see docs/DESIGN.md). */
void machine_spend(uint32_t cycles);    /* CPU cycles pass, interrupts are served */
void machine_call(uint16_t addr);       /* a 6502 subroutine, until its RTS */
void machine_call_with(uint16_t addr, const uint8_t *args, int n);  /* bytes pushed
                                          * above the return address, in order */

/* for the OS (xos.c) */
uint8_t bus_read(uint16_t addr);
void bus_write(uint16_t addr, uint8_t v);
void machine_map(void);           /* the memory banking has changed */
void machine_hw_reset(void);
extern uint8_t basic_rom[0x2000]; /* at $A000 when PORTB bit 1 is 0 */

/* a PAL machine by default; NTSC has 262 lines and another PAL register */
void machine_set_ntsc(int on);
int  machine_ntsc(void);

/* joystick and trigger in port 2 (keyboard.c may define them) */
int kbd_stick2(void);
int kbd_trigger2(void);

/* Time. mach_clock counts machine cycles (1.77 MHz) and wraps; compare
 * with (int32_t)(a - b). A chip asks to be called at an exact cycle; one
 * event of each kind can be pending. It runs at the start of that cycle,
 * before the CPU's access. */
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
