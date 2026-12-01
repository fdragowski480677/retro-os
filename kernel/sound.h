/* sound.h - POKEY sound, on a sound card or the PC speaker.
 *
 * Programs (and the SOUND statement) write the POKEY registers AUDF1-4,
 * AUDC1-4 and AUDCTL ($D200-$D208). pokeysnd.c turns them into samples,
 * and the sound card drivers take those. The PC speaker has only a
 * square-wave voice, so it plays the channel that matters most. */
#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>

void sound_reset(void);                    /* silence */
void sound_poke(int reg, uint8_t value);   /* 0-8 = AUDF1..AUDCTL, or SND_... */
void sound_console(int level);             /* GTIA's console speaker: CONSOL bit 3 */
void sound_click(void);                    /* key click */
void sound_bell(void);                     /* the console buzzer */
void sound_tick(uint32_t now_ms);          /* 1000 Hz, from the timer IRQ */

/* Sampled output. The machine makes samples as it goes, a scan line at a
 * time, and they wait in a queue until the card asks for them. A card and a
 * machine never run at exactly the same speed: the pace of making samples
 * follows the length of the queue, by a few parts in a thousand. If the
 * queue runs dry all the same (the machine stands still, or is too slow),
 * POKEY just plays on, and if it gets too long some time is left out, in
 * both cases without a jump in the sound. */
void sound_use_pcm(void);                  /* a sample player exists */
void sound_line(void);                     /* one scan line of machine time */
void sound_pull16(int16_t *mono, int n);   /* the card wants n samples, 44100 Hz */
void sound_pull(uint8_t *out, int n);      /* ... 8 bits unsigned, 22050 Hz */

#endif
