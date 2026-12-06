/* arch.h - machine-level services (implemented differently in host/sim.c). */
#ifndef ARCH_H
#define ARCH_H
#include <stdint.h>

void timer_init(void);
uint32_t timer_ticks(void);            /* milliseconds since boot */
uint32_t timer_us(void);               /* microseconds; wraps after 71 minutes */
void delay_ms(uint32_t ms);            /* waits; RESET still works */

/* RESET key: 1 = warm start (program kept), 2 = power off/on. */
void os_reset(int how) __attribute__((noreturn));
void os_check_reset(void);

#endif
