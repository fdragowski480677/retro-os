/* pokey.h - POKEY: sound, timers, keyboard, paddles, random numbers and
 * the serial port. Synthesis of the sound is in pokeysnd.c. */
#ifndef POKEY_H
#define POKEY_H
#include <stdint.h>

void pokey_reset(void);
uint8_t pokey_read(int reg);            /* 0-15 */
void pokey_write(int reg, uint8_t v);
uint8_t pokey_random(void);             /* RANDOM */

/* The keyboard, in one of two ways. The PC keyboard driver says what is held
 * down now, whenever that changes (not when the PC repeats a key); or a key
 * is typed: pressed, held for two frames, released; a KBCODE value. Both may
 * be called in an interrupt. POKEY's switches follow as fast as its scan can
 * see them, so nothing gets lost. */
void pokey_key_set(int code6_or_minus1, int shift, int ctrl);
void pokey_key(int code);
void pokey_break(void);                 /* the BREAK key was hit */
int  pokey_key_pending(void);           /* keys that still wait to be pressed */
void pokey_frame(void);                 /* once per frame: look at the PC's keys */
extern uint8_t pokey_kbcode, pokey_irqst, pokey_irqen;

void pokey_set_pot(int n, int value);   /* paddle 0-7: 0-227, 228 = at rest */

/* serial port, device side (sio.c). Cycles are machine cycles. POKEY calls
 * sio_byte_out(byte, cycles per bit) when the stop bit has been sent. */
void pokey_serial_in(uint8_t byte, unsigned cycles_per_bit);
                                        /* a device starts sending a byte now */
void pokey_serial_line(int level);      /* a raw bit stream (cassette): the input
                                         * line goes to 0 or 1 now; it rests at 1 */
int  pokey_serial_out(void);            /* the output line now: 0 or 1 */
unsigned pokey_serial_out_time(void);   /* cycles per bit POKEY would send with, */
unsigned pokey_serial_in_time(void);    /* ... receive with; 0 = external clock */

#endif
