/* idt.c - Interrupt Descriptor Table and the 8259 PIC.
 *
 * The BIOS wires the PIC so hardware IRQs 0-7 arrive as interrupts 8-15,
 * which in protected mode collide with CPU exceptions. So we "remap" the
 * PIC to deliver IRQ 0-15 as interrupts 32-47. */
#include "idt.h"
#include "io.h"
#include "lib.h"
#include "atari.h"
#include "editor.h"
#include "machine.h"

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  zero;
    uint8_t  flags;
    uint16_t offset_high;
} __attribute__((packed));

struct idt_pointer {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry idt[256];
static irq_handler_t irq_handlers[16];
extern uint32_t isr_stub_table[48];    /* isr.S */

#define PIC1_CMD   0x20
#define PIC1_DATA  0x21
#define PIC2_CMD   0xA0
#define PIC2_DATA  0xA1
#define PIC_EOI    0x20

static void set_gate(int n, uint32_t handler)
{
    idt[n].offset_low  = handler & 0xFFFF;
    idt[n].selector    = 0x08;          /* kernel code segment (see boot.S GDT) */
    idt[n].zero        = 0;
    idt[n].flags       = 0x8E;          /* present, ring 0, 32-bit interrupt gate */
    idt[n].offset_high = handler >> 16;
}

static void pic_remap(void)
{
    outb(PIC1_CMD, 0x11);  io_wait();   /* ICW1: initialise, expect ICW4 */
    outb(PIC2_CMD, 0x11);  io_wait();
    outb(PIC1_DATA, 32);   io_wait();   /* ICW2: master vectors 32-39 */
    outb(PIC2_DATA, 40);   io_wait();   /*       slave vectors 40-47  */
    outb(PIC1_DATA, 4);    io_wait();   /* ICW3: slave on IRQ 2       */
    outb(PIC2_DATA, 2);    io_wait();
    outb(PIC1_DATA, 0x01); io_wait();   /* ICW4: 8086 mode            */
    outb(PIC2_DATA, 0x01); io_wait();
    outb(PIC1_DATA, 0xFC);              /* unmask IRQ0 (timer), IRQ1 (keyboard) */
    outb(PIC2_DATA, 0xFF);
}

void idt_init(void)
{
    for (int i = 0; i < 48; i++)
        set_gate(i, isr_stub_table[i]);
    pic_remap();
    struct idt_pointer p = { sizeof idt - 1, (uint32_t)idt };
    __asm__ volatile ("lidt %0" : : "m"(p));
}

void irq_install(int irq, irq_handler_t handler)
{
    irq_handlers[irq] = handler;
}

static const char *const exception_names[32] = {
    "DIVIDE ERROR", "DEBUG", "NMI", "BREAKPOINT", "OVERFLOW", "BOUND RANGE",
    "INVALID OPCODE", "NO FPU", "DOUBLE FAULT", "FPU SEGMENT", "BAD TSS",
    "SEGMENT NOT PRESENT", "STACK FAULT", "GENERAL PROTECTION", "PAGE FAULT",
    "RESERVED", "FPU ERROR", "ALIGNMENT CHECK", "MACHINE CHECK", "SIMD FPU",
    "VIRTUALIZATION", "CONTROL PROTECTION", "RESERVED", "RESERVED", "RESERVED",
    "RESERVED", "RESERVED", "RESERVED", "RESERVED", "RESERVED", "SECURITY",
    "RESERVED",
};

/* A CPU exception in the kernel is fatal: paint the screen red and stop. */
static void say(const char *t)
{
    for (; *t; t++)
        e_put(*t == '\n' ? A_EOL : (uint8_t)*t);
}

static void __attribute__((noreturn)) panic(struct regs *r)
{
    char buf[12];
    vmem[COLOR1] = 0x0E;
    vmem[COLOR2] = 0x34;
    vmem[COLOR4] = 0x34;
    vmem[CRSINH] = 1;
    say("\n\nSYSTEM ERROR ");
    say(fmt_int(buf, (int32_t)r->int_no));
    say(": ");
    say(exception_names[r->int_no & 31]);
    say("\nEIP=$");
    say(fmt_hex(buf, r->eip, 8));
    say(" ERR=$");
    say(fmt_hex(buf, r->err_code, 4));
    say("\n\nSYSTEM HALTED - PRESS RESET\n");
    for (;;)                                /* the machine goes on drawing, and RESET works */
        machine_idle();
}

/* Called from isr.S for every interrupt. */
void isr_handler(struct regs *r)
{
    if (r->int_no < 32)
        panic(r);

    int irq = (int)r->int_no - 32;
    if (irq_handlers[irq])
        irq_handlers[irq](r);
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);        /* tell the PIC(s) we're done */
    outb(PIC1_CMD, PIC_EOI);
}
