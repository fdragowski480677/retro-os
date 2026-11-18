#include "sound.h"
#include "arch.h"
#include "io.h"

#define PIT_HZ    1193182u
#define POKEY_HZ  63337u      /* PAL POKEY "64 kHz" clock: SOUND 0,121,10,8 = middle C */

static uint32_t voice_hz[4];
static volatile int effect_active;
static volatile uint32_t effect_end;

/* PIT channel 2 drives the PC speaker; bits 0-1 of port 0x61 connect it. */
static void speaker(uint32_t hz)
{
    if (hz < 20 || hz > 20000) {
        outb(0x61, inb(0x61) & 0xFC);
        return;
    }
    uint32_t div = PIT_HZ / hz;
    outb(0x43, 0xB6);                   /* channel 2, lo/hi byte, square wave */
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    outb(0x61, inb(0x61) | 3);
}

/* One speaker, four Atari voices: the lowest-numbered playing voice wins. */
static uint32_t wanted_hz(void)
{
    for (int v = 0; v < 4; v++)
        if (voice_hz[v])
            return voice_hz[v];
    return 0;
}

void sound_set(int voice, int pitch, int distortion, int volume)
{
    (void)distortion;                   /* the PC speaker can't do noise */
    voice_hz[voice & 3] = volume ? POKEY_HZ / (2u * (uint32_t)(pitch + 1)) : 0;
    uint32_t flags = irq_save();
    if (!effect_active)
        speaker(wanted_hz());
    irq_restore(flags);
}

void sound_off(void)
{
    for (int v = 0; v < 4; v++)
        voice_hz[v] = 0;
    uint32_t flags = irq_save();
    if (!effect_active)
        speaker(0);
    irq_restore(flags);
}

static void effect(uint32_t hz, uint32_t ms)
{
    uint32_t flags = irq_save();
    effect_active = 1;
    effect_end = timer_ticks() + ms;
    speaker(hz);
    irq_restore(flags);
}

void sound_click(void) { effect(1500, 2); }
void sound_bell(void)  { effect(880, 150); }

void sound_tick(uint32_t now)
{
    if (effect_active && (int32_t)(now - effect_end) >= 0) {
        effect_active = 0;
        speaker(wanted_hz());           /* back to whatever SOUND was playing */
    }
}
