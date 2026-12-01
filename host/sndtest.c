/* sndtest.c - checks the POKEY sound: the synthesis (kernel/pokeysnd.c) by
 * itself and against a slow, obvious model of the chip, and the queue
 * between the machine and the sound card (kernel/sound.c). */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "arch.h"
#include "io.h"
#include "machine.h"
#include "sound.h"
#include "../kernel/pokeysnd.c"         /* to see its insides */

#define RATE POKEYSND_RATE16
#define CLOCK ((double)POKEYSND_CLOCK)

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the machine around it ------------------------------------------------ */

uint32_t mach_clock;
static uint32_t ms;
static int pit_div, pit_byte, port61;

uint32_t timer_ticks(void) { return ms; }
uint8_t inb(uint16_t port) { return port == 0x61 ? (uint8_t)port61 : 0; }
void outb(uint16_t port, uint8_t v)
{
    if (port == 0x61) port61 = v;
    if (port == 0x43) pit_byte = 0;
    if (port == 0x42) {
        pit_div = pit_byte ? (pit_div & 0xFF) | v << 8 : v;
        pit_byte = !pit_byte;
    }
}

/* ---- rendering ------------------------------------------------------------- */

static int16_t buf[RATE * 2];
static int len;
static uint32_t now;

static void wr(int reg, int v) { pokeysnd_write(reg, (uint8_t)v, now); }

static void set(int audctl, int ch, int f, int c)
{
    wr(8, audctl);
    wr(ch * 2, f);
    wr(ch * 2 + 1, c);
}

static void render(int n)                   /* the next n samples -> buf */
{
    len = 0;
    while (len < n) {
        now += 200;
        pokeysnd_run(now);
        int k = pokeysnd_ready();
        k = k < n - len ? k : n - len;
        pokeysnd_take(buf + len, k);
        len += k;
    }
}

static void fresh(void)
{
    pokeysnd_reset();
    now = pokeysnd_now();
    render(RATE / 2);                       /* let the filters settle */
}

/* the next sample starts here; nothing is waiting */
static void align(void)
{
    room = step;
    quarter = 0;
    acc = 0;
    pokeysnd_take(buf, pokeysnd_ready());
    pokeysnd_reset();
    now = pokeysnd_now();
}

static int peak(void)                       /* largest minus smallest sample */
{
    int lo = 32767, hi = -32768;
    for (int i = 0; i < len; i++) {
        if (buf[i] < lo) lo = buf[i];
        if (buf[i] > hi) hi = buf[i];
    }
    return hi - lo;
}

/* the rising edges: how many a second (exactly), and the share of time high */
static double duty;
static double hz(void)
{
    double first = -1, last = -1, up_at = -1, high = 0, total = 0;
    int n = 0, up = buf[0] > 0, lim = peak() / 10;
    if (lim < 100)
        return 0;
    for (int i = 1; i < len; i++) {
        if (!up && buf[i] > lim) {
            int k = i;
            while (k > 1 && buf[k - 1] > 0) k--;
            last = k - 1 + (double)-buf[k - 1] / (buf[k] - buf[k - 1]);
            if (first < 0) first = last; else n++;
            up_at = last;
            up = 1;
        } else if (up && buf[i] < -lim) {
            int k = i;
            while (k > 1 && buf[k - 1] < 0) k--;
            if (up_at >= 0) {
                high += k - 1 + (double)buf[k - 1] / (buf[k - 1] - buf[k]) - up_at;
                total++;
            }
            up = 0;
        }
    }
    if (!n)
        return 0;
    double period = (last - first) / n;
    duty = total ? high / total / period : 0;
    return RATE / period;
}

static double loud(void)                    /* RMS */
{
    double s = 0;
    for (int i = 0; i < len; i++)
        s += (double)buf[i] * buf[i];
    return sqrt(s / len);
}

static double repeats(double lag)           /* correlation with itself, lag samples later */
{
    double a = 0, b = 0;
    int l = (int)(lag + 0.5);
    for (int i = 0; i + l < len; i++) {
        a += (double)buf[i] * buf[i + l];
        b += (double)buf[i] * buf[i];
    }
    return b ? a / b : 1;
}

/* ---- tones ------------------------------------------------------------------ */

