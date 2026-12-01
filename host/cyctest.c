/* cyctest.c - what cpu6502.c puts on the bus, cycle by cycle: for every
 * opcode the exact sequence of reads and writes (and so its length), and
 * when interrupts are taken. The expected sequences are the published ones
 * of the NMOS 6502, written as one letter per cycle:
 *
 *   P  read at PC, which moves on       p  read at PC, which stays
 *   Z  read the zero page operand (a wasted cycle before indexing)
 *   L H  read a pointer, low and high byte
 *   D  read the address without the carry into its high byte
 *   A  read the effective address       W  write it
 *   w  write back the old value (read-modify-write)
 *   s  read the stack at S, wasted      S  push       U  pull
 *   V v  read the vector, low and high
 *   B  read the branch target without the carry
 *   T  read the branch target (or the byte before it, after RTS)
 *   J j  read through the pointer of JMP (), low and high            */
#include <stdio.h>
#include <string.h>
#include "cpu6502.h"

uint8_t cpu_read(uint16_t a);
void cpu_write(uint16_t a, uint8_t v);

static uint8_t mem[65536];
static struct { uint16_t a; uint8_t v, wr; } log_[64];
static int n_log, checks, bad;
static int nmi_at = -1, irq_at = -1, irq_off = -1;  /* pull a line low in that cycle */

static void cycle(uint16_t a, uint8_t v, int wr)
{
    if (n_log == nmi_at)  cpu_nmi();
    if (n_log == irq_at)  cpu_irq(IRQ_POKEY, 1);
    if (n_log == irq_off) cpu_irq(IRQ_POKEY, 0);
    if (n_log < 64) {
        log_[n_log].a = a;
        log_[n_log].v = v;
        log_[n_log].wr = (uint8_t)wr;
    }
    n_log++;
}

uint8_t cpu_read(uint16_t a)          { cycle(a, mem[a], 0); return mem[a]; }
void cpu_write(uint16_t a, uint8_t v) { cycle(a, v, 1); mem[a] = v; }
void cpu_trap(uint8_t n)              { (void)n; }

/* ---- bus sequences --------------------------------------------------------- */

enum mode { IMP, IMM, ZP, ZPX, ZPY, ABS, ABX, ABY, IZX, IZY, REL, STK };
static const struct { const char *seq; enum mode mode; const char *ops; } table[] = {
    { "Pp",   IMP, "AA A8 8A 98 BA 9A E8 C8 CA 88 0A 2A 4A 6A 18 38 58 78 B8 D8 F8 "
                   "EA 1A 3A 5A 7A DA FA" },
    { "PP",   IMM, "A9 A2 A0 09 29 49 69 C9 E9 EB E0 C0 80 82 89 C2 E2 0B 2B 4B 6B CB 8B AB" },
    { "PPA",  ZP,  "A5 A6 A4 05 25 45 65 C5 E5 E4 C4 24 04 44 64 A7" },
    { "PPW",  ZP,  "85 86 84 87" },
    { "PPAwW", ZP, "06 26 46 66 C6 E6 07 27 47 67 C7 E7" },
    { "PPZA", ZPX, "B5 B4 15 35 55 75 D5 F5 14 34 54 74 D4 F4" },
    { "PPZW", ZPX, "95 94" },
    { "PPZAwW", ZPX, "16 36 56 76 D6 F6 17 37 57 77 D7 F7" },
    { "PPZA", ZPY, "B6 B7" },
    { "PPZW", ZPY, "96 97" },
    { "PPPA", ABS, "AD AE AC 0D 2D 4D 6D CD ED EC CC 2C 0C AF" },
    { "PPPW", ABS, "8D 8E 8C 8F" },
    { "PPPAwW", ABS, "0E 2E 4E 6E CE EE 0F 2F 4F 6F CF EF" },
    { "PPP?A", ABX, "BD BC 1D 3D 5D 7D DD FD 1C 3C 5C 7C DC FC" },
    { "PPPDW", ABX, "9D 9C" },
    { "PPPDAwW", ABX, "1E 3E 5E 7E DE FE 1F 3F 5F 7F DF FF" },
    { "PPP?A", ABY, "B9 BE 19 39 59 79 D9 F9 BF BB" },
    { "PPPDW", ABY, "99 9E 9F 9B" },
    { "PPPDAwW", ABY, "1B 3B 5B 7B DB FB" },
    { "PPZLHA", IZX, "A1 01 21 41 61 C1 E1 A3" },
    { "PPZLHW", IZX, "81 83" },
    { "PPZLHAwW", IZX, "03 23 43 63 C3 E3" },
    { "PPLH?A", IZY, "B1 11 31 51 71 D1 F1 B3" },
    { "PPLHDW", IZY, "91 93" },
    { "PPLHDAwW", IZY, "13 33 53 73 D3 F3" },
    { "PpS",  STK, "48 08" },
    { "PpsU", STK, "68 28" },
    { "PPsSSP", ABS, "20" },
    { "PpsUUT", STK, "60" },
    { "PpsUUU", STK, "40" },
    { "PPP",  ABS, "4C" },
    { "PPPJj", ABS, "6C" },
    { "PPSSSVv", STK, "00" },
    { "PPr",  REL, "10 30 50 70 90 B0 D0 F0" },
    { "PP",   IMM, "02" },
    { "Pp",   IMP, "12 22 32 42 52 62 72 92 B2 D2 F2" },
};

