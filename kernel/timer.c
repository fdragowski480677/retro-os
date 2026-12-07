/* timer.c - the 8253/8254 PIT, programmed to interrupt 1000 times a second.
 * The machine's frames are counted from it (machine.c). */
#include "arch.h"
#include "idt.h"
#include "io.h"
#include "sb.h"
#include "sound.h"

#define PIT_HZ  1193182u
#define TICK_HZ 1000u

static volatile uint32_t ticks;

uint32_t timer_ticks(void)
{
    return ticks;
}

static void timer_irq(struct regs *r)
{
    (void)r;
    ticks++;
    sound_tick(ticks);
    sb_tick();
}

void timer_init(void)
{
    uint32_t div = PIT_HZ / TICK_HZ;
    outb(0x43, 0x36);                   /* channel 0, lo/hi byte, rate generator */
    outb(0x40, div & 0xFF);
    outb(0x40, (div >> 8) & 0xFF);
    irq_install(0, timer_irq);
}