static void tone(int ctl, int ch, int f, int f2, double period)
{
    fresh();
    if (f2 >= 0) {
        set(ctl, ch - 1, f2, 0);
        set(ctl, ch, f, 0xAF);
    } else
        set(ctl, ch, f, 0xAF);
    render(RATE);
    render(RATE);
    double want = CLOCK / period / 2, got = hz();
    expect(fabs(got / want - 1) < 0.0005, "AUDCTL %02X channel %d AUDF %d: %.2f Hz, expected %.2f",
           ctl, ch + 1, f, got, want);
    if (want > 40 && want < 2000)
        expect(fabs(duty - 0.5) < 0.01, "channel %d AUDF %d: duty cycle %.3f", ch + 1, f, duty);
}

static void test_tones(void)
{
    fresh();
    expect(peak() == 0, "silence after reset: %d", peak());
    for (int ch = 0; ch < 4; ch++) {
        tone(0, ch, 121, -1, 122 * 28);         /* middle C */
        tone(0, ch, 10, -1, 11 * 28);
        tone(0, ch, 255, -1, 256 * 28);
    }
    tone(1, 0, 25, -1, 26 * 114);
    tone(1, 3, 0, -1, 114);
    tone(0x40, 0, 255, -1, 259);
    tone(0x20, 2, 100, -1, 104);
    tone(0x10, 1, 2, 88, 601 * 28);             /* joined */
    tone(0x50, 1, 8, 0xFF, 0x8FF + 7);
    tone(0x78, 3, 0x0F, 0xFF, 0xFFF + 7);
    tone(0x08, 3, 1, 0, 257 * 28);

    fresh();
    set(0, 0, 100, 0xA4); render(RATE);
    int quiet = peak();
    set(0, 0, 100, 0xAC); render(RATE);
    expect(peak() > quiet * 2 && quiet > 1000, "volume 4: %d, 12: %d", quiet, peak());
    set(0, 0, 100, 0xA0); render(RATE / 2); render(RATE);
    expect(peak() == 0, "volume 0 is silent: %d", peak());

    /* channels 1 and 2 in step add up, 1 and 3 cancel; not volume-only ones */
    fresh();
    set(0, 0, 50, 0xA8); set(0, 1, 50, 0xA0); wr(SND_STIMER, 0); render(RATE);
    double one = loud();
    set(0, 1, 50, 0xA8); render(RATE); render(RATE);
    double two = loud();
    set(0, 1, 50, 0xA0); set(0, 2, 50, 0xA8); wr(SND_STIMER, 0); render(RATE); render(RATE);
    expect(two > 1.4 * one, "channels 1+2: %.0f and %.0f", one, two);
    expect(loud() < 0.02 * one, "channels 1+3 do not cancel: %.0f", loud());

    /* a change of AUDF takes effect when the period ends: no broken waves */
    fresh();
    set(0, 0, 200, 0xAF);
    render(RATE / 2);
    int mean = 0, n = 0, start = 0;
    for (int k = 0; k < 200; k++) {
        wr(0, k & 1 ? 100 : 200);
        render(97 + k);
        for (int i = 1; i < len; i++)
            start += (buf[i - 1] < 0) != (buf[i] < 0);
        mean += len, n++;
    }
    expect(start > 0 && mean / start > 101 * 28 / 41, "half waves of %d samples", mean / start);
    (void)n;
}

/* ---- noise -------------------------------------------------------------------- */

static void test_noise(void)
{
    fresh();
    set(0, 0, 100, 0x8F); render(RATE);
    expect(loud() > 2000, "17-bit noise: %.0f", loud());
    expect(fabs(repeats(RATE / 10.0)) < 0.2, "17-bit noise repeats: %.2f", repeats(RATE / 10.0));
    wr(8, 0x80); render(RATE);              /* 9 bits: 511 underflows */
    double per = 101 * 28 * 511 / CLOCK * RATE;
    expect(repeats(per) > 0.9, "9-bit noise: %.2f after %.0f samples", repeats(per), per);
    expect(fabs(repeats(per / 2)) < 0.3, "9-bit noise repeats too early");
    fresh();
    set(0, 0, 100, 0xCF); render(RATE);     /* 4 bits: 15 underflows */
    per = 101 * 28 * 15 / CLOCK * RATE;
    expect(loud() > 2000 && repeats(per) > 0.9, "4-bit noise: %.2f", repeats(per));
    expect(repeats(per / 3) < 0.7 && repeats(per / 5) < 0.7, "4-bit noise has the full period");
    set(0, 0, 14, 0xCF); render(RATE); render(RATE);
    expect(loud() < 2, "a period of 15 x n cycles always sees the same bit: %.1f", loud());
    fresh();
    set(0, 0, 100, 0x2F); render(RATE);     /* 5 bits: 31 underflows, 62 for both halves */
    per = 101 * 28 * 31 / CLOCK * RATE;
    double alike = repeats(per), opposite = repeats(per * 2);
    expect(loud() > 2000 && opposite > 0.9 && fabs(alike) > 0.8, "5-bit gated tone: %.2f %.2f", alike, opposite);
    fresh();
    set(0, 0, 30, 0xAF); set(0, 1, 30, 0x8F); wr(1, 0xA0); render(RATE);
    expect(loud() > 1000, "noise on channel 2");
    /* two channels never get the same noise in the same cycle */
    fresh();
    set(0, 0, 60, 0x88); set(0, 1, 60, 0x88); wr(SND_STIMER, 0); render(RATE);
    double both = loud();
    wr(3, 0x80); render(RATE);
    expect(both < 1.8 * loud(), "the channels' noises are the same: %.0f %.0f", both, loud());
}

