/* pokeytim.c - POKEY's countdown timers (see pokeytim.h). */
#include "pokeytim.h"

/* Leaving the initialization mode (a write to SKCTL in cycle t) starts the
 * slow clocks in the middle of their cycles: the first pulses come here. */
#define FIRST28   20
#define FIRST114  79

#define AGE 0x10000000u

static int after(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }

static int joined_low(const struct pokeytim *x, int i)
{
    return (i == 0 && (x->audctl & 0x10)) || (i == 2 && (x->audctl & 0x08));
}

static int joined_high(const struct pokeytim *x, int i)
{
    return (i & 1) && joined_low(x, i - 1);
}

static void set_follow(struct pokeytim *x)
{
    uint8_t f = x->listen;
    if ((f & 3) && ((x->audctl & 0x10) || (x->skctl & 8)))
        f |= 3;                         /* joined, or two-tone mode */
    if ((f & 12) && (x->audctl & 0x08))
        f |= 12;
    x->follow = f;
}

void ptim_listen(struct pokeytim *x, uint8_t mask, uint32_t now)
{
    if (mask & ~x->listen)
        ptim_run(x, now);
    x->listen = mask;
    set_follow(x);
}

static void set_steps(struct pokeytim *x)
{
    uint8_t slow = !(x->skctl & 3) ? 0 : (x->audctl & 1) ? 114 : 28;
    x->step[0] = (x->audctl & 0x40) ? 1 : slow;
    x->step[1] = (x->audctl & 0x10) ? 0 : slow;
    x->step[2] = (x->audctl & 0x20) ? 1 : slow;
    x->step[3] = (x->audctl & 0x08) ? 0 : slow;
}

/* the first pulse in or after cycle t of a clock with this step */
static uint32_t pulse(const struct pokeytim *x, unsigned step, uint32_t t)
{
    if (step == 1)
        return t;
    uint32_t d = step == 28 ? (t - x->base28) % 28 : (t - x->base114) % 114;
    return d ? t + step - d : t;
}

uint32_t ptim_pulse15(const struct pokeytim *x, uint32_t t)
{
    return pulse(x, 114, t);
}

/* `left` pulses in or after cycle t bring timer i below zero */
static void count(struct pokeytim *x, int i, unsigned left, uint32_t t)
{
    unsigned step = x->step[i];
    x->t[i].left = (uint16_t)left;
    x->t[i].state = step ? T_COUNT : T_WAIT;
    if (step)
        x->t[i].when = pulse(x, step, t) + (left - 1) * step + 2;
}

static void load(struct pokeytim *x, int i, uint32_t when, uint32_t now)
{
    if (i < 2 && after(x->resync, when))
        when = x->resync;
    if (after(when, now)) {             /* AUDF can still change until then */
        x->t[i].state = T_LOAD;
        x->t[i].when = when;
    } else
        count(x, i, x->audf[i] + 1u, when);
}

uint32_t ptim_period(const struct pokeytim *x, int i)
{
    int pair = joined_high(x, i);
    unsigned step = x->step[pair ? i - 1 : i], f = x->audf[i];
    if (pair)
        f = f << 8 | x->audf[i - 1];
    return step == 1 ? f + (pair ? 7 : 4) : (f + 1) * step;
}

static void underflow(struct pokeytim *x, int i, uint32_t now)
{
    struct ptimer *t = &x->t[i];
    uint32_t c = t->when, n = 1;
    if (joined_low(x, i)) {             /* the low half goes on counting from $FF */
        if (!after(c - 2, x->changed))  /* its clock is not the same any more */
            count(x, i, 256u - t->left, x->changed + 1);
        else if (x->step[i])
            t->when = c + 256u * x->step[i];
        else {
            t->state = T_WAIT;
            t->left = 256;
        }
        if (t[1].state == T_WAIT && --t[1].left == 0) {
            t[1].state = T_COUNT;
            t[1].when = c + 3;
        }
    } else {
        int pair = joined_high(x, i);
        int mask = pair ? 3 << (i - 1) : 1 << i;
        if (!(x->listen & mask) && !(i < 2 && (x->skctl & 8))) {
            uint32_t p = ptim_period(x, i);
            if (p && now - c >= p) {    /* nobody wants to know: skip whole periods */
                uint32_t k = (now - c) / p;
                c += k * p;
                n += k;
            }
        }
        load(x, i, c + 2, now);
        if (pair)
            load(x, i - 1, c + 2, now);
    }
    x->tick(i, c, n);

    /* two-tone mode: timer 2, and for a 1 bit timer 1 too, restarts both */
    if (i < 2 && (x->skctl & 8) && (i == 1 || (x->mark && !(x->skctl & 0x80)))) {
        x->resync = c + 4;
        for (int j = 0; j < 2; j++)     /* too late for an underflow 1 cycle later */
            if (j == i || x->t[j].state != T_COUNT || after(x->t[j].when, c + 1))
                load(x, j, c + 4, now);
    }
}

