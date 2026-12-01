/* pokeysnd.c - POKEY sound synthesis (see pokeysnd.h). */
#include "pokeysnd.h"
#include "lib.h"

#define CLOCK 1773447u                  /* PAL machine cycle rate */

static uint8_t audf[4], audc[4], audctl;

static struct {
    int32_t period;                     /* cycles between counter underflows */
    int32_t cnt;                        /* cycles to the next underflow (x 256) */
    uint8_t out;                        /* output flip-flop */
    uint8_t active;
} ch[4];
static uint8_t hp[2];                   /* high-pass filter latches (ch 1, 2) */

/* the polynomial counters, as bit sequences */
static uint8_t poly4[15], poly5[31], poly9[511];
static uint8_t poly17[(131071 + 7) / 8];
static uint32_t now;                    /* cycle counter, for the polys */
static int ready;

static uint32_t step_frac, step_acc;    /* cycles per sample, 24.8 fixed point */
static int32_t dc_prev, dc_out;         /* DC blocker */
static unsigned beep_step, beep_left, beep_phase;

static void make_poly(uint8_t *bits, int n, int len, int tap, int packed)
{
    uint32_t r = 1;
    for (int i = 0; i < len; i++) {
        int b = r & 1;
        if (packed) {
            if (b) bits[i >> 3] |= (uint8_t)(1 << (i & 7));
        } else
            bits[i] = (uint8_t)b;
        uint32_t fb = ((r >> 0) ^ (r >> (n - tap))) & 1;
        r = (r >> 1) | (fb << (n - 1));
    }
}

static void recalc(void)
{
    int base = (audctl & 1) ? 114 : 28;
    int32_t p[4];
    p[0] = (audctl & 0x40) ? audf[0] + 4 : (audf[0] + 1) * base;
    p[1] = (audf[1] + 1) * base;
    p[2] = (audctl & 0x20) ? audf[2] + 4 : (audf[2] + 1) * base;
    p[3] = (audf[3] + 1) * base;
    if (audctl & 0x10) {                /* 1+2 joined: channel 1 is only a prescaler */
        int32_t n = audf[1] << 8 | audf[0];
        p[1] = (audctl & 0x40) ? n + 7 : (n + 1) * base;
    }
    if (audctl & 0x08) {
        int32_t n = audf[3] << 8 | audf[2];
        p[3] = (audctl & 0x20) ? n + 7 : (n + 1) * base;
    }
    for (int i = 0; i < 4; i++) {
        ch[i].period = p[i];
        int silent_join = (i == 0 && (audctl & 0x10)) || (i == 2 && (audctl & 0x08));
        ch[i].active = (audc[i] & 15) && !silent_join;
        if (ch[i].cnt > p[i] * 256)
            ch[i].cnt = p[i] * 256;
    }
}

void pokeysnd_reset(void)
{
    if (!ready) {
        make_poly(poly4, 4, 15, 3, 0);
        make_poly(poly5, 5, 31, 3, 0);
        make_poly(poly9, 9, 511, 4, 0);
        make_poly(poly17, 17, 131071, 12, 1);
        step_frac = (uint32_t)(((uint64_t)CLOCK << 8) / POKEYSND_RATE);
        ready = 1;
    }
    memset(audf, 0, sizeof audf);
    memset(audc, 0, sizeof audc);
    audctl = 0;
    memset(ch, 0, sizeof ch);
    hp[0] = hp[1] = 0;
    beep_left = 0;
    recalc();
}

void pokeysnd_write(int reg, uint8_t v)
{
    if (!ready)
        pokeysnd_reset();
    if (reg == 8)
        audctl = v;
    else if (reg & 1)
        audc[reg >> 1] = v;
    else
        audf[reg >> 1] = v;
    recalc();
}

void pokeysnd_beep(unsigned hz, unsigned ms)
{
    beep_step = hz * 65536u / POKEYSND_RATE;    /* 1/65536ths of a wave */
    beep_left = POKEYSND_RATE * ms / 1000;
    beep_phase = 0;
}

/* a counter underflowed at cycle t: clock the output flip-flop */
static void underflow(int i, uint32_t t)
{
    uint8_t c = audc[i];
    if (i == 2 && (audctl & 4))         /* channel 3 clocks channel 1's filter */
        hp[0] = ch[0].out;
    if (i == 3 && (audctl & 2))         /* ... and 4 clocks 2's, whatever they play */
        hp[1] = ch[1].out;
    if (!(c & 0x80) && !poly5[t % 31])  /* gated by the 5-bit poly */
        return;
    if (c & 0x20)
        ch[i].out ^= 1;                 /* pure tone (or 5-bit only) */
    else if (c & 0x40)
        ch[i].out = poly4[t % 15];
    else if (audctl & 0x80)
        ch[i].out = poly9[t % 511];
    else {
        uint32_t k = t % 131071;
        ch[i].out = (poly17[k >> 3] >> (k & 7)) & 1;
    }
}

void pokeysnd_render(uint8_t *out, int n)
{
    if (!ready)
        pokeysnd_reset();
    for (int s = 0; s < n; s++) {
        step_acc += step_frac;
        int32_t cyc = (int32_t)(step_acc >> 8);     /* whole cycles in this sample */
        step_acc &= 0xFF;
        int32_t level = 0;                          /* in volume x cycles */
        for (int i = 0; i < 4; i++) {
            uint8_t c = audc[i];
            int vol = c & 15;
            if (c & 0x10) {                         /* volume only */
                level += vol * cyc;
                continue;
            }
            if (!ch[i].period)
                continue;
            int32_t t = 0, high = 0, p = ch[i].period;
            int32_t cnt = ch[i].cnt >> 8;
            while (cnt <= cyc) {                    /* underflows inside this sample */
                int o = ch[i].out;
                if (i < 2 && (audctl & (i ? 2 : 4)))
                    o ^= hp[i];
                if (o) high += cnt - t;
                t = cnt;
                underflow(i, now + (uint32_t)cnt);
                cnt += p;
            }
            int o = ch[i].out;
            if (i < 2 && (audctl & (i ? 2 : 4)))
                o ^= hp[i];
            if (o) high += cyc - t;
            ch[i].cnt = (cnt - cyc) << 8;
            if (ch[i].active)
                level += vol * high;
        }
        now += (uint32_t)cyc;
        /* 4 channels x volume 15 -> about +-90, around the DC-blocked centre */
        int32_t x = cyc ? level * 3 / cyc : 0;      /* 0..180 */
        if (beep_left) {
            beep_left--;
            beep_phase += beep_step;
            if (beep_phase & 0x8000)
                x += 40;
        }
        dc_out = x - dc_prev + (dc_out * 254) / 256;
        dc_prev = x;
        int32_t v = 128 + dc_out;
        out[s] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}
