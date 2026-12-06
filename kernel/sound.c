/* sound.c - see sound.h. */
#include "sound.h"
#include "arch.h"
#include "io.h"
#include "machine.h"
#include "pokeysnd.h"

#define PIT_HZ    1193182u

static uint8_t audf[4], audc[4], audctl;
static volatile int effect_active;
static volatile uint32_t effect_end;
static uint32_t noise = 1;

/* ---- sampled output ---------------------------------------------------- */

#define PACE       ((int32_t)(312u * 114u * 50u * 1024u / POKEYSND_RATE16)) /* 50 frames/s */
#define QUEUE      900          /* samples we would like to have waiting: 20 ms */
#define QUEUE_MAX  2200         /* 50 ms: more would be an audible delay */
#define QUEUE_FILL 480          /* after a dry spell start with 11 ms */
#define LONG_TIME  88672u       /* cycles, 50 ms: the machine has not been running */
#define TREND      (0x80000 * 400)      /* 1% of the pace */
#define IDLE       4410         /* samples, 100 ms: ... nor for the card */

static int pcm;
static uint32_t slip;           /* the sound's time minus the machine's */
static int idle = IDLE;         /* samples played since the machine last ran */
static int32_t average = QUEUE * 256;   /* length of the queue */
static int32_t trend;           /* what the difference in speed seems to be */

void sound_use_pcm(void) { pcm = 1; }

/* "Now" in the sound's time. Runs with interrupts off, as everything below:
 * the timer interrupt makes samples too. */
static uint32_t sound_now(void)
{
    uint32_t t = mach_clock + slip, gap = t - pokeysnd_now();
    if (gap < LONG_TIME && pokeysnd_ready() < QUEUE_MAX)
        return t;
    slip -= gap;                /* leave that time out */
    return pokeysnd_now();
}

/* POKEY plays on by itself for n samples. */
static void play_on(int n)
{
    n += pokeysnd_ready();
    while (pokeysnd_ready() < n)
        pokeysnd_run(pokeysnd_now() + 64);
    uint32_t ahead = pokeysnd_now() - (mach_clock + slip);
    if ((int32_t)ahead > 0)
        slip += ahead;
}

void sound_line(void)
{
    if (!pcm)
        return;
    uint32_t flags = irq_save();
    if (!pokeysnd_ready())
        play_on(QUEUE_FILL);
    idle = 0;
    pokeysnd_run(sound_now());
    irq_restore(flags);
}

/* Keep the queue at its length: in the short run by the difference, in the
 * long run by the sum of all differences, which finds the right pace. */
static void set_pace(int n)             /* n samples have gone by */
{
    int32_t off = 0;
    if (idle < IDLE) {
        idle += n;
        n = n < 1024 ? n : 1024;
        average += (pokeysnd_ready() * 256 - average) * n / 8192;
        off = average / 256 - QUEUE;
        if (off > -500 && off < 500)
            trend += off * n;
        off = off > 500 ? 500 : off < -500 ? -500 : off;
        trend = trend > TREND ? TREND : trend < -TREND ? -TREND : trend;
    } else
        average = QUEUE * 256;          /* nobody to keep pace with */
    int32_t change = PACE * off / 50000 + trend / 0x80000;
    change = change > PACE / 100 ? PACE / 100 : change < -PACE / 100 ? -PACE / 100 : change;
    pokeysnd_pace((uint32_t)(PACE + change));
}

void sound_pull16(int16_t *o, int n)
{
    set_pace(n);
    while (n > 0) {
        int have = pokeysnd_ready();
        if (!have) {
            play_on(n < 1024 ? n : 1024);
            continue;
        }
        have = have < n ? have : n;
        pokeysnd_take(o, have);
        o += have;
        n -= have;
    }
}

