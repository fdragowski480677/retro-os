/* timer.c - the 8253/8254 PIT, programmed to interrupt 1000 times a second.
 * Every 20th tick is our "vertical blank" (50 Hz, like a PAL Atari). */
#include "arch.h"
#include "idt.h"
#include "io.h"
#include "memmap.h"
#include "sound.h"

#define PIT_HZ  1193182u
#define TICK_HZ 1000u

static volatile uint32_t ticks;
static unsigned vbi_divider;

uint32_t timer_ticks(void)
{
    return ticks;
}

static void timer_irq(struct regs *r)
{
    (void)r;
    ticks++;
    sound_tick(ticks);
    if (++vbi_divider == TICK_HZ / 50) {
        vbi_divider = 0;
        memmap_vbi();
    }
}

void timer_init(void)
{
    uint32_t div = PIT_HZ / TICK_HZ;
    outb(0x43, 0x36);                   /* channel 0, lo/hi byte, rate generator */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
    irq_install(0, timer_irq);
}
