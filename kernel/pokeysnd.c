/* pokeysnd.c - POKEY sound synthesis (see pokeysnd.h). */
#include "pokeysnd.h"
#include "pokeypoly.h"
#include "pokeytim.h"
#include "lib.h"

static struct pokeytim tim;
static struct poly poly;
static uint8_t audc[4];
static uint8_t out;                     /* the flip-flops, bit i = channel i + 1 */
static uint8_t hp;                      /* the filters' flip-flops (channels 1, 2) */
static uint8_t only;                    /* channels in volume-only mode */
static uint32_t poly_zero;              /* a cycle where the 4- and 5-bit counters begin */
static uint32_t pos;                    /* drawn up to this cycle */
static int ready;

static int after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

/* ---- from levels to samples ------------------------------------------------- */

#define FULL 30000                      /* four channels at volume 15 */
#define SPEAKER 6000

/* A 64-tap low-pass at 20 kHz (windowed sinc), one half: it is symmetric. */
static const int16_t fir[32] = {
    -5, 5, 21, 33, 29, 2, -44, -84, -89, -40, 57, 158, 202, 140, -28, -238,
    -379, -344, -96, 288, 629, 716, 415, -235, -987, -1452, -1240, -142, 1749, 4020, 6059, 7264,
};

static int level;                       /* what POKEY puts out now, 0..FULL */
static uint32_t pace;                   /* units (1/4096 cycle) per short sample */
static uint32_t step, recip;            /* ... of the current one; 2^32 / step */
static uint32_t room, acc;              /* the current one: units to go, sum so far */
static int32_t delay[512];              /* short samples, the last 64 up to delay_n */
static unsigned delay_n = 64, quarter, quiet;
static int32_t cap1, cap2;              /* charge of the amplifiers' capacitors */
static int extra;                       /* speaker or beep: other sources than POKEY */
static int speaker;
static unsigned beep_step, beep_left, beep_phase;

static int16_t fifo[POKEYSND_FIFO];
static uint32_t fifo_rd, fifo_wr;

static void put(int32_t x)
{
    if (fifo_wr - fifo_rd < POKEYSND_FIFO)
        fifo[fifo_wr++ % POKEYSND_FIFO] = (int16_t)x;
}

static int32_t sample(void)             /* the delay line -> one output sample */
{
    const int32_t *a = &delay[delay_n - 64], *b = &delay[delay_n - 1];
    int32_t sum = 0;
    if (quiet < 64)
        for (int i = 0; i < 32; i++)
            sum += fir[i] * (*a++ + *b--);
    sum = (sum + 0x4000) >> 15;
    /* the second amplifier: 25 ms, and it clips, below sooner than above */
    int32_t d = sum * 4096 - cap2;
    cap2 += (d >> 10) - (d >> 14);
    sum -= (cap2 + 2048) >> 12;
    if (sum > FULL * 65 / 100)
        sum = FULL * 65 / 100;
    if (sum < -FULL / 2)
        sum = -FULL / 2;
    put(sum * 13 / 8);
    return sum;
}

static void short_sample(int32_t x)
{
    /* the first amplifier's coupling capacitor: 2.6 ms */
    int32_t d = x * 4096 - cap1, to = (d >> 9) + (d >> 12);
    cap1 += to;
    x -= (cap1 + 2048) >> 12;
    if (extra) {
        x += speaker;
        if (beep_left) {
            beep_left--;
            beep_phase += beep_step;
            x += beep_phase & 0x8000 ? SPEAKER : 0;
        }
    }
    if (delay_n == sizeof delay / sizeof delay[0]) {
        memcpy(delay, delay + delay_n - 63, 63 * sizeof delay[0]);
        delay_n = 63;
    }
    delay[delay_n++] = x;
    quiet = x || to ? 0 : quiet + 1;
    if (++quarter == 4) {
        quarter = 0;
        if (sample())
            quiet = quiet < 64 ? quiet : 63;
    }
}

/* the output keeps its level until cycle t */
static void draw(uint32_t t)
{
    while (pos != t) {
        uint32_t n = t - pos < 0x8000 ? t - pos : 0x8000, units = n << 12;
        pos += n;
        while (units >= room) {
            uint32_t sum = acc + (uint32_t)level * room;
            short_sample((int32_t)((uint64_t)sum * recip >> 32));
            units -= room;
            acc = 0;
            if (step != pace) {
                step = pace;
                recip = 0xFFFFFFFFu / step + 1;
            }
            room = step;
            if (quiet > 64 && !quarter && !extra)   /* nothing moves: no need to add it up */
                for (; units >= 4 * step; units -= 4 * step)
                    put(0);
        }
        acc += (uint32_t)level * units;
        room -= units;
    }
}