void sound_pull(uint8_t *o, int n)
{
    int16_t buf[128];
    while (n > 0) {
        int k = n < 64 ? n : 64;
        sound_pull16(buf, 2 * k);
        for (int i = 0; i < k; i++)
            *o++ = (uint8_t)(128 + ((buf[2 * i] + buf[2 * i + 1] + 256) >> 9));
        n -= k;
    }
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

static uint32_t gcd(uint32_t a, uint32_t b)
{
    while (b) {
        uint32_t r = a % b;
        a = b;
        b = r;
    }
    return a;
}

/* What does channel i sound like? Its pitch in Hz, 0 = nothing one could
 * hear. *pure = 0 for noise. */
static uint32_t pitch(int i, int *pure)
{
    static const uint8_t fast[4] = { 0x40, 0, 0x20, 0 }, join[4] = { 0x10, 0x10, 0x08, 0x08 };
    uint8_t c = audc[i];
    uint32_t n = audf[i], step = audctl & 1 ? 114 : 28, period;
    *pure = 1;
    if (!(c & 15) || (c & 0x10))
        return 0;
    if (audctl & join[i]) {
        if (!(i & 1))                       /* only the low half of a pair */
            return 0;
        n = n << 8 | audf[i - 1];
        period = audctl & fast[i - 1] ? n + 7 : (n + 1) * step;
    } else
        period = audctl & fast[i] ? n + 4 : (n + 1) * step;
    uint32_t hz = POKEYSND_CLOCK / period;
    switch (c >> 5) {
    case 5: case 7:                         /* it toggles with every underflow */
        return hz / 2;
    case 1: case 3: {                       /* the 5-bit counter repeats after 31 */
        uint32_t len = 31 / gcd(period % 31, 31);
        return hz / (len == 1 ? 2 : 2 * len);
    }
    case 6: case 2: {                       /* the 4-bit counter after 15 */
        uint32_t len = 15 / gcd(period % 15, 15);
        return len == 1 ? 0 : hz / len;
    }
    default:
        *pure = 0;
        return hz / 2;
    }
}

/* The voice to play: the loudest, a tone rather than noise, and of equals
 * the highest, which usually has the tune. */
static uint32_t current_voice(int *pure)
{
    uint32_t best = 0, hz = 0;
    for (int i = 0; i < 4; i++) {
        int p;
        uint32_t f = pitch(i, &p);
        if (f < 20 || f > 10000)
            continue;
        uint32_t score = (uint32_t)(audc[i] & 15) << 17 | (uint32_t)p << 16 | f;
        if (score > best) {
            best = score;
            hz = f;
            *pure = p;
        }
    }
    return hz;
}

static void update(void)
{
    if (pcm || effect_active)
        return;
    int pure = 1;
    speaker(current_voice(&pure));
}

/* ---- the registers -------------------------------------------------------- */

void sound_poke(int reg, uint8_t v)
{
    if (reg == 8)
        audctl = v;
    else if (reg < 8 && (reg & 1))
        audc[reg >> 1] = v;
    else if (reg < 8)
        audf[reg >> 1] = v;
    uint32_t flags = irq_save();
    if (pcm)
        pokeysnd_write(reg, v, sound_now());
    else if (reg <= 8)
        update();
    irq_restore(flags);
}

void sound_reset(void)
{
    uint32_t flags = irq_save();
    effect_active = 0;
    if (pcm)
        pokeysnd_beep(1, 0);
    for (int r = 0; r < 9; r++)
        sound_poke(r, 0);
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

void sound_console(int level)
{
    static int last;
    static uint32_t since;
    if (level == last)
        return;
    last = level;
    if (pcm) {
        sound_poke(SND_SPEAKER, (uint8_t)level);
        return;
    }
    uint32_t half = mach_clock - since;     /* on the PC speaker: the tone it makes */
    since = mach_clock;
    if (half > 40 && half < POKEYSND_CLOCK / 40)
        effect(POKEYSND_CLOCK / 2 / half, 20);
}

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