/* ---- filters -------------------------------------------------------------------- */

static void test_filters(void)
{
    fresh();
    set(0, 0, 250, 0xAF); render(RATE);
    double plain = loud();
    set(4, 0, 250, 0xAF); set(4, 2, 2, 0xA0); render(RATE); render(RATE);
    expect(loud() < plain / 4, "a low tone through a high filter: %.0f of %.0f", loud(), plain);
    fresh();
    set(4, 0, 30, 0xAF); set(4, 2, 200, 0xA0); render(RATE);
    double f = loud();
    expect(f > plain / 4, "a high tone through a low filter: %.0f", f);
    wr(5, 0x00); render(RATE);
    expect(fabs(loud() / f - 1) < 0.05, "the filter's clock ignores channel 3's distortion");
    fresh();
    set(2, 1, 250, 0xAF); set(2, 3, 2, 0xA0); render(RATE); render(RATE);
    expect(loud() < plain / 4, "channel 2 through channel 4: %.0f", loud());
    /* two ultrasonic timers, 63 and 64 cycles, beat: a sawtooth at the difference */
    fresh();
    set(0x64, 0, 0x3B, 0xAF); set(0x64, 2, 0x3C, 0xA0); render(RATE); render(RATE);
    double want = CLOCK / 63 - CLOCK / 64, got = hz();
    expect(fabs(got - want) < 0.5, "sawtooth: %.2f Hz, expected %.2f", got, want);
    int jumps = 0;
    for (int i = 2; i < len; i++)
        jumps += abs(buf[i] - buf[i - 2]) > peak() / 3;
    expect(jumps > 400 && jumps < 2500, "sawtooth: %d steep places a second", jumps);
}

/* ---- volume only ------------------------------------------------------------------ */

/* where (in samples) the output crosses half way between before and after */
static double step_at(void)
{
    int base = buf[0];
    int top = base;
    for (int i = 0; i < 60; i++)
        if (buf[i] > top) top = buf[i];
    for (int i = 1; i < 60; i++)
        if (buf[i] - base > (top - base) / 2)
            return i - 1 + ((top - base) / 2.0 - (buf[i - 1] - base)) / (buf[i] - buf[i - 1]);
    return -1;
}

static void test_volume_only(void)
{
    fresh();
    wr(1, 0x10); render(1000);
    expect(peak() == 0, "volume only, 0");
    wr(1, 0x1F); render(40);
    expect(peak() > 10000, "volume only steps the level: %d", peak());

    /* a write lands on its cycle: 10 cycles are a quarter of a sample */
    double first = 0, cycles = CLOCK / RATE;
    for (int d = 0; d <= 120; d += 10) {
        fresh();
        wr(1, 0x10);
        align();
        pokeysnd_write(1, 0x1C, now + 800 + (uint32_t)d);
        now += 800 + 120;
        render(80);
        double at = step_at();
        if (!d)
            first = at;
        else
            expect(fabs(at - first - d / cycles) < 0.1, "step %d cycles later is at %.3f samples, expected %.3f",
                   d, at - first, d / cycles);
    }
    /* the line the CPU is on does not matter: a 4-bit sine wave, 63 cycles per step */
    fresh();
    set(0, 0, 0, 0x18);
    for (int i = 0; i < 60000; i++) {
        now += 63;
        wr(1, 0x10 | (int)(7.5 + 7.4 * sin(i * 63 * 2 * M_PI * 1000 / CLOCK)));
        while (pokeysnd_ready() && len < RATE)
            pokeysnd_take(buf + len, 1), len += 1;
        if (i == 20000)
            len = 0;
    }
    expect(fabs(hz() - 1000) < 1, "sampled sine: %.2f Hz", hz());
    expect(fabs(duty - 0.5) < 0.03, "sampled sine: duty cycle %.3f", duty);
}