static void run(struct pokeytim *x, uint32_t now, unsigned mask)
{
    for (;;) {
        int i = -1;
        uint32_t first = now;
        for (int k = 3; k >= 0; k--)
            if ((mask >> k & 1) && x->t[k].state >= T_COUNT && !after(x->t[k].when, first)) {
                first = x->t[k].when;
                i = k;
            }
        if (i < 0)
            return;
        if (x->t[i].state == T_LOAD)
            count(x, i, x->audf[i] + 1u, first);
        else
            underflow(x, i, now);
    }
}

void ptim_follow(struct pokeytim *x, uint32_t now)
{
    run(x, now, x->follow);
}

void ptim_run(struct pokeytim *x, uint32_t now)
{
    run(x, now, 15);
    /* the clock wraps around after 40 minutes: keep the old times near */
    if (now - x->base28 > AGE) {
        x->base28 += AGE / 28 * 28;
        x->base114 += AGE / 114 * 114;
        x->resync = after(now, x->resync) ? now : x->resync;
        x->changed = after(now - AGE, x->changed) ? now - AGE : x->changed;
    }
}

/* The clocks change after cycle `now`: each timer keeps its count. */
static void set_clocks(struct pokeytim *x, uint8_t audctl, uint8_t skctl, uint32_t now)
{
    unsigned left[4];
    for (int i = 0; i < 4; i++) {
        struct ptimer *t = &x->t[i];
        uint32_t p = t->when - 2;       /* the pulse that decides */
        unsigned s = x->step[i];
        left[i] = 0;
        if (t->state == T_WAIT)
            left[i] = t->left;
        else if (t->state == T_COUNT && !after(p, now))
            t->left = s == 1 ? (uint16_t)(now - p) : 0;     /* too late; pulses since then */
        else if (t->state == T_COUNT && s)
            left[i] = (p - pulse(x, s, now + 1)) / s + 1;
        else if (t->state == T_COUNT && ((audctl ^ x->audctl) & (i == 1 ? 0x10 : 0x08)))
            left[i] = 1;                /* parted before the low half's pulse came */
    }
    x->changed = now;
    if (!(x->skctl & 3) && (skctl & 3)) {
        x->base28 = now + FIRST28 - 28;
        x->base114 = now + FIRST114 - 114;
    }
    x->audctl = audctl;
    x->skctl = skctl;
    set_steps(x);
    set_follow(x);
    for (int i = 0; i < 4; i++)
        if (left[i])
            count(x, i, left[i], now + 1);
}

void ptim_write(struct pokeytim *x, int reg, uint8_t v, uint32_t now)
{
    ptim_run(x, now);
    switch (reg) {
    case 0: case 2: case 4: case 6:
        x->audf[reg >> 1] = v;
        break;
    case 8:
        if (v != x->audctl)
            set_clocks(x, v, x->skctl, now);
        break;
    case 9:
        for (int i = 0; i < 4; i++)
            if (x->t[i].state != T_HELD)
                load(x, i, now + 3, now);
        break;
    case 15:
        if (v != x->skctl)
            set_clocks(x, x->audctl, v, now);
        break;
    }
}

void ptim_hold(struct pokeytim *x, int on, uint32_t now)
{
    ptim_run(x, now);
    for (int i = 2; i < 4; i++)
        if (on)
            x->t[i].state = T_HELD;
        else if (x->t[i].state == T_HELD) {
            x->t[i].state = T_LOAD;
            x->t[i].when = now + 3;
        }
}

int ptim_next(const struct pokeytim *x, int i, uint32_t *when)
{
    const struct ptimer *t = &x->t[i];
    uint32_t more = 0;                  /* how much later than t->when */
    if (t->state == T_WAIT && joined_high(x, i)) {
        unsigned rounds = t->left, s = x->step[i - 1];
        t--;                            /* the low half decides */
        more = 3;
        if (t->state == T_COUNT && rounds > 1 && s) {
            more += (rounds - 1) * 256u * s;
            if (!after(t->when - 2, x->changed))    /* it goes round on the old clock, */
                more += pulse(x, s, x->changed + 1) + (255u - t->left) * s + 2 - 256u * s - t->when;
        }                               /* and then counts on the new one */
    }
    if (t->state < T_COUNT)
        return 0;
    *when = t->state == T_LOAD ? t->when : t->when + more + 3;
    return 1;
}

void ptim_reset(struct pokeytim *x, uint32_t now)
{
    x->audctl = x->skctl = 0;
    x->base28 = x->base114 = x->resync = now;
    x->changed = now - AGE;
    set_steps(x);
    set_follow(x);
    for (int i = 0; i < 4; i++) {
        x->audf[i] = 0;
        x->t[i].state = T_WAIT;
        x->t[i].left = 1;
    }
}