void pokeysnd_pace(uint32_t p)          /* per sample / 1024 = per quarter / 4096 */
{
    pace = p;
}

int pokeysnd_ready(void) { return (int)(fifo_wr - fifo_rd); }

void pokeysnd_take(int16_t *o, int n)
{
    while (n-- > 0)
        *o++ = fifo[fifo_rd++ % POKEYSND_FIFO];
}

/* ---- the mixer -------------------------------------------------------------- */

/* The volume bits of a channel are worth 12, 26, 56 and 112 (10 mV): not
 * quite 1:2:4:8. Four channels make up to 824. The sum is linear up to
 * 14% of that, then the output stage compresses it more and more. */
#define VOLTS 824
static int16_t curve[VOLTS + 1];
static int16_t mix[16];                 /* the level, by which channels are on */

static void make_curve(void)            /* in 1/2^24ths */
{
    uint64_t y = 0;
    uint32_t d = (uint32_t)((uint64_t)FULL * 2171 * (1u << 24) / (1000u * VOLTS));
    for (int s = 0; s <= VOLTS; s++) {
        curve[s] = (int16_t)(y >> 24);
        y += d;
        if (s >= VOLTS * 14 / 100)
            d = (uint32_t)((uint64_t)d * 4280137790u >> 32);    /* x exp(-2.85 / 824) */
    }
}

static void set_level(void)
{
    level = mix[(out ^ hp) | only];
}

static void set_mix(void)
{
    uint16_t v[4];
    for (int i = 0; i < 4; i++) {
        int c = audc[i];
        v[i] = (uint16_t)((c & 1) * 12 + (c >> 1 & 1) * 26 + (c >> 2 & 1) * 56 + (c >> 3 & 1) * 112);
    }
    for (int on = 0; on < 16; on++)
        mix[on] = curve[(on & 1 ? v[0] : 0) + (on & 2 ? v[1] : 0)
                        + (on & 4 ? v[2] : 0) + (on & 8 ? v[3] : 0)];
}

/* Which timers have to be followed step by step? Those of channels that
 * can be heard, and of those a filter connects. */
static void set_listen(void)
{
    uint8_t heard = 0;
    for (int i = 0; i < 4; i++)
        if ((audc[i] & 15) && !(audc[i] & 0x10))
            heard |= (uint8_t)(1 << i);
    if (tim.audctl & 4)
        heard |= 1 | 4;
    if (tim.audctl & 2)
        heard |= 2 | 8;
    ptim_listen(&tim, heard, pos);
}

/* ---- the channels ------------------------------------------------------------ */

static const uint8_t poly4[15] = { 0,0,0,0,1,1,1,0,1,1,0,0,1,0,1 };
static const uint8_t poly5[31] = { 0,0,0,0,0,1,1,1,0,0,1,0,0,0,1,0,1,0,1,1,1,1,0,1,1,0,1,0,0,1,1 };

static uint8_t latch_due;               /* a filter takes its channel's bit ... */
static uint32_t latch_at[2];            /* ... after this cycle */

static void filter_latch(uint32_t now)
{
    int first = after(latch_at[0], latch_at[1]);    /* in the order they happen */
    for (int k = 0; k < 2; k++) {
        int i = first ^ k;
        if ((latch_due >> i & 1) && after(now, latch_at[i])) {
            draw(latch_at[i] + 1);
            latch_due &= (uint8_t)~(1 << i);
            hp = (uint8_t)((hp & ~(1 << i)) | (out & 1 << i));
            set_level();
        }
    }
}

/* Timer i underflowed in cycle t: clock the channel's flip-flop. (The
 * output follows three cycles later, for all channels and always; so we
 * simply live three cycles ahead.) */
