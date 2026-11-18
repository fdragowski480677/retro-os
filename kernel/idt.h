/* idt.h - interrupts: CPU exceptions (0-31) and hardware IRQs (32-47). */
#ifndef IDT_H
#define IDT_H
#include <stdint.h>

/* What isr.S pushes on the stack before calling isr_handler(). */
struct regs {
    uint32_t gs, fs, es, ds;
    uint32_t edi, esi, ebp, esp_unused, ebx, edx, ecx, eax;   /* pusha */
    uint32_t int_no, err_code;
    uint32_t eip, cs, eflags;                                  /* pushed by the CPU */
};

typedef void (*irq_handler_t)(struct regs *r);

void idt_init(void);
void irq_install(int irq, irq_handler_t handler);

#endif
