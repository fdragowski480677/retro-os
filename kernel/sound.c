#include "sound.h"
#include "arch.h"
#include "io.h"
#include "pokeysnd.h"

#define PIT_HZ    1193182u
#define POKEY_64K 63337u        /* PAL: 1.773447 MHz / 28 */
#define POKEY_15K 15557u        /* PAL: 1.773447 MHz / 114 */

static uint8_t audf[4], audc[4], audctl;
static volatile int effect_active;
static volatile uint32_t effect_end;
static uint32_t noise = 1;

/* ---- sampled output ---------------------------------------------------- */

#define FIFO     4096u          /* a power of two */
#define FIFO_MAX 1764u          /* 80 ms: more would be an audible delay */
#define FRAME_LINES   312
#define FRAME_SAMPLES (POKEYSND_RATE / 50)

static int pcm;
static uint8_t fifo[FIFO];
static uint32_t fifo_rd, fifo_wr, line_acc;

void sound_use_pcm(void) { pcm = 1; }

void sound_line(void)
{
    if (!pcm)
        return;
    line_acc += FRAME_SAMPLES;
    uint32_t n = line_acc / FRAME_LINES;
    line_acc %= FRAME_LINES;
    uint32_t flags = irq_save();        /* the timer IRQ renders too */
    while (n-- && fifo_wr - fifo_rd < FIFO_MAX)
        pokeysnd_render(&fifo[fifo_wr++ % FIFO], 1);
    irq_restore(flags);
}

void sound_pull(uint8_t *out, int n)
{
    while (n > 0 && fifo_rd != fifo_wr) {
        *out++ = fifo[fifo_rd++ % FIFO];
        n--;
    }
    if (n > 0)
        pokeysnd_render(out, n);
}

/* ---- the PC speaker ---------------------------------------------------- */

static void speaker(uint32_t hz)
{
    if (hz < 20 || hz > 20000) {
        outb(0x61, inb(0x61) & 0xFC);
        return;
    }
    uint32_t div = PIT_HZ / hz;
    outb(0x43, 0xB6);
    outb(0x42, div & 0xFF);
    outb(0x42, (div >> 8) & 0xFF);
    outb(0x61, inb(0x61) | 3);
}

/* The loudest channel wins. Returns its frequency; *pure = 0 for noise. */
static uint32_t current_voice(int *pure)
{
    int best = -1, vol = 0;
    for (int ch = 0; ch < 4; ch++)
        if ((audc[ch] & 15) > vol && !(audc[ch] & 0x10)) {
            vol = audc[ch] & 15;
            best = ch;
        }
    if (best < 0)
        return 0;
    uint32_t base = (audctl & 1) ? POKEY_15K : POKEY_64K;
    int dist = audc[best] >> 5;
    *pure = dist == 5 || dist == 7;
    return base / (2u * (audf[best] + 1u));
}

static void update(void)
{
    if (pcm || effect_active)
        return;
    int pure = 1;
    speaker(current_voice(&pure));
}

void sound_reset(void)
{
    for (int i = 0; i < 4; i++)
        audf[i] = audc[i] = 0;
    audctl = 0;
    uint32_t flags = irq_save();
    effect_active = 0;
    speaker(0);
    if (pcm) {
        pokeysnd_reset();
        fifo_rd = fifo_wr;
    }
    irq_restore(flags);
}

void sound_poke(int reg, uint8_t v)
{
    if (reg == 8)
        audctl = v;
    else if (reg & 1)
        audc[reg >> 1] = v;
    else
        audf[reg >> 1] = v;
    uint32_t flags = irq_save();
    if (pcm)
        pokeysnd_write(reg, v);
    update();
    irq_restore(flags);
}

static void effect(uint32_t hz, uint32_t ms)
{
    uint32_t flags = irq_save();
    if (pcm) {
        pokeysnd_beep(hz, ms);
    } else {
        effect_active = 1;
        effect_end = timer_ticks() + ms;
        speaker(hz);
    }
    irq_restore(flags);
}

void sound_click(void) { effect(1800, 3); }
void sound_bell(void)  { effect(800, 120); }

void sound_tick(uint32_t now)
{
    if (pcm)
        return;
    if (effect_active) {
        if ((int32_t)(now - effect_end) < 0)
            return;
        effect_active = 0;
    }
    int pure = 1;
    uint32_t hz = current_voice(&pure);
    if (hz && !pure) {                      /* noise: jitter the pitch */
        noise ^= noise << 13;
        noise ^= noise >> 17;
        noise ^= noise << 5;
        hz = hz / 2 + noise % (hz + 1);
    }
    if (!pure || now % 50 == 0)
        speaker(hz);
}
