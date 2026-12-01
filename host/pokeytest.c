/* pokeytest.c - checks POKEY (kernel/pokey.c, pokeytim.c) cycle by cycle.
 *
 * The test plays the rest of the machine: a clock, events at exact cycles
 * and the CPU's interrupt line. Most expected times come from what the
 * hardware manual and conformance tests say about the real chip. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "machine.h"
#include "cpu6502.h"
#include "pokey.h"
#include "pokeypoly.h"
#include "pokeytim.h"
#include "sio.h"
#include "sound.h"

static int checks, failed;

#define expect(ok, ...) do { checks++; if (!(ok)) { failed++; \
    printf("FAIL line %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- the machine around POKEY --------------------------------------------- */

uint32_t mach_clock;
static struct { uint32_t when; void (*fn)(void); } event[EV_COUNT];
static unsigned long events;
static int irq_line;

void mach_schedule(int ev, uint32_t when, void (*fn)(void))
{
    expect((int32_t)(when - mach_clock) > 0, "event %d scheduled %d cycles late", ev,
           (int)(mach_clock - when));
    event[ev].when = when;
    event[ev].fn = fn;
}

void mach_cancel(int ev) { event[ev].fn = 0; }

void cpu_irq(int source, int asserted)
{
    expect(source == IRQ_POKEY, "somebody else's interrupt");
    irq_line = asserted;
}

void sound_poke(int reg, uint8_t v) { (void)reg; (void)v; }
int kbd_key_down(void) { return 0; }
int kbd_shift(void) { return 0; }

/* go to cycle t: everything due at its start has happened */
static void at(uint32_t t)
{
    while (mach_clock != t) {
        mach_clock++;
        for (int again = 1; again; ) {
            again = 0;
            for (int i = 0; i < EV_COUNT; i++)
                if (event[i].fn && event[i].when == mach_clock) {
                    void (*fn)(void) = event[i].fn;
                    event[i].fn = 0;
                    events++;
                    fn();
                    again = 1;
                }
        }
    }
}

enum { AUDF1 = 0, AUDC1, AUDF2, AUDC2, AUDF3, AUDC3, AUDF4, AUDC4, AUDCTL, STIMER,
       SKRES = 10, POTGO, SEROUT = 13, IRQEN, SKCTL };
enum { KBCODE = 9, RANDOM, SERIN = 13, IRQST, SKSTAT };

static uint32_t T;                          /* "the write to STIMER" */

/* a write or a read t cycles after T */
static void wr(int t, int reg, int v) { at(T + (uint32_t)t); pokey_write(reg, (uint8_t)v); }
static int rd(int t, int reg)         { at(T + (uint32_t)t); return pokey_read(reg); }

static void fresh(void)
{
    memset(event, 0, sizeof event);
    pokey_reset();
    T = mach_clock + 1000;
    at(T - 500);
    pokey_write(IRQEN, 0);
}

/* IRQST bit becomes 0 exactly at T + t */
static void irq_at(const char *what, int bit, int t)
{
    int before = rd(t - 1, IRQST), then = rd(t, IRQST);
    expect((before & bit) && !(then & bit), "%s: IRQST bit %d not set exactly at +%d (%02X %02X)",
           what, bit, t, before, then);
    expect(irq_line == 1, "%s: no interrupt at +%d", what, t);
}

/* clear a pending interrupt at T + t, leaving it enabled */
static void ack(int t, int bit)
{
    wr(t, IRQEN, 0);
    expect(irq_line == 0, "IRQEN=0 leaves the interrupt on");
    expect((pokey_read(IRQST) & bit) == bit, "IRQEN=0 does not clear IRQST");
    wr(t, IRQEN, bit);
}

/* ---- timers --------------------------------------------------------------- */

