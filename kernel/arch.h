/* arch.h - machine-level services (implemented differently in host/sim.c). */
#ifndef ARCH_H
#define ARCH_H
#include <stdint.h>

void timer_init(void);
uint32_t timer_ticks(void);            /* milliseconds since boot */
void system_reboot(void) __attribute__((noreturn));

#endif
