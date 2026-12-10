/* audio.h - the PC's sound card, whichever there is.
 *
 * audio_init() tries the drivers in order of preference (Intel HD Audio,
 * AC'97, Sound Blaster) and keeps the first that works. Every driver plays
 * a ring of stereo 16-bit samples by DMA, for ever; the 1000 Hz timer looks
 * how far the card has got and writes new samples ahead of it. No card
 * interrupts are used, so a driver can never hang the machine, and every
 * wait for hardware has a time limit. Without a card, sound.c falls back to
 * the PC speaker. */
#ifndef AUDIO_H
#define AUDIO_H
#include <stdint.h>

void audio_init(void);
void audio_tick(void);          /* from the timer interrupt */
const char *audio_name(void);   /* the card in use, or 0 */

/* The menu's controls. Volume is 0-10 (10 as POKEY makes it, 0 silent, in
 * between by the square of it, which is how loudness is heard); a paused
 * machine makes no sound. The PC speaker has neither. */
void audio_set_volume(int level);
int  audio_get_volume(void);
void audio_set_paused(int on);

/* ---- for the drivers ---- */

/* A ring of stereo frames (left, right) that a card plays by DMA. */
struct audio_ring {
    int16_t *buf;
    uint32_t frames;            /* a power of two */
    uint32_t wr;                /* the next frame to write */
    uint32_t lead;              /* how far ahead of the card to keep it */
    uint32_t rate;              /* the card's rate: 44100, or 48000 (resampled) */
};

/* The card has played up to frame pos: write more, up to its lead. If it
 * has overtaken us (the machine stood still), carry on from where it is. */
void audio_feed(struct audio_ring *r, uint32_t pos);

/* Wait until (cond) holds or about ms milliseconds have gone by; 1 if it
 * holds. Counts port reads, so it works with interrupts off and before the
 * clock runs. */
#define AUDIO_WAIT(cond, ms) ({ int ok_ = (cond); \
    for (uint32_t n_ = 0; !ok_ && n_ < (ms) * 1000u; n_++) { io_wait(); ok_ = (cond); } \
    ok_; })

#endif
