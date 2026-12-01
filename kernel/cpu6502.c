/* cpu6502.c - NMOS 6502 interpreter with cycle counts.
 *
 * Every documented instruction, decimal mode as the NMOS chip does it
 * (N, V and Z come from the binary result), and the stable undocumented
 * instructions (LAX, SAX, DCP, ISC, SLO, RLA, SRE, RRA, ANC, ALR, ARR,
 * SBX, the multi-byte NOPs ...). Cycle counts include the extra cycle for
 * crossing a page and for taken branches. */
#include "cpu6502.h"

struct cpu cpu;

#define RD(a)     cpu_read((uint16_t)(a))
#define WR(a, v)  cpu_write((uint16_t)(a), (uint8_t)(v))

static inline uint16_t rd16(uint16_t a)
{
    return (uint16_t)(RD(a) | RD(a + 1) << 8);
}

/* JMP ($xxFF) wraps within the page, like the real chip */
static inline uint16_t rd16_bug(uint16_t a)
{
    return (uint16_t)(RD(a) | RD((a & 0xFF00) | ((a + 1) & 0xFF)) << 8);
}

void cpu_push(uint8_t v) { WR(0x100 | cpu.s, v); cpu.s--; }
uint8_t cpu_pull(void)   { cpu.s++; return RD(0x100 | cpu.s); }

static inline void nz(uint8_t v)
{
    cpu.p = (uint8_t)((cpu.p & ~(FLAG_N | FLAG_Z)) | (v & 0x80) | (v ? 0 : FLAG_Z));
}

static inline void setf(uint8_t f, int on)
{
    cpu.p = on ? (cpu.p | f) : (cpu.p & ~f);
}

static int irq_sources;

void cpu_irq(int source, int asserted)
{
    irq_sources = asserted ? irq_sources | source : irq_sources & ~source;
    cpu.irq_line = irq_sources != 0;
}

void cpu_reset(void)
{
    cpu.s = 0xFD;
    cpu.p = FLAG_I | FLAG_U;
    cpu.a = cpu.x = cpu.y = 0;
    cpu.nmi_pending = cpu.jammed = 0;
    cpu.pc = rd16(0xFFFC);
}

static void interrupt(uint16_t vector, int brk)
{
    cpu_push(cpu.pc >> 8);
    cpu_push(cpu.pc & 0xFF);
    cpu_push((uint8_t)((cpu.p | FLAG_U) & ~FLAG_B) | (brk ? FLAG_B : 0));
    cpu.p |= FLAG_I;
    cpu.pc = rd16(vector);
}

/* ---- arithmetic ---------------------------------------------------------- */

static void adc(uint8_t m)
{
    unsigned c = cpu.p & FLAG_C;
    if (cpu.p & FLAG_D) {
        unsigned bin = cpu.a + m + c;
        unsigned lo = (cpu.a & 0x0F) + (m & 0x0F) + c;
        if (lo > 9) lo += 6;
        unsigned hi = (cpu.a >> 4) + (m >> 4) + (lo > 0x0F);
        setf(FLAG_Z, !(bin & 0xFF));
        setf(FLAG_N, hi & 8);
        setf(FLAG_V, ~(cpu.a ^ m) & (cpu.a ^ (hi << 4)) & 0x80);
        if (hi > 9) hi += 6;
        setf(FLAG_C, hi > 0x0F);
        cpu.a = (uint8_t)((hi << 4) | (lo & 0x0F));
    } else {
        unsigned r = cpu.a + m + c;
        setf(FLAG_C, r > 0xFF);
        setf(FLAG_V, ~(cpu.a ^ m) & (cpu.a ^ r) & 0x80);
        cpu.a = (uint8_t)r;
        nz(cpu.a);
    }
}

