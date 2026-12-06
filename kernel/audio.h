/* audio.h - the PC's sound card, whichever there is.
 *
 * audio_init() tries the drivers in order of preference and keeps the first
 * that works. Every driver plays a ring buffer by DMA, for ever; the 1000 Hz
 * timer looks how far the card has got and fills in new samples ahead of it
 * (sound_pull16, 44100 a second). No card interrupts are used, so a driver
 * can never hang the machine, and every wait for hardware has a time limit.
 * Without a card, sound.c falls back to the PC speaker. */
#ifndef AUDIO_H
#define AUDIO_H

void audio_init(void);
void audio_tick(void);          /* from the timer interrupt */
const char *audio_name(void);   /* the card in use, or 0 */

#endif