/* ---- the mixer -------------------------------------------------------------------- */

static int levels(int a, int b, int c, int d)   /* of four volume-only channels */
{
    pokeysnd_reset();
    now = pokeysnd_now() + 10;
    wr(1, 0x10 | a); wr(3, 0x10 | b); wr(5, 0x10 | c); wr(7, 0x10 | d);
    return level;
}

static void test_mixer(void)
{
    int last = 0, sum[61];
    for (int v = 1; v <= 60; v++) {             /* 1 channel, then 2, 3, 4 */
        int c[4];
        for (int i = 0, l = v; i < 4; i++, l -= c[i - 1])
            c[i] = l > 15 ? 15 : l;
        sum[v] = levels(c[0], c[1], c[2], c[3]);
        expect(sum[v] > last, "volume sum %d is not louder than %d: %d %d", v, v - 1, sum[v], last);
        last = sum[v];
    }
    expect(abs(sum[60] - 30000) < 300, "full volume: %d", sum[60]);
    for (int a = 0; a < 16; a++)                /* the channels are equal */
        for (int b = 0; b < 16; b++)
            expect(levels(a, b, 3, 0) == levels(3, 0, b, a), "channels differ");
    /* the volume bits are not exact powers of two */
    expect(fabs((double)sum[2] / sum[1] - 26 / 12.0) < 0.02, "volume 2 is %.2f x volume 1", (double)sum[2] / sum[1]);
    expect(fabs((double)sum[4] / sum[1] - 56 / 12.0) < 0.02, "volume 4 is %.2f x volume 1", (double)sum[4] / sum[1]);
    expect(sum[4] - sum[3] > sum[3] - sum[2], "the gap between volumes 3 and 4");
    /* the output stage saturates: linear up to about 8, two channels are 1.5
     * times as loud as one, 16-60 is about twice the range of 0-15 */
    expect(abs(sum[8] - 2 * sum[4]) < 10, "linear at low volumes: %d %d", sum[4], sum[8]);
    expect(fabs((double)sum[30] / sum[15] - 1.5) < 0.06, "2 channels: %.2f times", (double)sum[30] / sum[15]);
    expect(fabs((double)sum[60] / sum[15] - 2) < 0.1, "4 channels: %.2f times", (double)sum[60] / sum[15]);
    /* the constant part goes away: 2.6 ms */
    fresh();
    wr(1, 0x1F);
    render(RATE / 5);
    expect(abs(buf[len - 1]) < 40, "the constant part is left: %d", buf[len - 1]);
    int at = 0;
    while (buf[at] < 12000) at++;
    expect(buf[at + 4 + RATE * 26 / 10000] < buf[at + 4] * 45 / 100 &&
           buf[at + 4 + RATE * 26 / 10000] > buf[at + 4] * 20 / 100, "decay in 2.6 ms: %d -> %d",
           buf[at + 4], buf[at + 4 + RATE * 26 / 10000]);
    /* never wraps around: everything at full volume, on and off */
    fresh();
    int lim = 0;
    for (int k = 0; k < 40; k++) {
        for (int c = 1; c < 8; c += 2)
            wr(c, k & 1 ? 0x10 : 0x1F);
        render(RATE / 40);
        lim = peak() > lim ? peak() : lim;
        for (int i = 1; i < len; i++)
            if (abs(buf[i] - buf[i - 1]) > 50000)
                expect(0, "wrapped around: %d %d", buf[i - 1], buf[i]);
    }
    expect(lim > 30000 && lim < 60000, "full volume: %d", lim);

    fresh();
    pokeysnd_beep(800, 100);
    render(RATE);
    int waves = 0;
    for (int i = 1; i < len; i++)
        waves += buf[i - 1] < 1000 && buf[i] >= 1000;
    expect(abs(waves - 80) <= 2, "the bell is 100 ms of 800 Hz: %d waves", waves);
    fresh();
    len = 0;
    for (int i = 0; i < 1500; i++) {            /* the console speaker, 500 Hz */
        now += 1773;
        wr(SND_SPEAKER, i & 1);
        if (i == 500)
            len = 0;                            /* settled */
        while (pokeysnd_ready() && len < RATE * 2)
            pokeysnd_take(buf + len, 1), len += 1;
    }
    expect(fabs(hz() - CLOCK / 1773 / 2) < 0.5, "console speaker: %.2f Hz", hz());
}

/* ---- against a slow model ------------------------------------------------------------ */