static void test_timers(void)
{
    /* 8 bit, 1.77 MHz: first interrupt after AUDF + 8 cycles, period AUDF + 4 */
    static const int f8[] = { 0, 1, 8, 16, 100, 255 };
    for (unsigned k = 0; k < sizeof f8 / sizeof f8[0]; k++) {
        int f = f8[k];
        fresh();
        wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, f);
        wr(0, STIMER, 0); wr(4, IRQEN, 1);
        irq_at("8 bit", 1, f + 8);
        ack(f + 9, 1);
        irq_at("8 bit, loop 2", 1, f + 8 + (f + 4));
        ack(f + 8 + (f + 4) + 1, 1);
        irq_at("8 bit, loop 3", 1, f + 8 + 2 * (f + 4));
    }
    /* the same on channel 3's clock: no interrupt of its own, but it drives 4 */

    /* joined, 1.77 MHz: timer 1 at N1 + 8, timer 2 three cycles later, period N + 7 */
    static const int f16[] = { 0, 13, 16, 255, 256, 0x140, 0x5CC };
    for (unsigned k = 0; k < sizeof f16 / sizeof f16[0]; k++) {
        int n = f16[k], lo = n & 255;
        for (int which = 1; which <= 2; which++) {
            fresh();
            wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, lo); wr(-98, AUDF2, n >> 8);
            wr(0, STIMER, 0); wr(4, IRQEN, which);
            int first = which == 1 ? lo + 8 : n + 11;
            irq_at("16 bit", which, first);
            ack(first + 1, which);
            int second = which == 2 ? first + n + 7 : n >= 256 ? first + 256 : first + n + 7;
            irq_at("16 bit, loop 2", which, second);
        }
        fresh();                            /* timers 3+4 */
        wr(-100, AUDCTL, 0x28); wr(-99, AUDF3, lo); wr(-98, AUDF4, n >> 8);
        wr(0, STIMER, 0); wr(4, IRQEN, 4);
        irq_at("16 bit 3+4", 4, n + 11);
        ack(n + 12, 4);
        irq_at("16 bit 3+4, loop 2", 4, n + 11 + n + 7);
    }
    /* the low timer of a pair fires AUDF2 + 1 times per period */
    fresh();
    wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, 0x40); wr(-98, AUDF2, 1);
    wr(0, STIMER, 0); wr(4, IRQEN, 1);
    irq_at("$0140 low 1", 1, 0x40 + 8); ack(0x40 + 9, 1);
    irq_at("$0140 low 2", 1, 0x140 + 8); ack(0x140 + 9, 1);
    irq_at("$0140 low 3", 1, 0x140 + 7 + 0x40 + 8);

    /* AUDF written during the period: the last cycle that still counts */
    for (int d = 22; d <= 23; d++) {
        fresh();
        wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 0x10);
        wr(0, STIMER, 0); wr(d, AUDF1, 0x12); wr(26, IRQEN, 1);
        irq_at("AUDF1 reprogrammed", 1, d == 22 ? 46 : 44);
        fresh();                            /* joined, low half */
        wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, 0x0D);
        wr(0, STIMER, 0); wr(d, AUDF1, 0x0F); wr(26, IRQEN, 1);
        irq_at("AUDF1 reprogrammed, joined", 1, d == 22 ? 43 : 41);
        fresh();                            /* joined, high half */
        wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, 0x0D); wr(-98, AUDF2, 0);
        wr(0, STIMER, 0); wr(d, AUDF2, 1); wr(26, IRQEN, 2);
        irq_at("AUDF2 reprogrammed, joined", 2, d == 22 ? 300 : 44);
    }

    /* STIMER again: the last cycle that prevents the underflow */
    for (int k = 0; k < 2; k++) {
        int irq = 16 + 12 * k;
        fresh();
        wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 8);
        wr(0, STIMER, 0); wr(irq - 11, IRQEN, 1); wr(irq - 4, STIMER, 0);
        expect(rd(irq + 4, IRQST) & 1, "STIMER 4 cycles before did not stop the timer");
        irq_at("... it restarted it", 1, irq - 4 + 16);
        fresh();
        wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 8);
        wr(0, STIMER, 0); wr(irq - 11, IRQEN, 1); wr(irq - 3, STIMER, 0);
        irq_at("STIMER 3 cycles before comes too late", 1, irq);
        ack(irq + 1, 1);
        irq_at("... but restarts it", 1, irq - 3 + 16);
    }
    /* joined: the high timer is stopped up to 4 cycles before its interrupt */
    fresh();
    wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, 20);
    wr(0, STIMER, 0); wr(4, IRQEN, 2); wr(27, STIMER, 0);
    expect(rd(40, IRQST) & 2, "STIMER did not stop the joined timer");
    irq_at("joined, restarted", 2, 27 + 31);
    fresh();
    wr(-100, AUDCTL, 0x50); wr(-99, AUDF1, 20);
    wr(0, STIMER, 0); wr(4, IRQEN, 2); wr(28, STIMER, 0);
    irq_at("joined, STIMER too late", 2, 31);
}

