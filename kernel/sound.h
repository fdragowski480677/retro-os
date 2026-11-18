/* sound.h - Atari-style SOUND on the PC speaker (one voice, square wave). */
#ifndef SOUND_H
#define SOUND_H
#include <stdint.h>

void sound_set(int voice, int pitch, int distortion, int volume);
void sound_off(void);
void sound_click(void);                 /* key click */
void sound_bell(void);                  /* ATASCII 253 */
void sound_tick(uint32_t now_ms);       /* from the timer IRQ, 1000 Hz */

#endif