static uint8_t seen[256];

static void fail(const char *what, int op, int cross)
{
    bad++;
    printf("FAIL: %s, opcode $%02X%s:", what, op, cross ? " (page crossed)" : "");
    for (int i = 0; i < n_log && i < 12; i++)
        printf(" %c%04X", log_[i].wr ? 'W' : 'R', log_[i].a);
    printf("\n");
}

static void run_one(int op, const char *seq, enum mode mode, int cross)
{
    /* operand bytes that cross a page when indexed, or do not */
    const uint16_t pc0 = 0x1040, base = cross ? 0x24F8 : 0x2480;
    const uint8_t zp = 0x40, x = 0x15, y = 0x2A;
    memset(mem, 0, sizeof mem);
    memset(&cpu, 0, sizeof cpu);
    for (int i = 0x2000; i < 0x3000; i++)
        mem[i] = (uint8_t)(i * 7 + (i >> 8));
    mem[pc0] = (uint8_t)op;
    cpu.pc = pc0;
    cpu.x = x;
    cpu.y = y;
    cpu.a = 0xFF;
    cpu.s = 0x80;
    cpu.p = FLAG_U | FLAG_I;
    mem[pc0 + 1] = mode <= ZPY && mode >= ZP ? zp : (uint8_t)base;
    mem[pc0 + 2] = (uint8_t)(base >> 8);
    mem[0xFFFE] = 0x34;
    mem[0xFFFF] = 0x12;
    uint16_t ea = 0, uncarried = 0, ptr = 0;
    uint8_t i = mode == ABX ? x : y;
    switch (mode) {
    case ZP:  ea = zp; break;
    case ZPX: ea = (uint8_t)(zp + x); break;
    case ZPY: ea = (uint8_t)(zp + y); break;
    case ABS: ea = base; break;
    case ABX: case ABY:
        ea = (uint16_t)(base + i);
        uncarried = (uint16_t)((base & 0xFF00) | (uint8_t)(base + i));
        break;
    case IZX: case IZY:
        mem[pc0 + 1] = zp;
        ptr = mode == IZX ? (uint8_t)(zp + x) : zp;
        mem[ptr] = (uint8_t)base;
        mem[ptr + 1] = (uint8_t)(base >> 8);
        ea = mode == IZX ? base : (uint16_t)(base + y);
        uncarried = (uint16_t)((base & 0xFF00) | (uint8_t)ea);
        break;
    default: break;
    }
    if (op == 0x60 || op == 0x40)
        mem[0x182] = 0x55, mem[0x183] = 0x31;   /* return address (after P for RTI) */
    if (op == 0x60)
        mem[0x181] = 0x55, mem[0x182] = 0x31;
    /* the unstable stores change the high byte of a crossed address */
    if (cross && (op == 0x9C || op == 0x9E || op == 0x9F || op == 0x9B || op == 0x93)) {
        uint8_t v = (uint8_t)((op == 0x9C ? y : op == 0x9E ? x : 0xFF & x) & ((base >> 8) + 1));
        ea = (uint16_t)(v << 8 | (ea & 0xFF));
    }
    int taken = 0;
    if (mode == REL) {                          /* all flags clear: BPL, BVC, BCC, BNE */
        taken = op == 0x10 || op == 0x50 || op == 0x90 || op == 0xD0;
        mem[pc0 + 1] = cross ? 0x80 : 0x10;     /* back 128, or on 16 */
    }
    uint16_t target = (uint16_t)(pc0 + 2 + (int8_t)mem[pc0 + 1]);
    uint8_t old = mem[ea];

    n_log = 0;
    cpu_step();
    checks++;
    uint16_t pc = pc0;
    uint8_t s = 0x80;
    int n = 0;
    char full[16];
    int k = 0;
    for (const char *p = seq; *p; p++) {        /* expand the optional cycles */
        if (*p == '?') { if (cross) full[k++] = 'D'; }
        else if (*p == 'r') { if (taken) { full[k++] = 'p'; if (cross) full[k++] = 'B'; } }
        else full[k++] = *p;
    }
    full[k] = 0;
    for (const char *p = full; *p; p++, n++) {
        uint16_t a = 0;
        int wr = 0, val = -1;
        switch (*p) {
        case 'P': a = pc++; break;
        case 'p': a = pc; break;
        case 'Z': a = zp; break;
        case 'L': a = ptr; break;
        case 'H': a = (uint16_t)(ptr + 1); break;
        case 'D': a = uncarried; break;
        case 'A': a = ea; break;
        case 'W': a = ea; wr = 1; break;
        case 'w': a = ea; wr = 1; val = old; break;
        case 's': a = (uint16_t)(0x100 | s); break;
        case 'S': a = (uint16_t)(0x100 | s--); wr = 1; break;
        case 'U': a = (uint16_t)(0x100 | ++s); break;
        case 'V': a = 0xFFFE; break;
        case 'v': a = 0xFFFF; break;
        case 'B': a = (uint16_t)((pc & 0xFF00) | (target & 0xFF)); break;
        case 'T': a = 0x3155; break;
        case 'J': a = base; break;
        case 'j': a = (uint16_t)((base & 0xFF00) | (uint8_t)(base + 1)); break;
        }
        if (n >= n_log || log_[n].a != a || log_[n].wr != wr || (val >= 0 && log_[n].v != val)) {
            fail("bus sequence", op, cross);
            return;
        }
    }
    if (n != n_log)
        fail("number of cycles", op, cross);
}