/* ---- the slow clocks ------------------------------------------------------ */

/* leave the initialization mode at T: the clocks start at known phases */
static void init_at_T(int audctl)
{
    fresh();
    wr(-100, SKCTL, 0);
    wr(-99, AUDCTL, audctl);
}

static void test_slow_clocks(void)
{
    for (int f = 0; f < 3; f++) {
        init_at_T(1);
        wr(-90, AUDF1, f); wr(-80, STIMER, 0);
        wr(0, SKCTL, 3); wr(4, IRQEN, 1);
        irq_at("15 kHz after init", 1, 84 + 114 * f);
        ack(85 + 114 * f, 1);
        irq_at("15 kHz, loop 2", 1, 84 + 114 * (2 * f + 1));

        init_at_T(0);
        wr(-90, AUDF1, f); wr(-80, STIMER, 0);
        wr(0, SKCTL, 3); wr(4, IRQEN, 1);
        irq_at("64 kHz after init", 1, 25 + 28 * f);
        ack(26 + 28 * f, 1);
        irq_at("64 kHz, loop 2", 1, 25 + 28 * (2 * f + 1));
    }
    /* STIMER does not move the clock's phase */
    init_at_T(0);
    wr(-90, AUDF1, 2);
    wr(0, SKCTL, 3); wr(4, STIMER, 0); wr(8, IRQEN, 1);
    irq_at("64 kHz, STIMER", 1, 81);
    init_at_T(0);
    wr(0, SKCTL, 3); wr(16, STIMER, 0); wr(17, IRQEN, 1);
    irq_at("64 kHz, STIMER 4 cycles before a pulse", 1, 25);
    init_at_T(0);
    wr(0, SKCTL, 3); wr(18, STIMER, 0); wr(19, IRQEN, 1);
    irq_at("64 kHz, STIMER 2 cycles before a pulse", 1, 25 + 28);

    /* joined timers on a slow clock: N + 1 pulses, 2 fires 3 cycles after 1 */
    init_at_T(0x10);
    wr(-90, AUDF1, 2); wr(-90, AUDF2, 1); wr(-80, STIMER, 0);
    wr(0, SKCTL, 3); wr(4, IRQEN, 2);
    irq_at("64 kHz, joined", 2, 20 + 258 * 28 + 8);
    ack(20 + 258 * 28 + 9, 2);
    irq_at("64 kHz, joined, loop 2", 2, 20 + (258 + 259) * 28 + 8);

    /* the clocks stand still in init mode; the counters keep their count */
    init_at_T(0);
    wr(-90, AUDF1, 9); wr(-80, STIMER, 0);
    wr(0, SKCTL, 3);                        /* pulses at 20, 48, 76, (104) */
    wr(4, IRQEN, 1);
    wr(100, SKCTL, 0);
    expect(rd(1000, IRQST) & 1, "timer ran in init mode");
    wr(2000, SKCTL, 3);                     /* 7 more pulses */
    irq_at("64 kHz, frozen", 1, 2000 + 20 + 6 * 28 + 5);

    /* AUDCTL in mid-count: 3 of 10 pulses at 64 kHz, the rest at 1.77 MHz */
    init_at_T(0);
    wr(-90, AUDF1, 9); wr(-80, STIMER, 0);
    wr(0, SKCTL, 3); wr(4, IRQEN, 1);
    wr(90, AUDCTL, 0x40);
    irq_at("AUDCTL in mid-count", 1, 90 + 7 + 5);
    init_at_T(0x40);                        /* ... and back: 30 of 100 pulses */
    wr(-90, AUDF1, 99);
    wr(0, SKCTL, 3); wr(10, STIMER, 0); wr(14, IRQEN, 1);
    wr(13 + 29, AUDCTL, 1);
    irq_at("AUDCTL in mid-count, slower", 1, 79 + 69 * 114 + 5);
    /* joining them keeps the counts too */
    init_at_T(0);
    wr(-90, AUDF1, 4); wr(-90, AUDF2, 2); wr(-80, STIMER, 0);
    wr(0, SKCTL, 3); wr(4, IRQEN, 2);
    wr(30, AUDCTL, 0x10);                   /* one pulse each has been */
    irq_at("joined in mid-count", 2, 20 + (4 + 256) * 28 + 8);
}

