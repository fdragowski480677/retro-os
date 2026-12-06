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
#include "../kernel/pokey.c"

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

static int sent_n, sent_byte[16], sent_bit[16];
static uint32_t sent_at[16];
void sio_byte_out(uint8_t byte, unsigned cycles_per_bit)
{
    sent_at[sent_n & 15] = mach_clock;
    sent_byte[sent_n & 15] = byte;
    sent_bit[sent_n++ & 15] = (int)cycles_per_bit;
}

/* go to cycle t: everything due at its start has happened */
static void at(uint32_t t)
{
    if ((int32_t)(t - mach_clock) < 0) {
        printf("the test goes back in time\n");
        exit(1);
    }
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
    /* the low half's clock changes just after it went round (pulse 16): one
     * more pulse at 1.77 MHz, then the other 255 at 64 kHz */
    init_at_T(0x50);
    wr(-90, AUDF1, 9); wr(-90, AUDF2, 1);
    wr(0, SKCTL, 3); wr(4, STIMER, 0); wr(5, IRQEN, 2);
    wr(17, AUDCTL, 0x10);
    irq_at("joined, slower after going round", 2, 20 + 254 * 28 + 8);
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
    /* two-tone mode ends in the cycle timer 2 restarts both: the restart
     * comes all the same, and timer 1's own reload waits for it */
    fresh();
    wr(-100, AUDCTL, 0x40); wr(-99, AUDF2, 3); wr(-98, AUDF1, 98);
    wr(-90, SKCTL, 0);
    wr(0, SKCTL, 0x8B); wr(4, STIMER, 0); wr(5, IRQEN, 1);
    wr(106, SKCTL, 0x83);
    irq_at("two-tone ended, timer 1", 1, 110); ack(111, 1);
    irq_at("two-tone ended, timer 1, loop 2", 1, 110 + 102 + 1);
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
                ptim_listen(&x, v & 15, now);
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

/* ---- serial port ---------------------------------------------------------- */

#define SEROC 0x08
#define SEROR 0x10
#define SIN   0x20

/* the output line at T + t */
static int line_at(int t) { at(T + (uint32_t)t); return pokey_serial_out(); }

static void test_serial_out(void)
{
    /* joined timers 1+2, 228 cycles, as the transmit clock; first edge after
     * STIMER: the shift register loads at +234, not before */
    fresh();
    sent_n = 0;
    wr(-100, AUDCTL, 0x78); wr(-99, AUDF1, 228 - 7); wr(-98, AUDF2, 0);
    wr(0, STIMER, 0); wr(6, SKCTL, 0); wr(12, SKCTL, 0x63); wr(16, SEROUT, 0x4F);
    wr(20, IRQEN, SEROR);
    expect(!(rd(233, IRQST) & SEROC), "shift register loaded too early");
    expect(rd(233, IRQST) & SEROR, "SEROR too early");
    expect(rd(234, IRQST) & SEROC, "shift register loaded too late");
    expect(!(rd(234, IRQST) & SEROR) && irq_line, "SEROR comes with the load");
    wr(240, IRQEN, 0);
    expect(!irq_line, "SEROR acknowledged");
    int frame = 0x4F << 1 | 0x200, ok = 1;
    for (int c = 241; c < 234 + 4560; c++)
        ok &= line_at(c) == (frame >> ((c - 234) / 456) & 1);
    expect(ok, "the output line shows start bit, data and stop bit");
    expect(sent_n == 0, "the byte is out before its stop bit");
    expect(!(rd(234 + 4560, IRQST) & SEROC), "SEROC when the stop bit has been sent");
    expect(sent_n == 1 && sent_byte[0] == 0x4F && sent_bit[0] == 456 && sent_at[0] == T + 4794,
           "sio_byte_out: %d times, %02X, %d cycles per bit", sent_n, sent_byte[0], sent_bit[0]);
    expect(line_at(5000) == 1, "idle line");
    expect(pokey_serial_out_time() == 456, "pokey_serial_out_time %u", pokey_serial_out_time());

    /* three bytes in a row: SEROUT is refilled while the last one is sent */
    fresh();
    sent_n = 0;
    wr(-100, AUDCTL, 0x28); wr(-99, AUDF3, 0x28);
    wr(0, STIMER, 0); wr(4, SKCTL, 0); wr(8, SKCTL, 0x23); wr(10, SEROUT, 0x31); wr(11, IRQEN, SEROR);
    int load = 0x28 + 11 + 2;               /* first tick, two cycles later */
    irq_at("SEROR, byte 1", SEROR, load);
    ack(load + 10, SEROR);
    wr(load + 20, SEROUT, 0x55);
    irq_at("SEROR, byte 2", SEROR, load + 940);
    ack(load + 950, SEROR);
    wr(load + 960, SEROUT, 0xAA);
    wr(load + 970, SEROUT, 0xFE);           /* replaces it: not loaded yet */
    for (int c = load + 971; c < load + 1880; c += 7)
        expect(rd(c, IRQST) & SEROC, "SEROC between two bytes");
    irq_at("SEROR, byte 3", SEROR, load + 1880);
    expect(rd(load + 2819, IRQST) & SEROC, "SEROC early");
    expect(!(rd(load + 2820, IRQST) & SEROC), "SEROC after the last byte");
    expect(sent_n == 3 && sent_byte[0] == 0x31 && sent_byte[1] == 0x55 && sent_byte[2] == 0xFE
           && sent_bit[2] == 94 && sent_at[1] == T + (uint32_t)load + 1880, "three bytes (%d: %02X %02X %02X)",
           sent_n, sent_byte[0], sent_byte[1], sent_byte[2]);
    /* SEROC is level-triggered, whatever IRQEN says, and interrupts at once */
    wr(load + 2825, IRQEN, 0);
    expect(!irq_line, "SEROC is not enabled");
    wr(load + 2830, IRQEN, SEROC);
    expect(irq_line, "enabling SEROC while idle");
    wr(load + 2834, IRQEN, 0);
    expect(!irq_line && !(pokey_read(IRQST) & SEROC), "SEROC stays in IRQST when disabled");
    expect(events < 100000, "events");

    /* the shift register sleeps when idle, and keeps the clock's phase */
    events = 0;
    at(T + 1000000);
    expect(events == 0, "%lu events of an idle serial port", events);
    int next = load;
    while (next <= (int)(mach_clock - T))
        next += 94;
    pokey_write(SEROUT, 1);
    pokey_write(IRQEN, SEROR);
    irq_at("loaded at the next rising edge", SEROR, next);

    /* external clock: never loaded */
    fresh();
    wr(-100, SKCTL, 0); wr(-90, SKCTL, 3); wr(-80, IRQEN, SEROR);
    wr(0, SEROUT, 0x12);
    expect(rd(70000, IRQST) == 0xF7, "external clock: IRQST %02X", pokey_read(IRQST));
    expect(pokey_serial_out_time() == 0, "external clock has no bit time");

    /* init mode: the byte being sent and the one waiting are lost, the line stays */
    fresh();
    sent_n = 0;
    wr(-100, AUDCTL, 0x28); wr(-99, AUDF3, 0x28);
    wr(0, STIMER, 0); wr(4, SKCTL, 0); wr(8, SKCTL, 0x23); wr(10, SEROUT, 0x00);
    expect(rd(100, IRQST) & SEROC, "sending");
    wr(120, SEROUT, 0x77);
    expect(line_at(200) == 0, "sending a 0");
    wr(200, SKCTL, 0);
    expect(!(pokey_read(IRQST) & SEROC), "init mode ends the transmission");
    expect(pokey_serial_out() == 0, "init mode leaves the output line alone");
    wr(210, SEROUT, 0x66);
    wr(220, SKCTL, 0x23);
    at(T + 5000);
    expect(sent_n == 0 && !(pokey_read(IRQST) & SEROC), "nothing is sent after init mode");
    /* force break */
    wr(5000, SEROUT, 0xFF);
    wr(5300, SKCTL, 0xA3);
    expect(pokey_serial_out() == 0, "force break");
    wr(5400, SKCTL, 0x23);
    expect(pokey_serial_out() == 1, "force break ends");
    at(T + 8000);
    expect(sent_n == 0, "a byte with a break in it is not a byte");
    wr(8000, SEROUT, 0x21);
    at(T + 10000);
    expect(sent_n == 1 && sent_byte[0] == 0x21, "the next byte is good again");

    /* the clocking modes: time between two loads is 10 bits */
    static const struct { int skctl, audctl, f1, f2, f3, f4, bit; } m[] = {
        { 0x23, 0x78, 221, 0, 193, 1, 912 }, { 0x63, 0x78, 221, 0, 193, 1, 456 },
        { 0x23, 0x01, 0, 1, 0, 3, 912 },     { 0x63, 0x01, 0, 1, 0, 3, 456 },
        { 0x43, 0x01, 0, 1, 0, 3, 912 },     { 0x63, 0x00, 0, 99, 0, 0, 5600 },
    };
    for (unsigned k = 0; k < sizeof m / sizeof m[0]; k++) {
        fresh();
        sent_n = 0;
        wr(-100, SKCTL, 0); wr(-99, AUDCTL, m[k].audctl);
        wr(-98, AUDF1, m[k].f1); wr(-97, AUDF2, m[k].f2); wr(-96, AUDF3, m[k].f3); wr(-95, AUDF4, m[k].f4);
        wr(0, SKCTL, m[k].skctl); wr(4, STIMER, 0); wr(8, SEROUT, 1); wr(12, IRQEN, SEROR);
        int t = 13;
        while (rd(t, IRQST) & SEROR) t++;
        int first = t;
        ack(t + 1, SEROR);
        wr(t + 5, SEROUT, 2);
        t += 6;
        while (rd(t, IRQST) & SEROR) t++;
        expect(t - first == 10 * m[k].bit, "clocking mode %02X: %d cycles per bit, not %d",
               m[k].skctl, (t - first) / 10, m[k].bit);
        expect((int)pokey_serial_out_time() == m[k].bit, "pokey_serial_out_time %u", pokey_serial_out_time());
        expect(sent_n == 1 && sent_bit[0] == m[k].bit, "bit time told to the device: %d", sent_bit[0]);
    }
}

static void receiver(int skctl)             /* 19200 baud: 94 cycles per bit */
{
    fresh();
    wr(-200, AUDCTL, 0x28); wr(-199, AUDF3, 0x28); wr(-198, AUDF4, 0);
    wr(-197, SKCTL, 0); wr(-190, SKCTL, skctl); wr(-180, IRQEN, SIN);
    pokey_write(SKRES, 0);
    at(T);
}

static int receive(int byte, unsigned bit)
{
    receiver(0x13);
    pokey_serial_in((uint8_t)byte, bit);
    at(T + 1500);
    return (pokey_read(SKSTAT) & 0xE0) == 0xE0 && !(pokey_read(IRQST) & SIN) ? pokey_read(SERIN) : -1;
}

static void test_serial_in(void)
{
    receiver(0x13);
    expect(pokey_serial_in_time() == 94, "pokey_serial_in_time %u", pokey_serial_in_time());
    pokey_serial_in(0x43, 94);
    int frame = 0x43 << 1 | 0x200, ok = 1;
    for (int c = 1; c < 940; c++)
        ok &= (rd(c, SKSTAT) >> 4 & 1) == (frame >> (c / 94) & 1);
    expect(ok, "SKSTAT bit 4 shows the input line");
    /* the first half bit starts with the start bit: 51 cycles, then 47 each */
    receiver(0x13);
    pokey_serial_in(0x43, 94);
    expect(rd(52, SKSTAT) & 2, "busy too early");
    expect(!(rd(53, SKSTAT) & 2), "busy in the middle of the start bit");
    expect(!(rd(898, SKSTAT) & 2), "busy until the stop bit");
    expect(pokey_read(IRQST) & SIN, "SERIN too early");
    irq_at("SERIN", SIN, 899);
    expect(pokey_read(SERIN) == 0x43, "received %02X", pokey_read(SERIN));
    expect(rd(899, SKSTAT) & 2, "not busy after the stop bit");
    expect((pokey_read(SKSTAT) & 0xE0) == 0xE0, "no error");
    /* timer 4 ticks 19 times per byte, then stands still */
    receiver(0x13);
    wr(0, IRQEN, 4);
    pokey_serial_in(0x43, 94);
    int n = 0;
    for (int c = 1; c < 5000; c++)
        if (!(rd(c, IRQST) & 4)) {
            n++;
            expect(c == 51 + 47 * (n - 1), "timer 4 tick %d at %d", n, c);
            pokey_write(IRQEN, 0);
            pokey_write(IRQEN, 4);
        }
    expect(n == 19, "timer 4 ticked %d times", n);

    /* all bytes, and senders that are too fast or too slow */
    for (int b = 0; b < 256; b++)
        expect(receive(b, 94) == b, "byte %02X", b);
    for (unsigned bit = 90; bit <= 99; bit++)
        expect(receive(0x55, bit) == 0x55 && receive(0xAA, bit) == 0xAA, "%u cycles per bit", bit);
    expect(receive(0x55, 104) != 0x55 && receive(0x00, 104) == -1, "10%% too slow");
    expect(receive(0x55, 80) != 0x55, "15%% too fast");
    receiver(0x13);
    pokey_serial_in(0x00, 104);
    at(T + 1500);
    expect(!(pokey_read(SKSTAT) & 0x80), "framing error");
    expect(!(pokey_read(IRQST) & SIN), "SERIN in spite of a framing error");
    wr(1501, SKRES, 0);
    expect((pokey_read(SKSTAT) & 0xE0) == 0xE0, "SKRES clears the error bits");

    /* bytes without a pause, and an overrun */
    receiver(0x13);
    pokey_serial_in(0x11, 94);
    at(T + 940);
    pokey_serial_in(0x22, 94);
    at(T + 940 + 899);
    expect(pokey_read(SERIN) == 0x22, "2nd byte %02X", pokey_read(SERIN));
    expect(!(pokey_read(SKSTAT) & 0x20), "overrun");
    wr(1900, SKRES, 0);
    expect(pokey_read(SKSTAT) & 0x20, "SKRES clears the overrun");
    receiver(0x13);
    pokey_serial_in(0x11, 94);
    irq_at("SERIN, 1st byte", SIN, 899);
    ack(900, SIN);
    at(T + 940);
    pokey_serial_in(0x22, 94);
    irq_at("SERIN, 2nd byte", SIN, 940 + 899);
    expect((pokey_read(SKSTAT) & 0xE0) == 0xE0, "acknowledged: no overrun");
    expect(pokey_read(SERIN) == 0x22, "2nd byte");
    receiver(0x13);                         /* disabled: no interrupt, no overrun */
    wr(0, IRQEN, 0);
    pokey_serial_in(0x33, 94);
    at(T + 940);
    pokey_serial_in(0x44, 94);
    at(T + 2000);
    expect(pokey_read(IRQST) & SIN && (pokey_read(SKSTAT) & 0xE0) == 0xE0 && pokey_read(SERIN) == 0x44,
           "interrupt disabled");

    /* a break: zeros and framing errors as long as the line is low */
    receiver(0x13);
    pokey_serial_line(0);
    expect(!(pokey_read(SKSTAT) & 0x10), "break: the line");
    irq_at("break", SIN, 899);
    expect(pokey_read(SERIN) == 0 && !(pokey_read(SKSTAT) & 0x80), "break: a zero with a framing error");
    ack(900, SIN);
    irq_at("break, again", SIN, 899 + 940);
    ack(1840, SIN);
    at(T + 1880);
    pokey_serial_line(1);
    at(T + 4000);
    expect(pokey_read(SKSTAT) & 0x12, "break over");
    /* a raw bit stream from the cassette, 600 baud */
    fresh();
    wr(-100, AUDCTL, 0x28); wr(-99, AUDF3, 0xCC); wr(-98, AUDF4, 5); wr(-97, SKCTL, 0);
    wr(-90, SKCTL, 0x13); wr(-80, IRQEN, SIN);
    frame = 0xB5 << 1 | 0x200;
    for (int i = 0; i < 10; i++) {
        at(T + (uint32_t)(i * 2990));       /* the tape is 1% slow */
        pokey_serial_line(frame >> i & 1);
    }
    at(T + 30000);
    expect(!(pokey_read(IRQST) & SIN) && pokey_read(SERIN) == 0xB5, "cassette: %02X", pokey_read(SERIN));
    /* a glitch shorter than half a bit is not a start bit */
    receiver(0x13);
    pokey_serial_line(0);
    at(T + 20);
    pokey_serial_line(1);
    expect(rd(100, SKSTAT) & 2, "glitch: busy");
    at(T + 200);
    pokey_serial_in(0x5A, 94);
    irq_at("after a glitch", SIN, 200 + 899);
    expect(pokey_read(SERIN) == 0x5A, "after a glitch: %02X", pokey_read(SERIN));

    /* synchronous modes: timer 4 runs through, sampled at its second tick */
    receiver(0x23);
    wr(1, STIMER, 0);                       /* ticks at 52 + 47k, samples after odd ones */
    int sample = 1 + 0x28 + 11 + 2;
    wr(sample - 47 + 10, SKCTL, 3);         /* resets the clock's phase */
    wr(sample - 47 + 12, SKCTL, 0x23);      /* first sample one tick after the first */
    at(T + (uint32_t)sample);
    pokey_serial_in(0x96, 94);
    irq_at("synchronous", SIN, sample + 47 + 9 * 94);
    expect(pokey_read(SERIN) == 0x96, "synchronous: %02X", pokey_read(SERIN));
    /* external clock: nothing arrives, but the line can be read */
    receiver(0x03);
    pokey_serial_in(0x00, 94);
    expect(!(rd(50, SKSTAT) & 0x10) && (rd(50, SKSTAT) & 2), "external clock");
    expect(rd(2000, IRQST) & SIN, "external clock: no byte");
    expect(pokey_serial_in_time() == 0, "external clock has no bit time");
    /* init mode stops the receiver */
    receiver(0x13);
    pokey_serial_in(0x00, 94);
    expect(!(rd(300, SKSTAT) & 2), "receiving");
    wr(300, SKCTL, 0);
    expect(pokey_read(SKSTAT) & 2, "init mode ends it");
    expect(rd(2000, IRQST) & SIN, "init mode: no byte");
    /* the receiver is switched on in mid-byte: the next 0 looks like a start bit */
    receiver(0x03);
    pokey_serial_in(0x0F, 94);              /* 0 1111 0000 1 */
    wr(200, SKCTL, 0x13);
    expect(rd(470 + 52, SKSTAT) & 2, "joined in mid-byte, too early");
    expect(!(rd(470 + 53, SKSTAT) & 2), "joined in mid-byte");
}

static void test_async_timers(void)
{
    fresh();                                /* asynchronous mode stops timer 4 */
    wr(-100, AUDF4, 2);
    wr(0, STIMER, 0); wr(4, IRQEN, 4);
    expect(!(rd(200, IRQST) & 4), "timer 4");
    wr(200, IRQEN, 0); wr(204, SKCTL, 0x13); wr(208, STIMER, 0); wr(212, IRQEN, 4);
    expect(rd(100000, IRQST) & 4, "timer 4 in asynchronous mode");
    wr(100000, SKCTL, 3); wr(100004, IRQEN, 0); wr(100008, STIMER, 0); wr(100012, IRQEN, 4);
    expect(!(rd(100200, IRQST) & 4), "timer 4 after asynchronous mode");
    /* joined, 456 cycles: it starts again when asynchronous mode ends */
    fresh();
    wr(-100, AUDCTL, 0x28); wr(-99, AUDF3, 449 & 255); wr(-98, AUDF4, 449 >> 8);
    wr(0, STIMER, 0); wr(4, IRQEN, 4);
    irq_at("timer 3+4", 4, 449 + 11);
    ack(500, 4);
    wr(700, SKCTL, 0x13); wr(920, SKCTL, 3);
    irq_at("timer 3+4 restarted", 4, 920 + 449 + 11);
    ack(1400, 4);
    irq_at("timer 3+4, loop 2", 4, 920 + 449 + 11 + 456);
}

/* the output wired to the input, at several speeds */
static void test_loopback(void)
{
    static const int f[] = { 0, 8, 0x28, 0x5CC };
    for (unsigned k = 0; k < sizeof f / sizeof f[0]; k++) {
        int bit = 2 * (f[k] + 7), t, got = 0;
        uint8_t bytes[6] = { 0x00, 0xFF, 0x55, 0xA3, 0x01, 0x80 };
        fresh();
        sent_n = 0;
        wr(-100, AUDCTL, 0x78); wr(-99, AUDF1, f[k] & 255); wr(-98, AUDF2, f[k] >> 8);
        wr(-97, AUDF3, f[k] & 255); wr(-96, AUDF4, f[k] >> 8);
        wr(-95, SKCTL, 0); wr(-90, SKCTL, 0x73); wr(-85, STIMER, 0);
        wr(0, IRQEN, SEROR | SIN); wr(1, SEROUT, bytes[0]);
        int next = 1;
        for (t = 2; t < 80 * bit; t++) {
            at(T + (uint32_t)t);
            pokey_serial_line(pokey_serial_out());
            int st = pokey_read(IRQST);
            if (!(st & SEROR)) {
                pokey_write(IRQEN, SIN);
                pokey_write(IRQEN, SEROR | SIN);
                if (next < 6)
                    pokey_write(SEROUT, bytes[next++]);
            }
            if (!(st & SIN)) {
                expect(got < 6 && pokey_read(SERIN) == bytes[got], "loopback %d: byte %d is %02X",
                       f[k], got, pokey_read(SERIN));
                got++;
                pokey_write(IRQEN, SEROR);
                pokey_write(IRQEN, SEROR | SIN);
            }
        }
        expect(got == 6 && sent_n == 6, "loopback %d: %d of 6 bytes", f[k], got);
        expect((pokey_read(SKSTAT) & 0xE0) == 0xE0, "loopback %d: SKSTAT %02X", f[k], pokey_read(SKSTAT));
        expect(sent_bit[3] == bit, "loopback: %d cycles per bit", sent_bit[3]);
    }
}

/* two-tone mode with a byte going out: timer 2 runs during 0 bits only */
static void test_two_tone_out(void)
{
    fresh();
    wr(-100, SKCTL, 0x28); wr(-99, AUDCTL, 1);
    wr(-98, AUDF1, 0); wr(-97, AUDF2, 1); wr(-96, AUDF4, 15);
    wr(0, SKCTL, 0x2B); wr(8, STIMER, 0); wr(12, SEROUT, 0xFC); wr(20, IRQEN, 2);
    int space = 0, mark = 0;
    for (int t = 21; t < 192 * 114; t++)
        if (!(rd(t, IRQST) & 2)) {
            ack(t, 2);
            if (t < 112 * 114) space++; else mark++;
        }
    expect(space >= 45 && space <= 50, "two-tone: timer 2 fired %d times for 3 zeros", space);
    expect(mark == 0, "two-tone: timer 2 fired %d times for ones", mark);
}

/* ---- keyboard ------------------------------------------------------------- */

#define KEY 0x40
#define BRK 0x80
#define LINE 114

/* the cycle (after T, when init mode ended) in which pass n of the scan
 * looks at key c, as seen from the CPU */
static int look(int n, int c) { return 79 + 5 + (n * 64 + c) * LINE; }

static void keyboard(void)                  /* init mode ends at T */
{
    pokey_key_set(-1, 0, 0);
    init_at_T(0);
    pokey_frame();
    wr(-50, SKRES, 0);
}

static void press(int t, int code, int shift, int ctrl)     /* the switches themselves */
{
    at(T + (uint32_t)t);
    keys.code = (int8_t)code;
    keys.shift = (uint8_t)shift;
    keys.ctrl = (uint8_t)ctrl;
    scan_wake();
}

#define key_down() (!(pokey_read(SKSTAT) & 4))

static void test_keyboard(void)
{
    /* found in the first scan, confirmed in the second */
    static const int code[] = { 0x00, 0x01, 0x21, 0x30, 0x3F };
    for (unsigned k = 0; k < sizeof code / sizeof code[0]; k++) {
        int c = code[k];
        keyboard();
        press(-20, c, 0, 0);
        wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
        at(T + (uint32_t)look(1, c) - 1);
        expect(!key_down(), "key %02X down too early", c);
        irq_at("key", KEY, look(1, c));
        expect(pokey_read(KBCODE) == c && key_down(), "key %02X: KBCODE %02X", c, pokey_read(KBCODE));
        ack(look(1, c) + 10, KEY);
        at(T + (uint32_t)look(20, c));      /* held: no second interrupt */
        expect((pokey_read(IRQST) & KEY) && key_down(), "key %02X held", c);
        press(look(20, c) + 100, -1, 0, 0);
        at(T + (uint32_t)look(22, c) - 1);
        expect(key_down(), "key %02X released too early", c);
        at(T + (uint32_t)look(22, c));
        expect(!key_down(), "key %02X released", c);
        expect(pokey_read(KBCODE) == c, "KBCODE stays after the release");
    }
    /* bounces: seen in one scan only; missing in one scan only */
    keyboard();
    wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
    press(look(1, 0x21) - 50, 0x21, 0, 0);
    press(look(1, 0x21) + 50, -1, 0, 0);
    at(T + (uint32_t)look(5, 0));
    press(look(5, 0x10), 0x22, 0, 0);
    irq_at("after a bounce", KEY, look(6, 0x22));
    expect(pokey_read(KBCODE) == 0x22, "KBCODE after a bounce");
    press(look(7, 0x22) - 50, -1, 0, 0);
    press(look(7, 0x22) + 50, 0x22, 0, 0);
    at(T + (uint32_t)look(12, 0));
    expect(key_down(), "a short gap is no release");

    /* SHIFT and CONTROL are looked at with keys $10 and $00 */
    keyboard();
    wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
    press(look(0, 0x05), -1, 1, 0);
    expect(rd(look(0, 0x10) - 1, SKSTAT) & 8, "SHIFT too early");
    expect(!(rd(look(0, 0x10), SKSTAT) & 8), "SHIFT alone");
    expect(!key_down() && (pokey_read(IRQST) & KEY), "SHIFT is not a key");
    press(look(3, 0), 0x2A, 1, 0);
    irq_at("SHIFT+E", KEY, look(4, 0x2A));
    expect(pokey_read(KBCODE) == 0x6A, "SHIFT+E: %02X", pokey_read(KBCODE));
    press(look(5, 0), 0x2A, 0, 1);
    expect(rd(look(7, 0), SKSTAT) & 8, "SHIFT released");
    expect(pokey_read(KBCODE) == 0x6A, "KBCODE does not follow SHIFT");
    press(look(8, 0), -1, 0, 1);
    press(look(12, 0) - 50, 0x2A, 0, 1);
    ack(look(12, 0) + 20, KEY);
    irq_at("CTRL+E", KEY, look(13, 0x2A));
    expect(pokey_read(KBCODE) == 0xAA, "CTRL+E: %02X", pokey_read(KBCODE));

    /* CONTROL+SHIFT and a key of their rows: a phantom key, so nothing */
    for (int c = 0; c < 0x40; c++) {
        keyboard();
        wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
        press(10, c, 1, 1);
        int got = !(rd(look(6, 0), IRQST) & KEY), want = (c & 0x28) != 0;
        expect(got == want && (!want || pokey_read(KBCODE) == (c | 0xC0)),
               "CTRL+SHIFT+%02X: %s", c, got ? "found" : "not found");
    }

    /* a second key while the interrupt is pending: overrun */
    keyboard();
    wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
    press(10, 0x11, 0, 0);
    irq_at("1st key", KEY, look(1, 0x11));
    press(look(2, 0), -1, 0, 0);
    press(look(6, 0) - 50, 0x12, 0, 0);
    at(T + (uint32_t)look(7, 0x12) - 1);
    expect(pokey_read(KBCODE) == 0x11 && (pokey_read(SKSTAT) & 0x40), "before the overrun");
    at(T + (uint32_t)look(7, 0x12));
    expect(pokey_read(KBCODE) == 0x12 && !(pokey_read(SKSTAT) & 0x40), "overrun");
    wr(look(8, 0), SKRES, 0);
    expect(pokey_read(SKSTAT) & 0x40, "SKRES clears the overrun");

    /* without debouncing a single key is never found; without the scan nothing is */
    keyboard();
    wr(0, SKCTL, 2); wr(4, IRQEN, KEY | BRK);
    press(10, 0x11, 0, 0);
    expect(rd(look(6, 0), IRQST) & KEY, "debounce disabled");
    wr(look(6, 1), SKCTL, 3);
    at(T + (uint32_t)look(9, 0));
    expect(key_down(), "debounce enabled again");
    wr(look(9, 1), SKCTL, 1);
    expect(!key_down() && pokey_read(KBCODE) == 0x11, "scan disabled");
    pokey_break();
    pokey_frame();
    expect(rd(look(12, 0), IRQST) & BRK, "BREAK without the scan");
    wr(look(12, 1), SKCTL, 3);
    pokey_frame();
    expect(rd(look(15, 0), IRQST) & BRK, "BREAK without the scan is forgotten");

    /* BREAK: once per press, at key $30 */
    keyboard();
    wr(0, SKCTL, 3); wr(4, IRQEN, BRK);
    at(T + 10);
    pokey_break();
    expect(pokey_key_pending() == 1, "BREAK pending");
    pokey_frame();
    expect(!pokey_key_pending(), "BREAK not pending");
    irq_at("BREAK", BRK, look(0, 0x30));
    ack(look(0, 0x31), BRK);
    expect(rd(look(8, 0), IRQST) & BRK, "BREAK once");
    expect(!key_down(), "BREAK is not a key");
    pokey_break();
    pokey_frame();
    irq_at("BREAK again", BRK, look(8, 0x30));
    keyboard();                             /* disabled: lost */
    wr(0, SKCTL, 3);
    at(T + 10);
    pokey_break();
    pokey_frame();
    wr(look(0, 0x31), IRQEN, BRK);
    expect(rd(look(4, 0), IRQST) & BRK, "BREAK is not remembered");

    events = 0;                             /* nothing pressed: no scan */
    at(mach_clock + 1000000);
    expect(events == 0, "%lu events of an idle keyboard", events);
}

/* ---- the PC's keys -------------------------------------------------------- */

static int got[300], got_n;                 /* what the keyboard interrupt found */
static int down_lines, up_lines;            /* since the key was pressed, released */

static void lines(int n)                    /* n scan lines of a machine with an OS */
{
    for (; n > 0; n--) {
        static int in_frame;
        at(mach_clock + LINE);
        if (++in_frame >= 312) {
            in_frame = 0;
            pokey_frame();
        }
        if (!(pokey_read(IRQST) & KEY)) {
            expect(key_down(), "key found, but SKSTAT says none");
            if (got_n < (int)(sizeof got / sizeof got[0]))
                got[got_n++] = pokey_read(KBCODE);
            pokey_write(IRQEN, 0);
            pokey_write(IRQEN, KEY);
        }
        down_lines = key_down() ? down_lines + 1 : 0;
        up_lines = key_down() ? 0 : up_lines + 1;
    }
}

static void frames(int n) { lines(n * 312); }

static void pc_keyboard(void)
{
    keyboard();
    wr(0, SKCTL, 3); wr(4, IRQEN, KEY);
    got_n = 0;
    frames(1);
}

static void found(const char *what, const uint8_t *want, int n)
{
    expect(got_n == n, "%s: %d keys found, not %d", what, got_n, n);
    for (int i = 0; i < n && i < got_n; i++)
        expect(got[i] == want[i], "%s: key %d is %02X, not %02X", what, i, got[i], want[i]);
    got_n = 0;
}
#define found_keys(what, ...) do { const uint8_t w_[] = { __VA_ARGS__ }; found(what, w_, sizeof w_); } while (0)

static void test_pc_keys(void)
{
    /* held is held */
    pc_keyboard();
    pokey_key_set(0x15, 0, 0);
    expect(pokey_key_pending() == 1, "pending");
    frames(2);
    expect(key_down() && !pokey_key_pending(), "pressed");
    for (int f = 0; f < 100; f++) {
        pokey_key_set(0x15, 0, 0);          /* the PC repeats it */
        frames(1);
        expect(key_down(), "held, frame %d", f);
    }
    pokey_key_set(-1, 0, 0);
    frames(2);
    expect(!key_down(), "released");
    found_keys("a held key", 0x15);

    /* between two frames: a short press, and the same key twice */
    pokey_key_set(0x15, 0, 0);
    pokey_key_set(-1, 0, 0);
    frames(8);
    pokey_key_set(0x15, 0, 0);
    pokey_key_set(-1, 0, 0);
    pokey_key_set(0x15, 0, 0);
    pokey_key_set(-1, 0, 0);
    frames(12);
    found_keys("short presses", 0x15, 0x15, 0x15);

    /* the next key is pressed before the last one is released */
    pokey_key_set(0x2A, 0, 0);
    pokey_key_set(0x12, 0, 0);
    pokey_key_set(0x3A, 0, 0);
    frames(3);
    expect(key_down(), "the last one is held");
    found_keys("rolling", 0x2A, 0x12, 0x3A);
    frames(10);
    expect(key_down(), "... and stays so");
    pokey_key_set(-1, 0, 0);
    frames(3);

    /* SHIFT belongs to the key it was pressed with, and is seen by itself */
    pokey_key_set(-1, 1, 0);
    frames(2);
    expect(!(pokey_read(SKSTAT) & 8) && !key_down(), "SHIFT held");
    pokey_key_set(0x0D, 1, 0);
    pokey_key_set(-1, 1, 0);
    pokey_key_set(-1, 0, 0);
    pokey_key_set(0x0D, 0, 0);
    pokey_key_set(-1, 0, 0);
    pokey_key_set(0x0D, 0, 1);
    pokey_key_set(-1, 0, 1);
    pokey_key_set(-1, 0, 0);
    frames(12);
    expect(pokey_read(SKSTAT) & 8, "SHIFT released");
    found_keys("SHIFT and CONTROL", 0x4D, 0x0D, 0x8D);
    pokey_key_set(0x0D, 0, 0);              /* while a key is held */
    frames(4);
    pokey_key_set(0x0D, 1, 0);
    frames(2);
    expect(!(pokey_read(SKSTAT) & 8) && key_down(), "SHIFT with a held key");
    found_keys("SHIFT is not a new key", 0x0D);
    pokey_key_set(-1, 0, 0);
    frames(4);

    /* keys that cannot be found (CONTROL+SHIFT and a key of their rows) do
     * not stop the rest */
    pokey_key_set(0x00, 1, 1);
    pokey_key_set(-1, 0, 0);
    pokey_key_set(0x21, 0, 0);
    pokey_key_set(-1, 0, 0);
    frames(8);
    found_keys("after a phantom", 0x21);

    /* too much at once: some is lost, but not the end */
    for (int i = 0; i < 100; i++) {
        pokey_key_set(i % 64, 0, 0);
        pokey_key_set(-1, 0, 0);
    }
    pokey_key_set(0x08, 0, 0);
    frames(40);
    expect(got_n > 10 && got[got_n - 1] == 0x08 && key_down(), "an overflow: %d keys", got_n);
    pokey_key_set(-1, 0, 0);
    frames(4);
    expect(!key_down(), "released after an overflow");

    /* nobody scans the keyboard: keys get lost, and nothing is pending */
    got_n = 0;
    pokey_write(SKCTL, 1);
    pokey_key_set(0x08, 0, 0);
    pokey_key_set(-1, 0, 0);
    pokey_key(0x15);
    frames(1);
    expect(!pokey_key_pending(), "pending for ever");
    pokey_write(SKCTL, 3);
    frames(4);
    found("scan disabled", 0, 0);
    pokey_write(SKCTL, 1);
    pokey_key_set(0x08, 0, 0);
    frames(2);
    pokey_write(SKCTL, 3);                  /* except what is still held */
    frames(2);
    found_keys("held when the scan begins", 0x08);
    pokey_write(SKCTL, 0);                  /* a short pause does not disturb the queue */
    pokey_key(0x15);
    pokey_write(SKCTL, 3);
    frames(6);
    found_keys("a short pause", 0x08, 0x15);

    /* a key held during a reset has no effect until it is pressed again */
    pokey_key_set(0x08, 0, 0);
    frames(3);
    got_n = 0;
    pokey_reset();
    pokey_write(IRQEN, KEY);
    for (int f = 0; f < 5; f++) {
        pokey_key_set(0x08, 0, 0);
        frames(1);
    }
    expect(!key_down(), "held during a reset");
    pokey_key_set(-1, 0, 0);
    pokey_key_set(0x08, 0, 0);
    pokey_key_set(-1, 0, 0);
    frames(5);
    found_keys("after a reset", 0x08);

    /* typed keys: as fast as the scan allows, not lost, not doubled */
    static const uint8_t text[] = { 0x39, 0x2A, 0x40, 0x00, 0x08, 0x0C, 0x8D, 0xFF, 0x21 };
    pc_keyboard();
    for (unsigned i = 0; i < sizeof text; i++)
        pokey_key(text[i]);
    expect(pokey_key_pending() == sizeof text, "%d pending", pokey_key_pending());
    frames(10);
    found("typed keys", text, sizeof text);
    expect(!pokey_key_pending(), "pending");
    frames(2);
    expect(!key_down(), "typed keys are released");
    pokey_key(0x21);                        /* the same key twice: up for 4 frames */
    pokey_key(0x21);
    while (got_n < 1) lines(1);
    while (key_down()) lines(1);
    int up = 0;
    while (got_n < 2 && up < 5000) up += !key_down(), lines(1);
    expect(up > 3 * 312 && up < 5 * 312, "the same key again after %d lines", up);
    frames(3);
    got_n = 0;
    pokey_key(0x21);                        /* a lone key is held for a while */
    while (got_n < 1) lines(1);
    int down = 0;
    while (key_down()) down++, lines(1);
    expect(down > 312 && down < 3 * 312, "a typed key is down for %d lines", down);

    /* a fast typist, 200 times: presses, rolls, SHIFT, frames now and then */
    pc_keyboard();
    uint8_t want[300];
    int n = 0, held = -1, shift = 0;
    for (int i = 0; i < 600; i++) {
        switch (rnd(4)) {
        case 0:
            shift = !shift;
            pokey_key_set(held, shift, 0);
            break;
        case 1:
            held = -1;
            pokey_key_set(held, shift, 0);
            break;
        default: {
            int c = (int)rnd(6) * 9;        /* often the same one */
            if (c == held)
                break;
            held = c;
            pokey_key_set(held, shift, 0);
            want[n++] = (uint8_t)(c | shift << 6);
            break;
        }
        }
        lines((int)rnd(400));
        for (int w = 0; pokey_key_pending() > 8; w++) {
            expect(w < 1000, "the queue does not move");
            frames(1);
        }
        if (n == sizeof want || i == 599) {
            frames(60);
            found("a fast typist", want, n);
            n = 0;
        }
    }
    pokey_key_set(-1, 0, 0);
    frames(5);
    expect(!key_down(), "the typist has gone");
    events = 0;                             /* nothing pressed: no scan */
    at(mach_clock + 1000000);
    expect(events == 0, "%lu events of an idle keyboard", events);
}

/* ---- paddles -------------------------------------------------------------- */

#define POT0 0
#define ALLPOT 8

static void test_pots(void)
{
    for (int i = 0; i < 8; i++)
        pokey_set_pot(i, 228);
    fresh();
    expect(pokey_read(POT0) == 228 && pokey_read(ALLPOT) == 0, "paddles at rest");
    /* the count moves at 81 + 114n after init mode */
    static const int val[8] = { 0, 1, 5, 100, 227, 228, 1000, 64 };
    for (int i = 0; i < 8; i++)
        pokey_set_pot(i, val[i]);
    init_at_T(0);
    wr(0, SKCTL, 3);
    wr(40, POTGO, 0);
    expect(rd(41, ALLPOT) == 0xFE, "ALLPOT after POTGO %02X", pokey_read(ALLPOT));
    expect(rd(80, 7) == 0 && rd(81, 7) == 0 && rd(82, 7) == 1, "the first increment");
    for (int n = 1; n < 60; n++) {
        int t = 81 + 114 * n;
        expect(rd(t - 1, 5) == n, "count before increment %d", n);
        expect(rd(t, 5) == (n & (n + 1)), "count while incremented");
        expect(rd(t + 1, 5) == n + 1, "count after increment %d", n);
    }
    int end = 81 + 227 * 114;
    expect(rd(end - 1, 5) == 227 && rd(end, 5) == 0xE0 && rd(end + 1, 5) == 0xE4, "the last increment");
    expect(rd(end + 1, ALLPOT) == 0x60, "ALLPOT at the end %02X", pokey_read(ALLPOT));
    expect(rd(end + 2, ALLPOT) == 0 && rd(end + 2, 5) == 228, "the end");
    for (int i = 0; i < 8; i++)
        expect(pokey_read(i) == (val[i] > 228 ? 228 : val[i]), "paddle %d: %d, not %d", i, pokey_read(i), val[i]);
    /* at any phase of the clock the same values come */
    for (int d = 0; d < 114; d += 5) {
        wr(40000 + 40000 * d, POTGO, 0);
        at(mach_clock + 100 * 114 + 60);
        expect(pokey_read(3) == 100 || pokey_read(ALLPOT) & 8, "paddle 3 early");
        at(mach_clock + 30000);
        for (int i = 0; i < 8; i++)
            expect(pokey_read(i) == (val[i] > 228 ? 228 : val[i]), "phase %d, paddle %d: %d", d, i, pokey_read(i));
    }
    /* ALLPOT: each bit goes off with its paddle */
    init_at_T(0);
    wr(0, SKCTL, 3);
    wr(40, POTGO, 0);
    for (int l = 2; l < 226; l++) {
        int want = 0;
        for (int i = 0; i < 8; i++)
            want |= (val[i] > l) << i;
        expect(rd(81 + 114 * l, ALLPOT) == (want | (val[5] > l) << 5), "ALLPOT in line %d", l);
    }

    /* fast scan: the count runs with the machine clock */
    static const uint8_t seq[17] = { 0x00, 0x00, 0x00, 0x02, 0x00, 0x04, 0x04, 0x06, 0x00, 0x08,
                                     0x08, 0x0A, 0x08, 0x0C, 0x0C, 0x0E, 0x00 };
    fresh();
    wr(-10, SKCTL, 7);
    wr(0, POTGO, 0);
    for (int t = 1; t <= 17; t++)
        expect(rd(t, 5) == seq[t - 1], "fast scan, +%d: %02X", t, pokey_read(5));
    expect(rd(230, ALLPOT) & 0x20, "fast scan ended too early");
    expect(rd(231, ALLPOT) == 0 && rd(231, 5) == 229, "fast scan: the end (%d)", pokey_read(5));
    /* filling since cycle -10: paddle positions 0 and 1 are half and 1.5 lines */
    expect(pokey_read(0) == 46 && pokey_read(1) == 160 && pokey_read(2) == 229,
           "fast scan: %d %d %d", pokey_read(0), pokey_read(1), pokey_read(2));
    /* the capacitors stay full: only those still charging are counted again */
    int was = pokey_read(1);
    wr(400, POTGO, 0);
    expect(rd(401, ALLPOT) == 0xFC, "fast scan again %02X", pokey_read(ALLPOT));
    expect(pokey_read(1) == was, "a full capacitor keeps its count");
    /* init mode does not stop the fast scan, but the slow one */
    fresh();
    wr(-10, SKCTL, 4);
    wr(0, POTGO, 0);
    expect(rd(231, ALLPOT) == 0, "fast scan in init mode");
    init_at_T(0);
    wr(0, SKCTL, 3);
    wr(40, POTGO, 0);
    wr(81 + 114 * 9 + 50, SKCTL, 0);
    expect(rd(81 + 114 * 50, 5) == 10, "slow scan in init mode: %d", pokey_read(5));
    wr(100000, SKCTL, 3);
    expect(rd(100000 + 81, 5) == (10 & 11) && rd(100000 + 82, 5) == 11, "the slow scan goes on");
    /* POTGO again after 60 lines: the capacitors go on filling */
    init_at_T(0);
    wr(0, SKCTL, 3);
    wr(40, POTGO, 0);
    wr(40 + 114 * 60, POTGO, 0);
    at(T + 60000);
    expect(pokey_read(3) == 40, "truncated scan: %d", pokey_read(3));
    expect(pokey_read(2) == 5, "a full paddle keeps its value: %d", pokey_read(2));
    events = 0;
    pokey_write(POTGO, 0);
    at(mach_clock + 100000);
    expect(events == 0, "a paddle scan costs %lu events", events);
    for (int i = 0; i < 8; i++)
        pokey_set_pot(i, 228);
}

int main(void)
{
    mach_clock = 0xFFFFF000u;               /* the clock wraps in the middle */
    test_timers();
    test_slow_clocks();
    test_two_tone();
    test_irq();
    test_poly();
    test_serial_out();
    test_serial_in();
    test_async_timers();
    test_loopback();
    test_two_tone_out();
    test_keyboard();
    test_pc_keys();
    test_pots();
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
