/* pokeytim.h - POKEY's four countdown timers.
 *
 * Used twice: pokey.c runs one set for the interrupts and the serial port,
 * pokeysnd.c another one for the sound (which may be made a little later
 * than it happens). Both see the same register writes.
 *
 * A timer counts pulses of its clock: every cycle (1.77 MHz), every 28th
 * (64 kHz) or every 114th (15 kHz). When the pulse of cycle p finds the
 * counter at zero, the rest follows from the delays inside the chip:
 *
 *      p + 2   too late for STIMER to stop it: "the timer underflows"
 *      p + 3   joined timers: the low one gives the high one a pulse
 *      p + 4   the counter is loaded from AUDF again
 *      p + 5   the output: interrupt, audio and serial port clock
 *      p + 6   two-tone mode: timers 1 and 2 are both loaded again
 *
 * So the period is AUDF + 4 cycles at 1.77 MHz (AUDF + 7 when joined), but
 * AUDF + 1 pulses of the slow clocks: those leave time for the reload.
 * STIMER in cycle s loads all counters in cycle s + 3.
 *
 * Nothing here runs by itself: times are worked out in advance, and
 * ptim_run() catches up with the clock. */
#ifndef POKEYTIM_H
#define POKEYTIM_H
#include <stdint.h>

enum {                      /* what a timer is doing */
    T_HELD,                 /* kept in reset by the serial port */
    T_WAIT,                 /* `left` pulses to go, but its clock stands still */
    T_COUNT,                /* counting; underflows in cycle `when` */
    T_LOAD                  /* will be loaded from AUDF in cycle `when` */
};

struct pokeytim {
    uint8_t audf[4], audctl, skctl;
    uint8_t listen;         /* bit i: every underflow of timer i matters */
    uint8_t follow;         /* these and what drives them */
    uint8_t mark;           /* the serial output is at 1 (for two-tone mode) */
    uint8_t step[4];        /* cycles between two pulses of the clock, 0 = none */
    uint32_t base28, base114;   /* cycles of some past pulses of the slow clocks */
    uint32_t resync;        /* two-tone: no reload of 1 and 2 before this cycle */
    uint32_t changed;       /* when the clocks were changed last */
    struct ptimer {
        uint32_t when;
        uint16_t left;
        uint8_t state;
    } t[4];
    /* timer i underflowed in cycle c (n times up to c, if nobody listens) */
    void (*tick)(int i, uint32_t c, uint32_t n);
};

void ptim_reset(struct pokeytim *x, uint32_t now);
void ptim_run(struct pokeytim *x, uint32_t now);        /* up to and including cycle now */
/* Whose underflows matter? ptim_follow() is ptim_run() for those timers only;
 * the others are made up for later (after 2 minutes at the latest). */
void ptim_listen(struct pokeytim *x, uint8_t mask, uint32_t now);
void ptim_follow(struct pokeytim *x, uint32_t now);
/* A register write in cycle now: 0 2 4 6 AUDF, 8 AUDCTL, 9 STIMER, 15 SKCTL. */
void ptim_write(struct pokeytim *x, int reg, uint8_t v, uint32_t now);
void ptim_hold(struct pokeytim *x, int on, uint32_t now);   /* timers 3 and 4 */
/* When to look at timer i again: its next output, or the first moment when
 * that is known. 0 = it stands still. */
int ptim_next(const struct pokeytim *x, int i, uint32_t *when);
uint32_t ptim_period(const struct pokeytim *x, int i);  /* in cycles; 0 = stopped */
/* the first pulse of the 15 kHz clock in or after cycle t */
uint32_t ptim_pulse15(const struct pokeytim *x, uint32_t t);

#endif