/* ---- interrupts ------------------------------------------------------------ */

/* Run `code` from $1000 until an interrupt handler starts; returns the
 * cycle in which its 7-cycle sequence began, -1 if none did. */
static int irq_start(const uint8_t *code, int len, int steps, uint8_t p)
{
    memset(mem, 0xEA, sizeof mem);
    memset(&cpu, 0, sizeof cpu);
    memcpy(mem + 0x1000, code, (size_t)len);
    mem[0xFFFA] = 0x00; mem[0xFFFB] = 0x50;     /* NMI: $5000 */
    mem[0xFFFE] = 0x00; mem[0xFFFF] = 0x60;     /* IRQ: $6000 */
    cpu.pc = 0x1000;
    cpu.s = 0xFF;
    cpu.p = p;
    n_log = 0;
    for (int i = 0; i < steps; i++) {
        int before = n_log;
        uint16_t pc = cpu.pc;
        cpu_step();
        if ((cpu.pc == 0x5000 || cpu.pc == 0x6000) && mem[pc] != 0)
            return before;
    }
    return -1;
}

static void expect(const char *what, int got, int want)
{
    checks++;
    if (got != want) {
        bad++;
        printf("FAIL: %s: got %d, expected %d\n", what, got, want);
    }
}

static void interrupt_tests(void)
{
    static const uint8_t nops[] = { 0xEA, 0xEA, 0xEA, 0xEA, 0xEA, 0xEA };
    static const uint8_t inc_abs[] = { 0xEE, 0x00, 0x20, 0xEA, 0xEA };
    static const uint8_t cli_nop[] = { 0x58, 0xEA, 0xEA, 0xEA };
    static const uint8_t cli_sei[] = { 0x58, 0x78, 0xEA, 0xEA };
    static const uint8_t sei[] = { 0xEA, 0x78, 0xEA, 0xEA };
    static const uint8_t bcc[] = { 0x90, 0x00, 0xEA, 0xEA, 0xEA };      /* taken, same page */
    static const uint8_t bcs[] = { 0xB0, 0x00, 0xEA, 0xEA, 0xEA };      /* not taken */
    static const uint8_t brk[] = { 0x00, 0x00, 0xEA };
    static const uint8_t plp[] = { 0x28, 0xEA, 0xEA, 0xEA };
    const uint8_t I = FLAG_U | FLAG_I, NI = FLAG_U;
    char name[64];

    /* asserted in cycle c, an IRQ is taken after the first instruction
     * whose last cycle comes later */
    for (int c = 0; c < 6; c++) {
        irq_at = c;
        snprintf(name, sizeof name, "IRQ in cycle %d of NOPs", c);
        expect(name, irq_start(nops, sizeof nops, 6, NI), (c / 2 + (c & 1)) * 2 + 2);
    }
    for (int c = 0; c < 6; c++) {
        irq_at = c;
        snprintf(name, sizeof name, "IRQ in cycle %d of INC abs", c);
        expect(name, irq_start(inc_abs, sizeof inc_abs, 6, NI), c <= 4 ? 6 : 8);
    }
    irq_at = 0;
    expect("IRQ masked", irq_start(nops, sizeof nops, 6, I), -1);
    expect("CLI delays an IRQ by one instruction", irq_start(cli_nop, sizeof cli_nop, 4, I), 4);
    expect("CLI + SEI still lets it in", irq_start(cli_sei, sizeof cli_sei, 4, I), 4);
    expect("... with the I flag on the stack", (mem[0x1FD] & FLAG_I) != 0, 1);
    irq_at = 2;
    expect("SEI too late", irq_start(sei, sizeof sei, 4, NI), 4);
    irq_at = 3;
    expect("SEI in time", irq_start(sei, sizeof sei, 4, NI), -1);
    irq_at = 0;
    expect("taken branch, seen before its second cycle", irq_start(bcc, sizeof bcc, 4, NI), 3);
    irq_at = 1;
    expect("taken branch delays an IRQ", irq_start(bcc, sizeof bcc, 4, NI), 5);
    irq_at = 1;
    expect("branch not taken", irq_start(bcs, sizeof bcs, 4, NI), 4);
    irq_at = -1;
    nmi_at = 1;
    expect("NMI in the last cycle waits", irq_start(nops, sizeof nops, 6, I), 4);
    nmi_at = 2;
    expect("NMI ignores I", irq_start(nops, sizeof nops, 6, I), 4);
    nmi_at = -1;

    /* PLP that clears I: the IRQ waits for one more instruction */
    irq_at = 0;
    expect("PLP delays", irq_start(plp, sizeof plp, 4, I), 6);
    irq_at = -1;

    /* an NMI overtakes an IRQ that started in cycle 2 (PC is pushed in 4 and
     * 5, P in 6): until 5 it takes the sequence over, in 6 it is lost,
     * after that it is served when the handler's first instruction is done */
    for (int c = 2; c <= 8; c++) {
        irq_at = 0;
        nmi_at = c;
        irq_start(nops, sizeof nops, 2, NI);
        snprintf(name, sizeof name, "NMI in cycle %d of an IRQ: vector", c - 2);
        expect(name, cpu.pc, c <= 5 ? 0x5000 : 0x6000);
        cpu_step();
        uint16_t pc = cpu.pc;
        expect("the first instruction of the handler runs", pc & 0xFF, 1);
        cpu_step();
        snprintf(name, sizeof name, "NMI in cycle %d of an IRQ: afterwards", c - 2);
        expect(name, cpu.pc, c <= 5 ? 0x5002 : c == 6 ? 0x6002 : 0x5000);
    }
    irq_at = -1;
    for (int c = 0; c < 7; c++) {               /* the same with BRK */
        nmi_at = c;
        irq_start(brk, sizeof brk, 1, NI);
        snprintf(name, sizeof name, "NMI in cycle %d of BRK: vector", c);
        expect(name, cpu.pc, c <= 3 ? 0x5000 : 0x6000);
        expect("B flag on the stack", (mem[0x1FD] & FLAG_B) != 0, 1);
    }
    nmi_at = -1;

    /* the first instruction of a handler runs even if IRQ is still low
     * and it starts with CLI ... */
    memset(mem, 0xEA, sizeof mem);
    memset(&cpu, 0, sizeof cpu);
    mem[0xFFFE] = 0x00; mem[0xFFFF] = 0x60;
    mem[0x6000] = 0x58;
    cpu.pc = 0x1000;
    cpu_irq(IRQ_POKEY, 1);
    cpu_irq(IRQ_PIA_A, 1);
    cpu_step();                                 /* NOP */
    cpu_step();                                 /* the sequence */
    expect("IRQ taken", cpu.pc, 0x6000);
    cpu_irq(IRQ_POKEY, 0);
    cpu_step();                                 /* CLI */
    cpu_step();                                 /* NOP */
    expect("the instruction after CLI runs", cpu.pc, 0x6002);
    cpu_step();
    expect("the other source still holds IRQ", cpu.pc, 0x6000);
    cpu_irq(IRQ_PIA_A, 0);
}

int main(void)
{
    for (size_t t = 0; t < sizeof table / sizeof table[0]; t++)
        for (const char *p = table[t].ops; *p; p += p[2] ? 3 : 2) {
            unsigned op;
            sscanf(p, "%2x", &op);
            seen[op]++;
            run_one((int)op, table[t].seq, table[t].mode, 0);
            run_one((int)op, table[t].seq, table[t].mode, 1);
        }
    for (int op = 0; op < 256; op++)
        expect("opcode is in the table once", seen[op], 1);
    interrupt_tests();
    printf("cyctest: %d checks, %d failed\n", checks, bad);
    return bad != 0;
}
