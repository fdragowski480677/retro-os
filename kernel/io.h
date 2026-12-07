/* io.h - talking to hardware: x86 I/O ports and the interrupt flag.
 *
 * When the kernel's screen/shell code is compiled for the host simulator
 * (HOST_SIM), these become ordinary functions provided by host/sim.c. */
#ifndef IO_H
#define IO_H
#include <stdint.h>

#ifdef HOST_SIM
void outb(uint16_t port, uint8_t value);
uint8_t inb(uint16_t port);
static inline void io_wait(void) {}
static inline uint32_t irq_save(void) { return 0; }
static inline void irq_restore(uint32_t flags) { (void)flags; }
static inline void cpu_cli(void) {}
static inline void cpu_sti(void) {}
static inline void cpu_sti_hlt(void) {}
#else
static inline void outb(uint16_t port, uint8_t value)
{
    __asm__ volatile ("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t inb(uint16_t port)
{
    uint8_t value;
    __asm__ volatile ("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outw(uint16_t port, uint16_t value)
{
    __asm__ volatile ("outw %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint16_t inw(uint16_t port)
{
    uint16_t value;
    __asm__ volatile ("inw %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static inline void outl(uint16_t port, uint32_t value)
{
    __asm__ volatile ("outl %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint32_t inl(uint16_t port)
{
    uint32_t value;
    __asm__ volatile ("inl %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* a block of 16-bit words to or from a port (disk controllers) */
static inline void insw(uint16_t port, void *addr, uint32_t count)
{
    __asm__ volatile ("rep insw" : "+D"(addr), "+c"(count) : "d"(port) : "memory");
}

static inline void outsw(uint16_t port, const void *addr, uint32_t count)
{
    __asm__ volatile ("rep outsw" : "+S"(addr), "+c"(count) : "d"(port) : "memory");
}

/* Memory-mapped registers (PCI devices): volatile, so every access happens. */
static inline uint8_t  mmio_r8(uintptr_t a)  { return *(volatile uint8_t *)a; }
static inline uint16_t mmio_r16(uintptr_t a) { return *(volatile uint16_t *)a; }
static inline uint32_t mmio_r32(uintptr_t a) { return *(volatile uint32_t *)a; }
static inline void mmio_w8(uintptr_t a, uint8_t v)   { *(volatile uint8_t *)a = v; }
static inline void mmio_w16(uintptr_t a, uint16_t v) { *(volatile uint16_t *)a = v; }
static inline void mmio_w32(uintptr_t a, uint32_t v) { *(volatile uint32_t *)a = v; }

/* A write to unused port 0x80 takes ~1us: a tiny delay for slow chips. */
static inline void io_wait(void) { outb(0x80, 0); }

static inline void cpu_cli(void) { __asm__ volatile ("cli" ::: "memory"); }
static inline void cpu_sti(void) { __asm__ volatile ("sti" ::: "memory"); }

/* `sti; hlt` is atomic: an interrupt cannot sneak in between the two
 * instructions, so we never sleep through the keypress we waited for. */
static inline void cpu_sti_hlt(void) { __asm__ volatile ("sti; hlt" ::: "memory"); }

/* Disable interrupts, remembering whether they were on. */
static inline uint32_t irq_save(void)
{
    uint32_t flags;
    __asm__ volatile ("pushfl; popl %0; cli" : "=r"(flags) : : "memory");
    return flags;
}

static inline void irq_restore(uint32_t flags)
{
    if (flags & 0x200)          /* IF bit */
        cpu_sti();
}
#endif

#endif
