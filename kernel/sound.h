/* sound.h - POKEY sound, on a Sound Blaster or the PC speaker.
 *
 * Programs (and the SOUND statement) write the POKEY registers AUDF1-4,
 * AUDC1-4 and AUDCTL ($D200-$D208). With a sound card pokeysnd.c makes
 * the samples of all four channels, and sb.c plays them. The PC speaker has one square-wave
 * voice, so the loudest channel plays; distortions other than pure tone
 * are imitated by jittering the pitch, which sounds like noise. */
#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>

void sound_reset(void);
void sound_poke(int reg, uint8_t value);   /* reg 0-8 = AUDF1..AUDCTL */
void sound_click(void);                    /* key click */
void sound_bell(void);                     /* the console buzzer */
void sound_tick(uint32_t now_ms);          /* 1000 Hz, from the timer IRQ */


/* Sampled output. While a 6502 program runs, the machine makes the samples
 * scan line by scan line, so register writes land at the right time; they
 * wait in a queue until the card asks. Whatever is missing is made then. */
void sound_use_pcm(void);                  /* a sample player exists */
void sound_line(void);                     /* one scan line of machine time */
void sound_pull(uint8_t *out, int n);      /* the card wants n samples */

#endif
