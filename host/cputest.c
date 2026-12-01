/* cputest.c - run a 64 KiB 6502 test image on cpu6502.c until the
 * program counter stops moving (a JMP * trap).
 *   build/cputest image.bin start_hex success_hex */
#include <stdio.h>
#include <stdlib.h>
#include "cpu6502.h"

uint8_t cpu_read(uint16_t addr);
void cpu_write(uint16_t addr, uint8_t value);

static uint8_t mem[65536];
static unsigned long long cycles;
uint8_t cpu_read(uint16_t a) { cycles++; return mem[a]; }
void cpu_write(uint16_t a, uint8_t v) { cycles++; mem[a] = v; }
void cpu_trap(uint8_t n) { (void)n; cpu.jammed = 1; }

int main(int argc, char **argv)
{
    if (argc != 4) { fprintf(stderr, "usage: cputest image start success\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f || fread(mem, 1, sizeof mem, f) != sizeof mem) { perror(argv[1]); return 2; }
    fclose(f);
    unsigned start = strtoul(argv[2], 0, 16), ok = strtoul(argv[3], 0, 16);
    cpu_reset();
    cpu.pc = (uint16_t)start;
    unsigned long long n = 0;
    for (;;) {
        uint16_t pc = cpu.pc;
        cpu_step();
        n++;
        if (cpu.pc == pc || cpu.jammed) {
            printf("stopped at $%04X after %llu instructions, %llu cycles\n", pc, n, cycles);
            return pc == ok ? 0 : 1;
        }
    }
}