static void channel_tick(int i, uint32_t t, uint32_t n)
{
    uint8_t c = audc[i], bit = (uint8_t)(1 << i), was = out;
    if (!(tim.listen & bit)) {          /* silent, and maybe out of turn */
        if ((c & 0xA0) == 0xA0 && (n & 1))
            out ^= bit;
        return;
    }
    if (latch_due)
        filter_latch(t);
    if (i >= 2 && (tim.audctl & (i == 2 ? 4 : 2))) {
        latch_due |= (uint8_t)(1 << (i - 2));
        latch_at[i - 2] = t + 1;
    }
    /* each channel gets the noise one cycle later than the one before it */
    uint32_t phase = (t - poly_zero - (uint32_t)i);
    int init = !(tim.skctl & 3);
    if (!(c & 0x80) && !init && poly5[phase % 31])
        return;
    if (c & 0x20)
        out ^= bit;
    else {
        int one;
        if (c & 0x40)
            one = !init && poly4[phase % 15];
        else {
            poly_run(&poly, t, init, tim.audctl & 0x80);
            one = !(poly.v >> (8 - i) & 1);
        }
        out = (uint8_t)(one ? out | bit : out & ~bit);
    }
    if (out != was) {
        draw(t);
        set_level();
    }
}

/* ---- the outside ------------------------------------------------------------- */

#define AGE 0x10000000u

void pokeysnd_reset(void)
{
    if (!ready) {
        make_curve();
        if (!pace)
            pace = POKEYSND_PACE;
        room = step = pace;
        recip = 0xFFFFFFFFu / step + 1;
        tim.tick = channel_tick;
        ready = 1;
    }
    ptim_reset(&tim, pos);
    ptim_write(&tim, 15, 3, pos);
    poly.v = POLY_INIT;
    poly.t = poly_zero = pos;
    memset(audc, 0, sizeof audc);
    out = 0x0F;
    hp = 3;
    only = latch_due = 0;
    tim.mark = 1;
    speaker = extra = 0;
    beep_left = 0;
    quiet = 0;
    set_mix();
    set_level();
    set_listen();
}

void pokeysnd_run(uint32_t when)
{
    if (!ready)
        pokeysnd_reset();
    if (!after(when, pos))
        return;
    ptim_follow(&tim, when);
    if (latch_due)
        filter_latch(when);
    draw(when);
    if (pos - poly_zero > AGE) {
        poly_zero += AGE / (15 * 31) * (15 * 31);
        ptim_run(&tim, pos);
    }
    if (pos - poly.t > AGE)
        poly_run(&poly, pos, !(tim.skctl & 3), tim.audctl & 0x80);
}

uint32_t pokeysnd_now(void) { return pos; }

void pokeysnd_write(int reg, uint8_t v, uint32_t when)
{
    int i = reg >> 1;
    /* a volume takes effect at once, but we are three cycles ahead */
    pokeysnd_run((reg < 8 && (reg & 1)) || reg == SND_SPEAKER ? when - 3 : when);
    switch (reg) {
    case 0: case 2: case 4: case 6:
        ptim_write(&tim, reg, v, pos);
        break;
    case 1: case 3: case 5: case 7:
        if (audc[i] == v)
            return;
        if (((audc[i] ^ v) & 0xF0) || !(audc[i] & 15) != !(v & 15))
            ptim_run(&tim, pos);            /* what it did while nobody listened */
        audc[i] = v;
        only = (uint8_t)((only & ~(1 << i)) | (v >> 4 & 1) << i);
        set_mix();
        set_listen();
        break;
    case 8:
        poly_run(&poly, pos, !(tim.skctl & 3), tim.audctl & 0x80);
        ptim_write(&tim, 8, v, pos);
        for (int k = 0; k < 2; k++)
            if (!(v & (k ? 2 : 4))) {       /* filter off: its flip-flop is 1 */
                hp |= (uint8_t)(1 << k);
                latch_due &= (uint8_t)~(1 << k);
            }
        set_listen();
        break;
    case SND_STIMER:
        ptim_write(&tim, 9, 0, pos);
        out = 0x0F;
        break;
    case SND_SKCTL:
        poly_run(&poly, pos, !(tim.skctl & 3), tim.audctl & 0x80);
        if (!(tim.skctl & 3) && (v & 3))
            poly_zero = pos;
        ptim_write(&tim, 15, v, pos);
        break;
    case SND_MARK:
        tim.mark = v;
        break;
    case SND_HOLD:
        ptim_hold(&tim, v, pos);
        break;
    case SND_SPEAKER:
        speaker = v ? SPEAKER : 0;
        extra = speaker || beep_left;
        quiet = 0;
        break;
    }
    set_level();
}

void pokeysnd_beep(unsigned hz, unsigned ms)
{
    beep_step = hz * 65536u / (4 * POKEYSND_RATE16);    /* 1/65536ths of a wave */
    beep_left = 4 * POKEYSND_RATE16 / 1000 * ms;
    beep_phase = 0;
    extra = speaker || beep_left;
    quiet = 0;
}