/* ---- two-tone mode -------------------------------------------------------- */

static void test_two_tone(void)
{
    static const int f[] = { 0, 8, 10, 60 };
    for (unsigned k = 0; k < sizeof f / sizeof f[0]; k++) {
        fresh();                            /* timer 1 restarts itself: 2 cycles more */
        wr(-100, AUDCTL, 0x40); wr(-99, SKCTL, 0x0B); wr(-98, AUDF1, f[k]); wr(-98, AUDF2, 255);
        wr(0, STIMER, 0); wr(4, IRQEN, 1);
        irq_at("two-tone", 1, f[k] + 8); ack(f[k] + 9, 1);
        irq_at("two-tone, loop 2", 1, 2 * f[k] + 14); ack(2 * f[k] + 15, 1);
        irq_at("two-tone, loop 3", 1, 3 * f[k] + 20);
        for (int d = 0; d < 2; d++) {       /* the last chance to change AUDF1 */
            fresh();
            wr(-100, AUDCTL, 0x40); wr(-99, SKCTL, 0x0B); wr(-98, AUDF1, f[k]); wr(-98, AUDF2, 255);
            wr(0, STIMER, 0); wr(f[k] + 8 + d, AUDF1, f[k] + 5); wr(f[k] + 9 + d, IRQEN, 1);
            irq_at("two-tone, reprogrammed", 1, 2 * f[k] + 14 + (d ? 0 : 5));
            fresh();                        /* ... and to stop it with STIMER */
            wr(-100, AUDCTL, 0x40); wr(-99, SKCTL, 0x0B); wr(-98, AUDF1, f[k]); wr(-98, AUDF2, 255);
            wr(0, STIMER, 0);
            wr(f[k] + 9, IRQEN, 1);
            if (f[k] + 10 + d > f[k] + 9)
                wr(2 * f[k] + 10 + d, STIMER, 0);
            if (d)
                irq_at("two-tone, STIMER too late", 1, 2 * f[k] + 14);
            else
                expect(rd(2 * f[k] + 15, IRQST) & 1, "two-tone: STIMER did not stop timer 1");
        }
        fresh();                            /* a 0 bit, joined: timer 2 restarts both */
        wr(-100, AUDCTL, 0x50); wr(-99, SKCTL, 0x8B); wr(-98, AUDF1, f[k]);
        wr(0, STIMER, 0); wr(4, IRQEN, 2);
        irq_at("two-tone joined", 2, f[k] + 11); ack(f[k] + 12, 2);
        irq_at("two-tone joined, loop 2", 2, 2 * f[k] + 20);
        fresh();
        wr(-100, AUDCTL, 0x50); wr(-99, SKCTL, 0x8B); wr(-98, AUDF1, f[k]);
        wr(0, STIMER, 0); wr(4, IRQEN, 1);
        irq_at("two-tone joined, low", 1, f[k] + 8); ack(f[k] + 9, 1);
        irq_at("two-tone joined, low, loop 2", 1, 2 * f[k] + 17);
    }
    /* timer 2 (64 kHz) fires at +109; timer 1 can be one cycle later, not two */
    for (int d = 0; d < 3; d++) {
        fresh();
        wr(-100, AUDCTL, 0x40); wr(-99, AUDF2, 3); wr(-98, AUDF1, 98 + d);
        wr(-90, SKCTL, 0);
        wr(0, SKCTL, 0x8B); wr(4, STIMER, 0); wr(5, IRQEN, 3);
        irq_at("two-tone, timer 2", 2, 109);
        if (d == 0)
            irq_at("two-tone, timer 1 one cycle later", 1, 110);
        else
            expect(rd(115, IRQST) & 1, "two-tone: timer 1 not stopped %d cycles later", d + 1);
    }
    /* both restart each other: 3 cycles more */
    fresh();
    wr(-100, AUDCTL, 0x40); wr(-99, AUDF2, 3); wr(-98, AUDF1, 98);
    wr(-90, SKCTL, 0);
    wr(0, SKCTL, 0x0B); wr(4, STIMER, 0); wr(5, IRQEN, 1);
    irq_at("two-tone, both", 1, 110); ack(111, 1);
    irq_at("two-tone, both, loop 2", 1, 110 + 102 + 2);
}

