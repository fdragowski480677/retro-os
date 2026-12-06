/* idt.c - Interrupt Descriptor Table and the 8259 PIC.
 *
 * The BIOS wires the PIC so hardware IRQs 0-7 arrive as interrupts 8-15,
 * which in protected mode collide with CPU exceptions. So we "remap" the
 * PIC to deliver IRQ 0-15 as interrupts 32-47. */
#include "idt.h"
#include "io.h"
#include "lib.h"
#include "video.h"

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
    outb(PIC1_DATA, 0xFF);              /* all masked: irq_install() unmasks */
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
    uint16_t port = irq < 8 ? PIC1_DATA : PIC2_DATA;
    uint8_t bit = (uint8_t)(1 << (irq & 7));
    uint32_t flags = irq_save();
    irq_handlers[irq] = handler;
    outb(port, handler ? inb(port) & (uint8_t)~bit : inb(port) | bit);
    if (irq >= 8 && handler)
        outb(PIC1_DATA, inb(PIC1_DATA) & (uint8_t)~4);    /* the slave's line */
    irq_restore(flags);
}

/* The PIC raises IRQ 7 (or 15) when an interrupt went away before the CPU
 * asked which one it was. Its in-service register tells a real one apart.
 * A false IRQ 15 still needs the master's acknowledgement for line 2. */
static int spurious(int irq)
{
    uint16_t cmd = irq == 7 ? PIC1_CMD : PIC2_CMD;
    outb(cmd, 0x0B);                    /* OCW3: read the in-service register */
    if (inb(cmd) & 0x80)
        return 0;
    if (irq == 15)
        outb(PIC1_CMD, PIC_EOI);
    return 1;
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

/* A CPU exception in the kernel is fatal: say which, and stop. */
static char *append(char *at, const char *t)
{
    while (*t)
        *at++ = *t++;
    return at;
}

static void __attribute__((noreturn)) panic(struct regs *r)
{
    char text[256], buf[12], *p = text;
    p = append(p, "SYSTEM ERROR ");
    p = append(p, fmt_int(buf, (int32_t)r->int_no));
    p = append(p, ": ");
    p = append(p, exception_names[r->int_no & 31]);
    p = append(p, "\n\nEIP $");
    p = append(p, fmt_hex(buf, r->eip, 8));
    p = append(p, "  ERROR CODE $");
    p = append(p, fmt_hex(buf, r->err_code, 4));
    p = append(p, "\n\nTHE COMPUTER HAS STOPPED.\nRESTART IT WITH ITS RESET BUTTON.");
    *p = 0;
    video_panic(text);
}

/* Called from isr.S for every interrupt. */
void isr_handler(struct regs *r)
{
    if (r->int_no < 32)
        panic(r);

    int irq = (int)r->int_no - 32;
    if ((irq == 7 || irq == 15) && spurious(irq))
        return;
    if (irq_handlers[irq])
        irq_handlers[irq](r);
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);        /* tell the PIC(s) we're done */
    outb(PIC1_CMD, PIC_EOI);
}