/* Every circuit in every cycle, with floating point; the timers are the
 * ones pokeytest.c has checked. */
static int model_ticks;
static void model_tick(int i, uint32_t c, uint32_t n) { (void)c; (void)n; model_ticks |= 1 << i; }

struct change { uint32_t when; int reg, v; };

static double model_level(const uint8_t *audc, int on)
{
    static const int w[4] = { 12, 26, 56, 112 };
    double x = 0;
    for (int i = 0; i < 4; i++)
        for (int b = 0; b < 4; b++)
            if ((on >> i & 1) && (audc[i] >> b & 1))
                x += w[b] / 824.0;
    double y = x <= 0.14 ? 2.171 * x : 2.171 * (0.14 + (1 - exp(-2.85 * (x - 0.14))) / 2.85);
    return y * 30000;
}

static double ref[RATE];

static int model_render(const struct change *c, int n, uint32_t t, uint32_t end)
{
    static const int half[32] = {
        -5, 5, 21, 33, 29, 2, -44, -84, -89, -40, 57, 158, 202, 140, -28, -238, -379, -344, -96, 288,
        629, 716, 415, -235, -987, -1452, -1240, -142, 1749, 4020, 6059, 7264 };
    struct pokeytim x;
    uint8_t audc[4] = { 0 }, out = 15, hp = 3;
    uint32_t v4 = 0, v5 = 0, v17 = 0, latch[2] = { 0 };
    int hist4 = 0, hist5 = 0, hist17 = 0, have[2] = { 0 }, count = 0, quarter = 0;
    double cap1 = 0, cap2 = 0, line[64] = { 0 }, sum = 0, left;
    memset(&x, 0, sizeof x);
    x.tick = model_tick;
    ptim_reset(&x, t);
    ptim_listen(&x, 15, t);
    ptim_write(&x, 15, 3, t);
    double pace = POKEYSND_PACE / 4096.0;
    left = pace - 1;                            /* cycle t itself is silent */
    for (t++; t != end; t++) {
        /* the polynomial counters; audio sees bit 0, channel i one of i cycles ago */
        v4 = v4 >> 1 | (~(v4 ^ v4 >> 1) & 1) << 3;
        v5 = v5 >> 1 | (~(v5 ^ v5 >> 2) & 1) << 4;
        int nine = x.audctl & 0x80;
        v17 = v17 >> 1 | (~(nine ? v17 >> 8 ^ v17 >> 13 : v17 ^ v17 >> 5) & 1) << 16;
        hist4 = hist4 << 1 | (v4 & 1);
        hist5 = hist5 << 1 | (~v5 & 1);         /* this one opens the gate with a 0 */
        hist17 = hist17 << 1 | (v17 >> 8 & 1);
        hist4 &= 15; hist5 &= 15; hist17 &= 15;
        for (int k = 0; k < 2; k++)
            if (have[k] && t == latch[k] + 1) {
                hp = (uint8_t)((hp & ~(1 << k)) | (out & 1 << k));
                have[k] = 0;
            }
        model_ticks = 0;
        ptim_run(&x, t);
        for (int i = 0; i < 4; i++) {
            if (!(model_ticks >> i & 1))
                continue;
            if (i >= 2 && (x.audctl & (i == 2 ? 4 : 2))) {
                latch[i - 2] = t + 1;
                have[i - 2] = 1;
            }
            if (!(audc[i] & 0x80) && !(hist5 >> i & 1))
                continue;
            int bit = audc[i] & 0x20 ? !(out >> i & 1) : audc[i] & 0x40 ? hist4 >> i & 1 : hist17 >> i & 1;
            out = (uint8_t)((out & ~(1 << i)) | bit << i);
        }
        while (n && (int32_t)(c->when - (c->reg < 8 && (c->reg & 1) ? 3 : 0) - t) <= 0) {
            if (c->reg < 8 && (c->reg & 1))
                audc[c->reg >> 1] = (uint8_t)c->v;
            else if (c->reg == SND_STIMER) {
                ptim_write(&x, 9, 0, t);
                out = 15;
            } else
                ptim_write(&x, c->reg, (uint8_t)c->v, t);
            if (c->reg == 8)
                for (int k = 0; k < 2; k++)
                    if (!(c->v & (k ? 2 : 4))) {
                        hp |= (uint8_t)(1 << k);
                        have[k] = 0;
                    }
            c++, n--;
        }
        int on = out ^ hp;
        for (int i = 0; i < 4; i++)
            if (audc[i] & 0x10)
                on |= 1 << i;
        double level = model_level(audc, on), part = 1;
        while (part >= left) {
            sum += level * left;
            part -= left;
            left = pace;
            double y = sum / pace;
            sum = 0;
            cap1 += (y - cap1) * (1 / 512.0 + 1 / 4096.0);
            memmove(line, line + 1, sizeof line - sizeof line[0]);
            line[63] = y - cap1;
            if (++quarter == 4) {
                quarter = 0;
                double s = 0;
                for (int i = 0; i < 32; i++)
                    s += half[i] / 32768.0 * (line[i] + line[63 - i]);
                cap2 += (s - cap2) * (1 / 1024.0 - 1 / 16384.0);
                s -= cap2;
                s = s > 19500 ? 19500 : s < -15000 ? -15000 : s;
                if (count < RATE)
                    ref[count++] = s * 13 / 8;
            }
        }
        sum += level * part;
        left -= part;
    }
    return count;
}