static void sbc(uint8_t m)
{
    unsigned borrow = !(cpu.p & FLAG_C);
    unsigned r = cpu.a - m - borrow;
    if (cpu.p & FLAG_D) {
        int lo = (cpu.a & 0x0F) - (m & 0x0F) - (int)borrow;
        int hi = (cpu.a >> 4) - (m >> 4);
        if (lo < 0) { lo -= 6; hi--; }
        if (hi < 0) hi -= 6;
        setf(FLAG_C, r < 0x100);
        setf(FLAG_V, (cpu.a ^ m) & (cpu.a ^ r) & 0x80);
        nz((uint8_t)r);
        cpu.a = (uint8_t)((hi << 4) | (lo & 0x0F));
    } else {
        setf(FLAG_C, r < 0x100);
        setf(FLAG_V, (cpu.a ^ m) & (cpu.a ^ r) & 0x80);
        cpu.a = (uint8_t)r;
        nz(cpu.a);
    }
}

static void cmp(uint8_t reg, uint8_t m)
{
    unsigned r = reg - m;
    setf(FLAG_C, reg >= m);
    nz((uint8_t)r);
}

static uint8_t asl(uint8_t v) { setf(FLAG_C, v & 0x80); v <<= 1; nz(v); return v; }
static uint8_t lsr(uint8_t v) { setf(FLAG_C, v & 1); v >>= 1; nz(v); return v; }
static uint8_t rol(uint8_t v)
{
    unsigned c = cpu.p & FLAG_C;
    setf(FLAG_C, v & 0x80);
    v = (uint8_t)(v << 1 | c);
    nz(v);
    return v;
}
static uint8_t ror(uint8_t v)
{
    unsigned c = cpu.p & FLAG_C;
    setf(FLAG_C, v & 1);
    v = (uint8_t)(v >> 1 | c << 7);
    nz(v);
    return v;
}

/* ---- the instruction loop ------------------------------------------------ */

int cpu_step(void)
{
    if (cpu.nmi_pending) {
        cpu.nmi_pending = 0;
        interrupt(0xFFFA, 0);
        return 7;
    }
    if (cpu.irq_line && !(cpu.p & FLAG_I)) {
        interrupt(0xFFFE, 0);
        return 7;
    }
    if (cpu.jammed)
        return 2;

    uint8_t op = RD(cpu.pc++);
    uint16_t ea = 0;
    uint8_t m, t;
    int cyc = 0, cross = 0;

    /* addressing modes: compute ea, note page crossing */
#define IMM   (ea = cpu.pc++)
#define ZP    (ea = RD(cpu.pc++))
#define ZPX   (ea = (uint8_t)(RD(cpu.pc++) + cpu.x))
#define ZPY   (ea = (uint8_t)(RD(cpu.pc++) + cpu.y))
#define ABS   (ea = rd16(cpu.pc), cpu.pc += 2)
#define ABX   (t = RD(cpu.pc), ea = (uint16_t)(rd16(cpu.pc) + cpu.x), cpu.pc += 2, cross = t + cpu.x > 0xFF)
#define ABY   (t = RD(cpu.pc), ea = (uint16_t)(rd16(cpu.pc) + cpu.y), cpu.pc += 2, cross = t + cpu.y > 0xFF)
#define IZX   (t = (uint8_t)(RD(cpu.pc++) + cpu.x), ea = (uint16_t)(RD(t) | RD((uint8_t)(t + 1)) << 8))
#define IZY   (t = RD(cpu.pc++), ea = (uint16_t)(RD(t) | RD((uint8_t)(t + 1)) << 8), \
               cross = (ea & 0xFF) + cpu.y > 0xFF, ea = (uint16_t)(ea + cpu.y))

    /* read-modify-write helper */
