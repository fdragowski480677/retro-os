/* cpu6502.h - the 6502C ("SALLY") of the 65XE, NMOS behaviour including
 * the undocumented opcodes many games use.
 *
 * The CPU talks to the rest of the machine only through cpu_read() and
 * cpu_write(), which machine.c supplies. Opcode $02 followed by a byte is
 * a trap into the OS written in C (the "JAM" opcodes do nothing useful on
 * a real 6502, so no program depends on them). */
#ifndef CPU6502_H
#define CPU6502_H
#include <stdint.h>

struct cpu {
    uint16_t pc;
    uint8_t a, x, y, s, p;
    int nmi_pending;          /* edge: serviced before the next instruction */
    int irq_line;             /* level: serviced while I is clear */
    int jammed;               /* hit a real JAM opcode */
    long cycles;              /* cycles still to run in this time slice */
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

void cpu_reset(void);                   /* PC from $FFFC */
int  cpu_step(void);                    /* one instruction; returns cycles */
void cpu_push(uint8_t v);
uint8_t cpu_pull(void);

#endif