static uint32_t seed = 12345;
static uint32_t rnd(uint32_t n) { seed = seed * 1103515245u + 12345; return (seed >> 9) % n; }

static void test_against_model(int round)
{
    static struct change c[4000];
    int n = 0;
    fresh();
    align();
    uint32_t t = pokeysnd_now(), span = round & 1 ? 3000 : 200; /* slow tunes and fast effects */
    for (int i = 0; i < 4; i++)
        c[n++] = (struct change){ t + 4 + 4 * (uint32_t)i, 2 * i + 1, 0xA0 };
    for (uint32_t w = t + 50; w < t + 140000 && n < 4000; w += 4 + rnd(span)) {
        static const uint8_t volumes[] = { 0, 15, 8, 4, 12, 1 };
        int r = (int)rnd(24), v = (int)rnd(256);
        if (r < 8) {
            if (r & 1)
                v = (v & 0xF0) | volumes[rnd(6)];
            else if (rnd(2))
                v &= 15;
        } else if (r == 9)
            r = SND_STIMER;
        else if (r != 8) {
            r = 2 * (int)rnd(4) + 1;
            v = (v & 0xE0) | volumes[rnd(6)];
        }
        /* a silent noise channel is not followed, only a silent tone */
        if (r < 8 && (r & 1) && (v & 0xA0) != 0xA0)
            v = (v & 0xE0) | (v & 15 ? v & 15 : 1);
        c[n++] = (struct change){ w, r, v };
    }
    len = 0;
    for (int i = 0; i <= n; i++) {
        if (i < n)
            pokeysnd_write(c[i].reg, (uint8_t)c[i].v, c[i].when);
        else
            pokeysnd_run(t + 140000);
        int k = pokeysnd_ready();
        pokeysnd_take(buf + len, k);
        len += k;
    }
    int m = model_render(c, n, t, t + 140001);
    double worst = 0;
    int where = 0;
    for (int i = 0; i < m && i < len; i++)
        if (fabs(ref[i] - buf[i]) > worst) {
            worst = fabs(ref[i] - buf[i]);
            where = i;
        }
    expect(abs(m - len) <= 1 && len > 3000, "%d samples, the model has %d", len, m);
    expect(peak() > 5000, "random sounds are silent");
    expect(worst < 25, "round %d: sample %d is %d, the model has %.1f", round, where, buf[where], ref[where]);
}

/* ---- the queue to the sound card ------------------------------------------------------- */

/* A card that takes 44.1 samples a millisecond, and a machine that makes a
 * frame every 20 ms (/ speed), within `busy` ms, as fast as it can. */
static int16_t heard[RATE * 12];
static int heard_n, longest;
static double line_due, take_due, waiting;

static void play(double ms_total, double speed, double busy)
{
    for (int m = 0; m < (int)ms_total; m++) {
        double per_ms = 312 / busy, frame_ms = 20 / speed;
        double in_frame = fmod(m, frame_ms);
        if (speed > 0 && in_frame < busy)
            for (line_due += per_ms; line_due >= 1; line_due--) {
                mach_clock += 114;
                sound_line();
            }
        longest = pokeysnd_ready() > longest ? pokeysnd_ready() : longest;
        waiting += pokeysnd_ready() / ms_total;
        take_due += RATE / 1000.0;
        int n = (int)take_due;
        take_due -= n;
        if (heard_n + n <= (int)(sizeof heard / sizeof heard[0])) {
            sound_pull16(heard + heard_n, n);
            heard_n += n;
        }
    }
}

