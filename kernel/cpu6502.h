/* cpu6502.h - the 6502C ("SALLY") of the 65XE, NMOS behaviour including
 * the undocumented opcodes many games use.
 *
 * The CPU talks to the rest of the machine only through cpu_read() and
 * cpu_write(), one call per machine cycle, so everything that happens on
 * the bus happens on the right cycle. Opcode $02 followed by a byte is
 * a trap into the OS written in C (the "JAM" opcodes do nothing useful on
 * a real 6502, so no program depends on them). */
#ifndef CPU6502_H
#define CPU6502_H
#include <stdint.h>

struct cpu {
    uint16_t pc;
    uint8_t a, x, y, s, p;
    uint8_t nmi_pending;      /* an NMI edge was seen and not served yet */
    uint8_t irq_line;         /* level: the sources that hold IRQ low */
    uint8_t service;          /* an interrupt follows the present instruction */
    uint8_t jammed;           /* hit a real JAM opcode */
};

#define FLAG_C 0x01
#define FLAG_Z 0x02
#define FLAG_I 0x04
#define FLAG_D 0x08
#define FLAG_B 0x10
#define FLAG_U 0x20
#define FLAG_V 0x40
#define FLAG_N 0x80

extern struct cpu cpu;

uint8_t cpu_read(uint16_t addr);
void cpu_write(uint16_t addr, uint8_t value);
void cpu_trap(uint8_t number);          /* opcode $02 nn */

/* The IRQ line is shared: it is low while any source holds it. */
enum { IRQ_POKEY = 1, IRQ_PIA_A = 2, IRQ_PIA_B = 4 };
void cpu_irq(int source, int asserted);
void cpu_nmi(void);                     /* the NMI line goes low */

void cpu_reset(void);                   /* PC from $FFFC */
void cpu_step(void);                    /* one instruction or interrupt sequence */
void cpu_push(uint8_t v);
uint8_t cpu_pull(void);

/* Would an interrupt be taken now? Looked at before the last cycle of an
 * instruction (and while RDY holds that cycle back). */
static inline int cpu_interrupted(void)
{
    return cpu.nmi_pending || (cpu.irq_line && !(cpu.p & FLAG_I));
}

#endif