/* ---- interrupts ----------------------------------------------------------- */

static void test_irq(void)
{
    fresh();
    expect((pokey_read(IRQST) & 0xF7) == 0xF7, "IRQST after reset");
    wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 50);
    wr(0, STIMER, 0);
    wr(57, IRQEN, 1);                       /* enabled just in time */
    irq_at("enabled 1 cycle before", 1, 58);
    fresh();
    wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 50);
    wr(0, STIMER, 0);
    wr(58, IRQEN, 1);                       /* too late: lost */
    expect(rd(58 + 53, IRQST) & 1, "an interrupt was remembered");
    irq_at("enabled too late", 1, 58 + 54);

    /* a pending interrupt stays until IRQEN clears it, whatever else happens */
    expect(irq_line == 1, "interrupt line");
    wr(300, IRQEN, 3);
    expect(irq_line == 1 && !(pokey_read(IRQST) & 1), "IRQEN with the bit on keeps it pending");
    wr(301, IRQEN, 2);
    expect((pokey_read(IRQST) & 1), "IRQEN with the bit off clears it");

    /* a sleeping timer costs nothing */
    fresh();
    wr(-100, AUDCTL, 0x40); wr(-99, AUDF1, 0);
    events = 0;
    at(T + 100000);
    expect(events < 10, "%lu events for timers nobody listens to", events);
    pokey_write(IRQEN, 1);
    at(mach_clock + 100000);
    expect(events < 10, "%lu events while the interrupt is pending", events);
    /* timer 4 is not on bit 3 */
    fresh();
    wr(0, STIMER, 0); wr(4, IRQEN, 4);
    expect(!(rd(60, IRQST) & 4), "timer 4 interrupt");
    expect((rd(60, IRQST) & 3) == 3, "timers 1 and 2 are not enabled");
}

/* ---- long random runs against a plain model ------------------------------- */

/* The timers again, the slow way: every timer in every cycle. */
static struct naive {
    uint8_t f[4], ctl, sk, mark, held;
    int cnt[4], pipe[4];                    /* pipe bit n: underflow n cycles ago */
    uint32_t load_at[4], deaf[4], pulse_at[4], strobe_at;
    uint32_t init;
    int ticks[4];
    uint32_t last[4];
} nv;

static void naive_strobe(int i, uint32_t now)   /* like STIMER in cycle now */
{
    nv.pipe[i] &= ~3;                       /* not certain yet: forgotten */
    nv.load_at[i] = nv.deaf[i] = now + 3;
}

static void naive_cycle(uint32_t now)
{
    for (int i = 0; i < 4; i++) {
        uint32_t d = now - nv.init;
        int joined = (i == 1 && (nv.ctl & 0x10)) || (i == 3 && (nv.ctl & 8));
        int pulse = (i == 0 && (nv.ctl & 0x40)) || (i == 2 && (nv.ctl & 0x20)) ? 1
                  : joined ? nv.pulse_at[i] == now
                  : (nv.sk & 3) && ((nv.ctl & 1) ? d % 114 == 79 : d % 28 == 20);
        nv.pipe[i] = nv.pipe[i] << 1 & 7;
        if (nv.load_at[i] == now)
            nv.cnt[i] = nv.f[i];
        if (pulse && nv.cnt[i]-- == 0) {
            nv.cnt[i] = 255;
            if ((int32_t)(now - nv.deaf[i]) >= 0)
                nv.pipe[i] |= 1;
        }
    }
    int strobe = nv.strobe_at == now;
    for (int i = 0; i < 4; i++) {
        if (!(nv.pipe[i] & 4))
            continue;
        nv.ticks[i]++;
        nv.last[i] = now;
        if ((i == 0 && (nv.ctl & 0x10)) || (i == 2 && (nv.ctl & 8)))
            nv.pulse_at[i + 1] = now + 1;
        else {
            nv.load_at[i] = now + 2;
            if ((i == 1 && (nv.ctl & 0x10)) || (i == 3 && (nv.ctl & 8)))
                nv.load_at[i - 1] = now + 2;
        }
        if ((nv.sk & 8) && (i == 1 || (i == 0 && nv.mark && !(nv.sk & 0x80))))
            nv.strobe_at = now + 1;
    }
    for (int i = 0; i < 4; i++)
        if ((i < 2 && strobe) || (i >= 2 && nv.held))
            naive_strobe(i, now);
    for (int i = 0; i < 4; i++)             /* a load due after a strobe's does not come */
        if ((int32_t)(nv.deaf[i] - nv.load_at[i]) > 0 && (int32_t)(nv.deaf[i] - now) > 0)
            nv.load_at[i] = nv.deaf[i];
}

