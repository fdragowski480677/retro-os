/* timer.c - the 8253/8254 PIT, programmed to interrupt about 1000 times a
 * second, and a microsecond clock.
 *
 * timer_us() reads the CPU's time stamp counter where it runs at a constant
 * rate, calibrated against the PIT at boot; elsewhere (older CPUs, most
 * virtual machines) the PIT itself: interrupts counted, plus how far the
 * counter has got since the last one. Both are exact to a few microseconds,
 * which the 49.86 frames a second of a PAL Atari need. */
#include "arch.h"
#include "audio.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "memmap.h"
#include "sound.h"

#define PIT_HZ  1193182u
#define DIV     1193u           /* PIT_HZ / 1000, rounded: 1000.15 interrupts a second */

static volatile uint32_t ticks;
static unsigned vbi_divider;
static int use_tsc;
static uint64_t tsc_start;
static uint32_t tsc_khz;        /* time stamp counter ticks per millisecond */

uint32_t timer_ticks(void)
{
    return ticks;
}

/* the PIT: interrupts so far, and the count since the last one */
static uint32_t pit_us(void)
{
    uint32_t flags = irq_save();
    outb(0x43, 0x00);                   /* latch channel 0 */
    uint32_t count = inb(0x40);
    count |= (uint32_t)inb(0x40) << 8;
    uint32_t t = ticks;
    outb(0x20, 0x0A);                   /* OCW3: read the master PIC's IRR */
    int pending = inb(0x20) & 1;
    irq_restore(flags);
    if (pending && count > DIV / 2)     /* it wrapped; its interrupt has not run */
        t++;
    uint64_t pit = (uint64_t)t * DIV + (DIV - count);
    return (uint32_t)(pit * 1000000u / PIT_HZ);
}

static uint64_t rdtsc(void)
{
    uint32_t lo, hi;
    __asm__ volatile ("rdtsc" : "=a"(lo), "=d"(hi));
    return (uint64_t)hi << 32 | lo;
}

uint32_t timer_us(void)
{
    if (use_tsc)
        return (uint32_t)((rdtsc() - tsc_start) * 1000u / tsc_khz);
    return pit_us();
}

static void cpuid(uint32_t leaf, uint32_t r[4])
{
    __asm__ volatile ("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}

/* Is there a time stamp counter whose rate never changes ("invariant")?
 * Only then may it measure time: others slow down with the CPU. */
static int invariant_tsc(void)
{
    uint32_t a, b, r[4];
    __asm__ volatile ("pushfl; popl %0; movl %0, %1; xorl $0x200000, %0;"
                      "pushl %0; popfl; pushfl; popl %0; pushl %1; popfl"
                      : "=&r"(a), "=&r"(b));
    if (!((a ^ b) & 0x200000))          /* the ID flag sticks: no CPUID */
        return 0;
    cpuid(1, r);
    if (!(r[3] & 0x10))                 /* no TSC at all */
        return 0;
    cpuid(0x80000000u, r);
    if (r[0] < 0x80000007u)
        return 0;
    cpuid(0x80000007u, r);
    return (r[3] >> 8) & 1;
}

/* Count TSC ticks while PIT channel 2 counts down 50 ms. Channel 2 is the
 * speaker's, but it can be read through port 0x61 without interrupts. */
static void calibrate_tsc(void)
{
    uint32_t n = PIT_HZ / 20;
    uint8_t keep = inb(0x61);
    outb(0x61, (uint8_t)((keep & 0xFC) | 1));   /* gate on, speaker off */
    outb(0x43, 0xB0);                   /* channel 2, mode 0, lo/hi */
    outb(0x42, n & 0xFF);
    outb(0x42, n >> 8);
    uint64_t t0 = rdtsc();
    uint32_t spins = 0;
    while (!(inb(0x61) & 0x20) && ++spins < 50000000u)
        ;
    uint64_t t1 = rdtsc();
    outb(0x61, keep);
    uint64_t khz = (t1 - t0) / 50;
    if (spins < 50000000u && khz > 10000 && khz < 20000000) {
        tsc_khz = (uint32_t)khz;
        tsc_start = rdtsc();
        use_tsc = 1;
    }
}

static void timer_irq(struct regs *r)
{
    (void)r;
    ticks++;
    sound_tick(ticks);
    audio_tick();
    if (++vbi_divider == 20) {          /* BASIC's 50 Hz clock */
        vbi_divider = 0;
        memmap_vbi();
    }
}

void timer_init(void)
{
    outb(0x43, 0x34);                   /* channel 0, lo/hi byte, rate generator */
    outb(0x40, DIV & 0xFF);
    outb(0x40, (DIV >> 8) & 0xFF);
    if (invariant_tsc())
        calibrate_tsc();
    irq_install(0, timer_irq);
}

void delay_ms(uint32_t ms)
{
    uint32_t end = ticks + ms;
    while ((int32_t)(ticks - end) < 0)
        kbd_idle();
}