#define RMW(expr) do { m = RD(ea); WR(ea, m); m = (expr); WR(ea, m); } while (0)
#define BRANCH(cond) do { int8_t off = (int8_t)RD(cpu.pc++); cyc = 2; \
        if (cond) { uint16_t np = (uint16_t)(cpu.pc + off); cyc += 1 + ((np ^ cpu.pc) > 0xFF); cpu.pc = np; } \
    } while (0)

    switch (op) {
    /* ---- loads / stores ---- */
    case 0xA9: IMM; cpu.a = RD(ea); nz(cpu.a); cyc = 2; break;
    case 0xA5: ZP;  cpu.a = RD(ea); nz(cpu.a); cyc = 3; break;
    case 0xB5: ZPX; cpu.a = RD(ea); nz(cpu.a); cyc = 4; break;
    case 0xAD: ABS; cpu.a = RD(ea); nz(cpu.a); cyc = 4; break;
    case 0xBD: ABX; cpu.a = RD(ea); nz(cpu.a); cyc = 4 + cross; break;
    case 0xB9: ABY; cpu.a = RD(ea); nz(cpu.a); cyc = 4 + cross; break;
    case 0xA1: IZX; cpu.a = RD(ea); nz(cpu.a); cyc = 6; break;
    case 0xB1: IZY; cpu.a = RD(ea); nz(cpu.a); cyc = 5 + cross; break;
    case 0xA2: IMM; cpu.x = RD(ea); nz(cpu.x); cyc = 2; break;
    case 0xA6: ZP;  cpu.x = RD(ea); nz(cpu.x); cyc = 3; break;
    case 0xB6: ZPY; cpu.x = RD(ea); nz(cpu.x); cyc = 4; break;
    case 0xAE: ABS; cpu.x = RD(ea); nz(cpu.x); cyc = 4; break;
    case 0xBE: ABY; cpu.x = RD(ea); nz(cpu.x); cyc = 4 + cross; break;
    case 0xA0: IMM; cpu.y = RD(ea); nz(cpu.y); cyc = 2; break;
    case 0xA4: ZP;  cpu.y = RD(ea); nz(cpu.y); cyc = 3; break;
    case 0xB4: ZPX; cpu.y = RD(ea); nz(cpu.y); cyc = 4; break;
    case 0xAC: ABS; cpu.y = RD(ea); nz(cpu.y); cyc = 4; break;
    case 0xBC: ABX; cpu.y = RD(ea); nz(cpu.y); cyc = 4 + cross; break;
    case 0x85: ZP;  WR(ea, cpu.a); cyc = 3; break;
    case 0x95: ZPX; WR(ea, cpu.a); cyc = 4; break;
    case 0x8D: ABS; WR(ea, cpu.a); cyc = 4; break;
    case 0x9D: ABX; WR(ea, cpu.a); cyc = 5; break;
    case 0x99: ABY; WR(ea, cpu.a); cyc = 5; break;
    case 0x81: IZX; WR(ea, cpu.a); cyc = 6; break;
    case 0x91: IZY; WR(ea, cpu.a); cyc = 6; break;
    case 0x86: ZP;  WR(ea, cpu.x); cyc = 3; break;
    case 0x96: ZPY; WR(ea, cpu.x); cyc = 4; break;
    case 0x8E: ABS; WR(ea, cpu.x); cyc = 4; break;
    case 0x84: ZP;  WR(ea, cpu.y); cyc = 3; break;
    case 0x94: ZPX; WR(ea, cpu.y); cyc = 4; break;
    case 0x8C: ABS; WR(ea, cpu.y); cyc = 4; break;

    /* ---- transfers / stack ---- */
    case 0xAA: cpu.x = cpu.a; nz(cpu.x); cyc = 2; break;
    case 0xA8: cpu.y = cpu.a; nz(cpu.y); cyc = 2; break;
    case 0x8A: cpu.a = cpu.x; nz(cpu.a); cyc = 2; break;
    case 0x98: cpu.a = cpu.y; nz(cpu.a); cyc = 2; break;
    case 0xBA: cpu.x = cpu.s; nz(cpu.x); cyc = 2; break;
    case 0x9A: cpu.s = cpu.x; cyc = 2; break;
    case 0x48: cpu_push(cpu.a); cyc = 3; break;
    case 0x08: cpu_push(cpu.p | FLAG_B | FLAG_U); cyc = 3; break;
    case 0x68: cpu.a = cpu_pull(); nz(cpu.a); cyc = 4; break;
    case 0x28: cpu.p = (uint8_t)((cpu_pull() & ~FLAG_B) | FLAG_U); cyc = 4; break;

    /* ---- logic / arithmetic ---- */
#define ALU(base, OPER) \
    case base + 0x09: IMM; m = RD(ea); OPER; cyc = 2; break; \
    case base + 0x05: ZP;  m = RD(ea); OPER; cyc = 3; break; \
    case base + 0x15: ZPX; m = RD(ea); OPER; cyc = 4; break; \
    case base + 0x0D: ABS; m = RD(ea); OPER; cyc = 4; break; \
    case base + 0x1D: ABX; m = RD(ea); OPER; cyc = 4 + cross; break; \
    case base + 0x19: ABY; m = RD(ea); OPER; cyc = 4 + cross; break; \
    case base + 0x01: IZX; m = RD(ea); OPER; cyc = 6; break; \
    case base + 0x11: IZY; m = RD(ea); OPER; cyc = 5 + cross; break;
    ALU(0x00, (cpu.a |= m, nz(cpu.a)))
    ALU(0x20, (cpu.a &= m, nz(cpu.a)))
    ALU(0x40, (cpu.a ^= m, nz(cpu.a)))
    ALU(0x60, adc(m))
    ALU(0xC0, cmp(cpu.a, m))
    ALU(0xE0, sbc(m))
    case 0xEB: IMM; sbc(RD(ea)); cyc = 2; break;           /* undocumented SBC # */

    case 0xE0: IMM; cmp(cpu.x, RD(ea)); cyc = 2; break;
    case 0xE4: ZP;  cmp(cpu.x, RD(ea)); cyc = 3; break;
    case 0xEC: ABS; cmp(cpu.x, RD(ea)); cyc = 4; break;
    case 0xC0: IMM; cmp(cpu.y, RD(ea)); cyc = 2; break;
    case 0xC4: ZP;  cmp(cpu.y, RD(ea)); cyc = 3; break;
    case 0xCC: ABS; cmp(cpu.y, RD(ea)); cyc = 4; break;

    case 0x24: ZP;  m = RD(ea); goto bit;
    case 0x2C: ABS; m = RD(ea);
    bit:
        setf(FLAG_Z, !(cpu.a & m));
        cpu.p = (uint8_t)((cpu.p & 0x3F) | (m & 0xC0));
        cyc = op == 0x24 ? 3 : 4;
        break;

    /* ---- shifts and increments ---- */
#define SHIFT(base, FN) \
    case base + 0x0A: cpu.a = FN(cpu.a); cyc = 2; break; \
    case base + 0x06: ZP;  RMW(FN(m)); cyc = 5; break; \
    case base + 0x16: ZPX; RMW(FN(m)); cyc = 6; break; \
    case base + 0x0E: ABS; RMW(FN(m)); cyc = 6; break; \
    case base + 0x1E: ABX; RMW(FN(m)); cyc = 7; break;
    SHIFT(0x00, asl)
    SHIFT(0x20, rol)
    SHIFT(0x40, lsr)
    SHIFT(0x60, ror)

    case 0xE6: ZP;  RMW((uint8_t)(m + 1)); nz(m); cyc = 5; break;
    case 0xF6: ZPX; RMW((uint8_t)(m + 1)); nz(m); cyc = 6; break;
    case 0xEE: ABS; RMW((uint8_t)(m + 1)); nz(m); cyc = 6; break;
    case 0xFE: ABX; RMW((uint8_t)(m + 1)); nz(m); cyc = 7; break;
    case 0xC6: ZP;  RMW((uint8_t)(m - 1)); nz(m); cyc = 5; break;
    case 0xD6: ZPX; RMW((uint8_t)(m - 1)); nz(m); cyc = 6; break;
    case 0xCE: ABS; RMW((uint8_t)(m - 1)); nz(m); cyc = 6; break;
    case 0xDE: ABX; RMW((uint8_t)(m - 1)); nz(m); cyc = 7; break;
    case 0xE8: cpu.x++; nz(cpu.x); cyc = 2; break;
    case 0xC8: cpu.y++; nz(cpu.y); cyc = 2; break;
    case 0xCA: cpu.x--; nz(cpu.x); cyc = 2; break;
    case 0x88: cpu.y--; nz(cpu.y); cyc = 2; break;

    /* ---- jumps ---- */
    case 0x4C: cpu.pc = rd16(cpu.pc); cyc = 3; break;
    case 0x6C: cpu.pc = rd16_bug(rd16(cpu.pc)); cyc = 5; break;
    case 0x20:
        ea = rd16(cpu.pc);
        cpu.pc++;
        cpu_push(cpu.pc >> 8);
        cpu_push(cpu.pc & 0xFF);
        cpu.pc = ea;
        cyc = 6;
        break;
    case 0x60:
        cpu.pc = cpu_pull();
        cpu.pc |= (uint16_t)(cpu_pull() << 8);
        cpu.pc++;
        cyc = 6;
        break;
    case 0x40:
        cpu.p = (uint8_t)((cpu_pull() & ~FLAG_B) | FLAG_U);
        cpu.pc = cpu_pull();
        cpu.pc |= (uint16_t)(cpu_pull() << 8);
        cyc = 6;
        break;
    case 0x00:
        cpu.pc++;
        interrupt(0xFFFE, 1);
        cyc = 7;
        break;

    case 0x10: BRANCH(!(cpu.p & FLAG_N)); break;
    case 0x30: BRANCH(cpu.p & FLAG_N); break;
    case 0x50: BRANCH(!(cpu.p & FLAG_V)); break;
    case 0x70: BRANCH(cpu.p & FLAG_V); break;
    case 0x90: BRANCH(!(cpu.p & FLAG_C)); break;
    case 0xB0: BRANCH(cpu.p & FLAG_C); break;
    case 0xD0: BRANCH(!(cpu.p & FLAG_Z)); break;
    case 0xF0: BRANCH(cpu.p & FLAG_Z); break;

    /* ---- flags ---- */
    case 0x18: cpu.p &= ~FLAG_C; cyc = 2; break;
    case 0x38: cpu.p |= FLAG_C; cyc = 2; break;
    case 0x58: cpu.p &= ~FLAG_I; cyc = 2; break;
    case 0x78: cpu.p |= FLAG_I; cyc = 2; break;
    case 0xB8: cpu.p &= ~FLAG_V; cyc = 2; break;
    case 0xD8: cpu.p &= ~FLAG_D; cyc = 2; break;
    case 0xF8: cpu.p |= FLAG_D; cyc = 2; break;

    /* ---- NOPs, documented and not ---- */
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
        cyc = 2; break;
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: cpu.pc++; cyc = 2; break;
    case 0x04: case 0x44: case 0x64: cpu.pc++; cyc = 3; break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: cpu.pc++; cyc = 4; break;
    case 0x0C: cpu.pc += 2; cyc = 4; break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC:
        ABX; (void)RD(ea); cyc = 4 + cross; break;

    /* ---- undocumented combined instructions ---- */
    case 0xA7: ZP;  cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 3; break;   /* LAX */
    case 0xB7: ZPY; cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 4; break;
    case 0xAF: ABS; cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 4; break;
    case 0xBF: ABY; cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 4 + cross; break;
    case 0xA3: IZX; cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 6; break;
    case 0xB3: IZY; cpu.a = cpu.x = RD(ea); nz(cpu.a); cyc = 5 + cross; break;
    case 0xAB: IMM; cpu.a = cpu.x = (uint8_t)((cpu.a | 0xEE) & RD(ea)); nz(cpu.a); cyc = 2; break;
    case 0x87: ZP;  WR(ea, cpu.a & cpu.x); cyc = 3; break;                /* SAX */
    case 0x97: ZPY; WR(ea, cpu.a & cpu.x); cyc = 4; break;
    case 0x8F: ABS; WR(ea, cpu.a & cpu.x); cyc = 4; break;
    case 0x83: IZX; WR(ea, cpu.a & cpu.x); cyc = 6; break;

#define RMWOP(base, BODY) \
    case base + 0x07: ZP;  RMW(BODY); cyc = 5; goto post_##base; \
    case base + 0x17: ZPX; RMW(BODY); cyc = 6; goto post_##base; \
    case base + 0x0F: ABS; RMW(BODY); cyc = 6; goto post_##base; \
    case base + 0x1F: ABX; RMW(BODY); cyc = 7; goto post_##base; \
    case base + 0x1B: ABY; RMW(BODY); cyc = 7; goto post_##base; \
    case base + 0x03: IZX; RMW(BODY); cyc = 8; goto post_##base; \
    case base + 0x13: IZY; RMW(BODY); cyc = 8; goto post_##base;
    RMWOP(0x00, asl(m))                     /* SLO */
    post_0x00: cpu.a |= m; nz(cpu.a); break;
    RMWOP(0x20, rol(m))                     /* RLA */
    post_0x20: cpu.a &= m; nz(cpu.a); break;
    RMWOP(0x40, lsr(m))                     /* SRE */
    post_0x40: cpu.a ^= m; nz(cpu.a); break;
    RMWOP(0x60, ror(m))                     /* RRA */
    post_0x60: adc(m); break;
    RMWOP(0xC0, (uint8_t)(m - 1))           /* DCP */
    post_0xC0: cmp(cpu.a, m); break;
    RMWOP(0xE0, (uint8_t)(m + 1))           /* ISC */
    post_0xE0: sbc(m); break;

    case 0x0B: case 0x2B:                                   /* ANC */
        IMM; cpu.a &= RD(ea); nz(cpu.a); setf(FLAG_C, cpu.a & 0x80); cyc = 2; break;
    case 0x4B: IMM; cpu.a &= RD(ea); cpu.a = lsr(cpu.a); cyc = 2; break;   /* ALR */
    case 0x6B:                                              /* ARR */
        IMM; cpu.a &= RD(ea);
        cpu.a = (uint8_t)(cpu.a >> 1 | (cpu.p & FLAG_C) << 7);
        nz(cpu.a);
        setf(FLAG_C, cpu.a & 0x40);
        setf(FLAG_V, ((cpu.a >> 6) ^ (cpu.a >> 5)) & 1);
        cyc = 2;
        break;
    case 0xCB: {                                            /* SBX */
        IMM; m = RD(ea);
        unsigned v = (cpu.a & cpu.x) - m;
        setf(FLAG_C, (cpu.a & cpu.x) >= m);
        cpu.x = (uint8_t)v;
        nz(cpu.x);
        cyc = 2;
        break;
    }
    case 0x8B: IMM; cpu.a = (uint8_t)((cpu.a | 0xEE) & cpu.x & RD(ea)); nz(cpu.a); cyc = 2; break;
    case 0xBB: ABY; cpu.a = cpu.x = cpu.s = cpu.s & RD(ea); nz(cpu.a); cyc = 4 + cross; break;
    case 0x9B: ABY; cpu.s = cpu.a & cpu.x; WR(ea, cpu.s & ((ea >> 8) + 1)); cyc = 5; break;
    case 0x9C: ABX; WR(ea, cpu.y & ((ea >> 8) + 1)); cyc = 5; break;
    case 0x9E: ABY; WR(ea, cpu.x & ((ea >> 8) + 1)); cyc = 5; break;
    case 0x9F: ABY; WR(ea, cpu.a & cpu.x & ((ea >> 8) + 1)); cyc = 5; break;
    case 0x93: IZY; WR(ea, cpu.a & cpu.x & ((ea >> 8) + 1)); cyc = 6; break;

    /* ---- $02 nn: trap into the OS; other JAMs halt the CPU ---- */
    case 0x02:
        cyc = 2;
        cpu_trap(RD(cpu.pc++));
        break;
    default:
        cpu.jammed = 1;
        cpu.pc--;
        cyc = 2;
        break;
    }
    return cyc;
}