/* The half waves of what was heard (from sample `from` on) are all alike? */
static void regular(const char *what, int from, double want, double tolerance)
{
    double last = -1, least = 1e9, most = 0, first = -1;
    int n = 0, up = heard[from] > 0;
    for (int i = from + 1; i < heard_n; i++)
        if (up ? heard[i] < -1000 : heard[i] > 1000) {
            int k = i;
            while (k > from + 1 && (up ? heard[k - 1] < 0 : heard[k - 1] > 0)) k--;
            double at = k - 1 + fabs((double)heard[k - 1] / (heard[k] - heard[k - 1]));
            if (last >= 0) {
                least = fmin(least, at - last);
                most = fmax(most, at - last);
                n++;
            } else
                first = at;
            last = at;
            up = !up;
        }
    double half = n ? (last - first) / n : 0;
    expect(n > 50 && least > half * (1 - tolerance) && most < half * (1 + tolerance),
           "%s: half waves of %.2f to %.2f samples", what, least, most);
    expect(fabs(RATE / half / 2 / want - 1) < 0.013, "%s: %.2f Hz, expected %.2f", what, RATE / half / 2, want);
}

static void test_queue(void)
{
    const double want = CLOCK / (122 * 28) / 2;
    static const struct { const char *what; double speed, busy; } c[] = {
        { "as fast as the card", 1, 5 }, { "1 ms per frame", 1, 1 }, { "19 ms per frame", 1, 19 },
        { "0.3% too slow", 0.997, 5 }, { "0.3% too fast", 1.003, 5 }, { "0.7% too fast", 1.007, 10 },
    };
    sound_use_pcm();
    sound_reset();
    sound_poke(0, 121); sound_poke(1, 0xA8); sound_poke(8, 0);
    for (unsigned k = 0; k < sizeof c / sizeof c[0]; k++) {
        line_due = take_due = 0;
        heard_n = 0;
        play(4000, c[k].speed, c[k].busy);      /* settle */
        heard_n = longest = 0;
        play(6000, c[k].speed, c[k].busy);
        regular(c[k].what, 0, want, 0.01);
        expect(longest < RATE * 6 / 100, "%s: %d samples waiting", c[k].what, longest);
    }
    /* in the long run the queue has the same length at any speed */
    for (int k = 0; k < 2; k++) {
        for (int i = 0; i < 4; i++) {
            heard_n = waiting = 0;
            play(8000, k ? 1.006 : 0.995, 10);
        }
        expect(fabs(waiting - 900) < 60, "%s: %.0f samples waiting", k ? "0.6% too fast" : "0.5% too slow", waiting);
    }
    /* much too slow, much too fast: the tone does not suffer */
    heard_n = longest = 0;
    play(6000, 0.8, 24);
    regular("20% too slow", 0, want, 0.03);
    heard_n = longest = 0;
    play(6000, 1.3, 10);
    regular("30% too fast", 0, want, 0.03);
    expect(longest < RATE * 8 / 100, "30%% too fast: %d samples waiting", longest);
    heard_n = 0;                                /* the machine pauses, and goes on */
    play(1000, 1, 5);
    play(700, 0, 5);
    play(2000, 1, 5);
    regular("a pause", 0, want, 0.03);
    /* with no machine at all: writes take effect at once (the old BASIC) */
    play(500, 0, 5);
    heard_n = 0;
    sound_poke(0, 60);
    play(1000, 0, 5);
    regular("no machine", 4000, CLOCK / (61 * 28) / 2, 0.02);
    sound_reset();
    play(500, 0, 5);
    heard_n = 0;
    play(500, 0, 5);
    int lo = 0, hi = 0;
    for (int i = 0; i < heard_n; i++) {
        lo = heard[i] < lo ? heard[i] : lo;
        hi = heard[i] > hi ? heard[i] : hi;
    }
    expect(hi - lo < 3, "silence after sound_reset: %d", hi - lo);

    /* a register write waits for its turn in the queue: 4-bit samples keep
     * their rhythm although the frame was made in one go */
    play(1500, 1, 2);
    heard_n = 0;
    for (int f = 0; f < 100; f++) {
        for (int l = 0; l < 312; l++) {
            sound_poke(1, (uint8_t)(0x10 | ((f * 312 + l) / 20 & 1) * 12));
            mach_clock += 114;
            sound_line();
        }
        for (int m = 0; m < 20; m++) {
            take_due += RATE / 1000.0;
            sound_pull16(heard + heard_n, (int)take_due);
            heard_n += (int)take_due;
            take_due -= (int)take_due;
        }
    }
    regular("samples in a burst", 4000, 312 * 50 / 40.0, 0.02);

    /* the 8-bit output: the same sound, at half the rate */
    static uint8_t b8[RATE];
    sound_reset();
    sound_poke(0, 121); sound_poke(1, 0xAF);
    sound_pull(b8, RATE / 2);
    sound_pull(b8, RATE / 2);
    int rises = 0, min = 255, max = 0;
    for (int i = 1; i < RATE / 2; i++) {
        rises += b8[i - 1] < 128 && b8[i] >= 128;
        min = b8[i] < min ? b8[i] : min;
        max = b8[i] > max ? b8[i] : max;
    }
    expect(abs(rises - 260) <= 2, "8 bits: %d Hz", rises);
    expect(min < 100 && min > 40 && max > 156 && max < 216, "8 bits: %d to %d", min, max);
    sound_bell();
    sound_click();
    sound_console(1);
    sound_console(0);
    sound_reset();
}

