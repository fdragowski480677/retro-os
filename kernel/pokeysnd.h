/* pokeysnd.h - POKEY's four sound channels as audio samples.
 *
 * Each channel's timer (pokeytim.h) clocks a flip-flop. AUDC picks the
 * volume and what the flip-flop does: it toggles (a pure tone), or it takes
 * a bit from the 4-, 9- or 17-bit polynomial counter, and the 5-bit counter
 * may leave out some of the clocks: noises, engines, explosions. Bit 4 is
 * "volume only", a constant level (sampled speech and music). Two high-pass
 * filters are in AUDCTL.
 *
 * The four volumes are added by a circuit which saturates, and the sum
 * passes two amplifiers, whose capacitors take out the constant part.
 *
 * Register writes carry the cycle they happen in, and take effect there.
 * The level between two changes is averaged over short samples (176400 a
 * second), and a low-pass filter makes 44100 a second of them. */
#ifndef POKEYSND_H
#define POKEYSND_H
#include <stdint.h>

#define POKEYSND_RATE    22050          /* of the 8-bit output, for sound cards */
#define POKEYSND_RATE16  44100
#define POKEYSND_CLOCK   1773447u       /* PAL: machine cycles per second */

/* what pokeysnd_write() takes besides AUDF1..AUDC4 (0-7) and AUDCTL (8) */
enum { SND_STIMER = 9, SND_SKCTL = 15,
       SND_MARK,                        /* the bit on the serial output (two-tone mode) */
       SND_HOLD,                        /* 1 = timers 3 and 4 wait for a start bit */
       SND_SPEAKER };                   /* console speaker (GTIA) */

void pokeysnd_reset(void);
void pokeysnd_write(int reg, uint8_t value, uint32_t when);
void pokeysnd_beep(unsigned hz, unsigned ms);   /* key click, console buzzer */
void pokeysnd_run(uint32_t when);       /* make the samples up to this cycle */
uint32_t pokeysnd_now(void);            /* the cycle they have been made up to */

/* The pace: cycles per sample (44100 Hz), in 1/1024. */
#define POKEYSND_PACE (POKEYSND_CLOCK * 1024u / POKEYSND_RATE16)
void pokeysnd_pace(uint32_t pace);

/* the samples made and not yet taken; what does not fit is dropped */
#define POKEYSND_FIFO 4096
int  pokeysnd_ready(void);
void pokeysnd_take(int16_t *out, int n);        /* n <= pokeysnd_ready() */

#endif
