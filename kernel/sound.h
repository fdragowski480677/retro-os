/* sound.h - POKEY sound on the PC speaker.
 *
 * Programs (and the SOUND statement) write the POKEY registers AUDF1-4,
 * AUDC1-4 and AUDCTL ($D200-$D208). The PC speaker has one square-wave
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

#endif
