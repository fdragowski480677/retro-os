/* bus.h - the memory bus, as the CPU drives it: one call per cycle.
 *
 * mach_clock counts cycles. Nearly all of them are the CPU's and nothing
 * else happens in them, so the code here does only the memory access;
 * mach_next is the next cycle in which ANTIC or an event has work, and
 * machine.c takes over there.
 *
 * Every 256-byte page is memory that can be accessed directly, or a null
 * pointer: hardware registers, or ROM that is written to. */
#ifndef BUS_H
#define BUS_H
#include <stdint.h>

extern uint32_t mach_clock, mach_next;
extern const uint8_t *mach_rd[256];
extern uint8_t *mach_wr[256];
extern uint8_t mach_bus;                /* the last byte on the data bus */

void mach_wait_read(uint16_t a, int last);  /* the cycles until the CPU gets its turn */
void mach_wait_write(void);
uint8_t mach_io_read(uint16_t a);
void mach_io_write(uint16_t a, uint8_t v);
void mach_reschedule(void);             /* antic_next has changed */

static inline uint8_t bus_rd(uint16_t a, int last)
{
    if (++mach_clock == mach_next)
        mach_wait_read(a, last);
    const uint8_t *page = mach_rd[a >> 8];
    return mach_bus = page ? page[a & 0xFF] : mach_io_read(a);
}

static inline uint8_t cpu_read(uint16_t a)      { return bus_rd(a, 0); }
/* the last cycle of an instruction: see mach_wait_read() */
static inline uint8_t cpu_read_last(uint16_t a) { return bus_rd(a, 1); }

static inline void cpu_write(uint16_t a, uint8_t v)
{
    if (++mach_clock == mach_next)
        mach_wait_write();
    uint8_t *page = mach_wr[a >> 8];
    mach_bus = v;
    if (page)
        page[a & 0xFF] = v;
    else
        mach_io_write(a, v);
}

#endif
