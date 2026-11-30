/* pokeysnd.h - POKEY's four sound channels as audio samples.
 *
 * Each channel divides a clock (64 kHz, 15 kHz or 1.79 MHz) by its AUDF;
 * channels 1+2 and 3+4 can join into 16-bit dividers. AUDC picks the
 * volume and the distortion: pure tone, or the output sampled from the
 * 4-, 5-, 9- and 17-bit polynomial counters (the noises of explosions and
 * engines); bit 4 is "volume only" (a DC level: sampled speech and music).
 * AUDCTL also has the two high-pass filters. Output is averaged over each
 * sample, as the analog stage of the real chip does. */
#ifndef POKEYSND_H
#define POKEYSND_H
#include <stdint.h>

#define POKEYSND_RATE 22050

void pokeysnd_reset(void);
void pokeysnd_write(int reg, uint8_t value);    /* 0-7 AUDF1/AUDC1..AUDC4, 8 AUDCTL */
void pokeysnd_beep(unsigned hz, unsigned ms);   /* key click, console buzzer */
/* n samples, unsigned 8-bit mono at POKEYSND_RATE */
void pokeysnd_render(uint8_t *out, int n);

#endif