static uint32_t rnd_state = 1;
static uint32_t rnd(uint32_t n)
{
    rnd_state = rnd_state * 1103515245u + 12345;
    return (rnd_state >> 8) % n;
}

static int ticks[4];
static uint32_t last_c[4];
static void model_tick(int i, uint32_t c, uint32_t n) { ticks[i] += (int)n; last_c[i] = c; }

static void test_random(int audctl_mask, int joined, int skctl_mask, int audf_max)
{
    struct pokeytim x;
    uint32_t now = 1000u + rnd_state;
    memset(&x, 0, sizeof x);
    memset(&nv, 0, sizeof nv);
    x.tick = model_tick;
    memset(ticks, 0, sizeof ticks);
    ptim_reset(&x, now);
    ptim_write(&x, 15, 3, now);
    nv.sk = 3;
    nv.init = now;
    nv.strobe_at = now - 1;
    nv.ctl = (uint8_t)joined;
    ptim_write(&x, 8, nv.ctl, now);
    for (int i = 0; i < 4; i++)
        nv.load_at[i] = nv.deaf[i] = nv.pulse_at[i] = now - 1;
    for (int step = 0; step < 20000; step++) {
        naive_cycle(++now);
        if (rnd(8))
            ptim_run(&x, now - rnd(2));
        if (!rnd(40)) {
            int r = (int)rnd(12);
            uint8_t v = (uint8_t)rnd(256);
            switch (r) {
            case 0: case 1: case 2: case 3: case 4: case 5:
                r &= 3;
                v = (uint8_t)rnd((uint32_t)(r == 1 || r == 3 ? 3 : audf_max) + 1);
                ptim_write(&x, r * 2, v, now);
                nv.f[r] = v;
                break;
            case 6:
                v = (uint8_t)((v & audctl_mask) | joined);
                ptim_write(&x, 8, v, now);
                nv.ctl = v;
                break;
            case 7:
                ptim_write(&x, 9, 0, now);
                for (int i = 0; i < 4; i++)
                    naive_strobe(i, now);
                break;
            case 8:
                v = (uint8_t)((v & skctl_mask) | 3);
                ptim_write(&x, 15, v, now);
                nv.sk = v;
                break;
            case 9:
                ptim_run(&x, now);
                x.mark = nv.mark = v & 1;
                break;
            case 10:
                ptim_hold(&x, !(v & 3), now);
                if (nv.held || !(v & 3)) {
                    naive_strobe(2, now);
                    naive_strobe(3, now);
                }
                nv.held = !(v & 3);
                break;
            default:
                x.listen = v & 15;
            }
        }
        if (!rnd(20)) {
            ptim_run(&x, now);
            for (int i = 0; i < 4; i++)
                if (ticks[i] != nv.ticks[i] || (ticks[i] && last_c[i] != nv.last[i])) {
                    /* the low half of a pair nobody listens to is not counted */
                    int low = (i == 0 && (joined & 0x10)) || (i == 2 && (joined & 8));
                    if (low) {
                        ticks[i] = nv.ticks[i];
                        last_c[i] = nv.last[i];
                        continue;
                    }
                    expect(0, "random run: timer %d, step %d: %d underflows, last at +%d; "
                           "model %d, +%d (AUDCTL %02X SKCTL %02X)", i + 1, step, ticks[i],
                           (int)(last_c[i] - now), nv.ticks[i], (int)(nv.last[i] - now), nv.ctl, nv.sk);
                    return;
                }
        }
    }
    checks++;
}

/* ---- polynomial counters -------------------------------------------------- */

