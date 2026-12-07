/* arch.h - machine-level services (implemented differently in host/sim.c). */
#ifndef ARCH_H
#define ARCH_H
#include <stdint.h>

void timer_init(void);
uint32_t timer_ticks(void);            /* milliseconds since boot */
void delay_ms(uint32_t ms);            /* machine time passes (machine.c); RESET still works */

#endif