/* ---- the PC speaker --------------------------------------------------------------------- */

static int speaker_hz(void) { return (port61 & 3) == 3 && pit_div ? 1193182 / pit_div : 0; }

static void voice(const char *what, int ctl, int f1, int c1, int f2, int c2, double want)
{
    sound_reset();
    sound_poke(8, (uint8_t)ctl);
    sound_poke(0, (uint8_t)f1); sound_poke(1, (uint8_t)c1);
    sound_poke(2, (uint8_t)f2); sound_poke(3, (uint8_t)c2);
    double got = speaker_hz();
    expect(fabs(got - want) <= want * 0.01 + 1, "PC speaker, %s: %.0f Hz, expected %.0f", what, got, want);
}

static void test_speaker(void)                  /* before a card is found */
{
    voice("a tone", 0, 121, 0xA8, 0, 0, 259.6);
    voice("the louder", 0, 121, 0xA4, 60, 0xA8, 519);
    voice("a tone, not noise", 0, 121, 0xA8, 60, 0x88, 259.6);
    voice("the higher of two", 0, 121, 0xA8, 60, 0xA8, 519);
    voice("not an ultrasonic one", 0x40, 10, 0xAF, 121, 0xA4, 259.6);
    voice("not a volume-only one", 0, 121, 0xA4, 60, 0x1F, 259.6);
    voice("15 kHz", 1, 25, 0xA8, 0, 0, 299.2);
    voice("1.77 MHz", 0x40, 255, 0xA8, 0, 0, 3423.6);
    voice("joined", 0x10, 0, 0, 3, 0xA8, CLOCK / 28 / 769 / 2 * 1.0);
    voice("joined, 1.77 MHz", 0x50, 0, 0xAF, 8, 0xA8, CLOCK / 2055 / 2);
    voice("4-bit bass", 0, 20, 0xC8, 0, 0, CLOCK / 28 / 21 / 5);
    voice("4-bit bass", 0, 21, 0xC8, 0, 0, CLOCK / 28 / 22 / 15);
    voice("5-bit bass", 0, 5, 0x28, 0, 0, CLOCK / 28 / 6 / 62);
    voice("nothing", 0, 121, 0xA0, 0, 0, 0);
    sound_reset();
    sound_bell();
    expect(abs(speaker_hz() - 800) < 5, "PC speaker, bell");
    for (int i = 0; i < 200; i++)
        sound_tick(++ms);
    expect(speaker_hz() == 0, "PC speaker, the bell ends");
    for (int i = 0; i < 10; i++) {              /* GTIA's speaker at 1 kHz */
        mach_clock += 887;
        sound_console(i & 1);
    }
    expect(abs(speaker_hz() - 1000) < 5, "PC speaker, console speaker: %d Hz", speaker_hz());
    for (int i = 0; i < 200; i++)
        sound_tick(++ms);
    sound_poke(0, 121); sound_poke(1, 0x88);    /* noise jitters */
    int lo = 99999, hi = 0;
    for (int i = 0; i < 200; i++) {
        sound_tick(++ms);
        lo = speaker_hz() < lo ? speaker_hz() : lo;
        hi = speaker_hz() > hi ? speaker_hz() : hi;
    }
    expect(lo < 200 && hi > 300, "PC speaker, noise: %d to %d Hz", lo, hi);
    sound_reset();
    expect(speaker_hz() == 0, "PC speaker, silence");
}


int main(void)
{
    test_tones();
    test_noise();
    test_filters();
    test_volume_only();
    test_mixer();
    for (int i = 0; i < 12; i++)
        test_against_model(i);
    test_speaker();
    test_queue();
    printf("sndtest: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