static void test_poly(void)
{
    /* values the real chip gives, so many cycles after the write to SKCTL */
    init_at_T(0x80);
    wr(0, SKCTL, 3);
    expect(rd(4, RANDOM) == 0x1F, "9 bit, +4: %02X", pokey_read(RANDOM));
    expect(rd(114, RANDOM) == 0x95, "9 bit, +114: %02X", pokey_read(RANDOM));
    wr(114, SKCTL, 0);
    expect(rd(118, RANDOM) == 0xE9, "9 bit, hot stop: %02X", pokey_read(RANDOM));
    expect(rd(122, RANDOM) != 0xFF, "9 bit, 8 cycles after the stop");
    expect(rd(123, RANDOM) == 0xFF, "9 bit, 9 cycles after the stop: %02X", pokey_read(RANDOM));
    init_at_T(0);
    wr(0, SKCTL, 3);
    expect(rd(114, RANDOM) == 0x08, "17 bit, +114: %02X", pokey_read(RANDOM));
    wr(114, SKCTL, 0);
    expect(rd(118, RANDOM) == 0xF0, "17 bit, hot stop: %02X", pokey_read(RANDOM));
    expect(rd(200, RANDOM) == 0xFF, "RANDOM in init mode");
    /* once a line in 9-bit mode: 00 DF EE 16 B9 is part of it */
    init_at_T(0x80);
    wr(0, SKCTL, 3);
    uint8_t seq[516];
    for (int i = 0; i < 516; i++)
        seq[i] = (uint8_t)rd(114 * (i + 1), RANDOM);
    int found = 0;
    for (int i = 0; i + 5 <= 516; i++)
        found |= !memcmp(seq + i, "\x00\xDF\xEE\x16\xB9", 5);
    expect(found, "RANDOM once a line");

    /* against the shift register, step by step, with everything changing */
    init_at_T(0);
    wr(0, SKCTL, 3);
    uint32_t v = POLY_INIT, t = T;
    int nine = 0, init = 0;
    for (int i = 0; i < 20000; i++) {
        uint32_t gap = rnd(10) ? rnd(60) : rnd(3000);
        for (uint32_t k = 0; k < gap; k++) {
            uint32_t in = init ? 1 : nine ? (v >> 8 ^ v >> 13) & 1 : (v ^ v >> 5) & 1;
            v = v >> 1 | in << 16;
        }
        t += gap;
        at(t);
        if (pokey_read(RANDOM) != (v >> 8 & 0xFF)) {
            expect(0, "RANDOM %02X, the shift register %02X (step %d)", pokey_read(RANDOM), v >> 8 & 0xFF, i);
            break;
        }
        if (!rnd(50))
            pokey_write(AUDCTL, (nine = (int)rnd(2)) ? 0x80 : 0);
        if (!rnd(50))
            pokey_write(SKCTL, (init = !rnd(4)) ? 0 : 3);
    }
    /* a full period, and a long sleep */
    init_at_T(0);
    wr(0, SKCTL, 3);
    v = (uint32_t)rd(5, RANDOM) << 8 | (uint32_t)rd(10, RANDOM);
    uint32_t w = (uint32_t)rd(131076, RANDOM) << 8 | (uint32_t)rd(131081, RANDOM);
    expect(v == w, "17 bit counter: period");
    static uint8_t is17[131072];
    struct poly p = { POLY_INIT, 0 };
    int distinct = 0;
    for (uint32_t i = 0; i < 131071; i++) {
        poly_run(&p, i, 0, 0);
        distinct += !is17[p.v & 0x1FFFF];
        is17[p.v & 0x1FFFF] = 1;
    }
    expect(distinct == 131071, "17 bit counter: %d states", distinct);
    struct poly q = { 0x12345, 0 };
    poly_run(&q, 7 * 511 + 100, 0, 1);
    struct poly r = { 0x12345, 0 };
    for (uint32_t i = 1; i <= 7 * 511 + 100; i++)
        poly_run(&r, i, 0, 1);
    expect(q.v == r.v, "9 bit counter: long gap");
}

int main(void)
{
    mach_clock = 0xFFFFF000u;               /* the clock wraps in the middle */
    test_timers();
    test_slow_clocks();
    test_two_tone();
    test_irq();
    test_poly();
    for (int i = 0; i < 20; i++) {
        test_random(0x61, 0, 0, 20);
        test_random(0x60, 0, 0, 255);
        test_random(0x01, 0, 0, 3);
        test_random(0x61, 0x18, 0, 30);     /* joined */
        test_random(0x60, 0, 0x88, 30);     /* two-tone */
        test_random(0x61, 0x10, 0x88, 12);
        test_random(0x61, 0x08, 0x88, 12);
    }
    printf("pokeytest: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
