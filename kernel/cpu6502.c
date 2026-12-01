/* cpu6502.c - the NMOS 6502, one bus access per cycle.
 *
 * The 6502 reads or writes memory in every cycle, whether it has a use for
 * it or not: an implied instruction reads the byte after its opcode and
 * throws it away, an indexed address is first tried without the carry into
 * its high byte, INC writes the old value back before the new one. This
 * code makes the same accesses in the same order, and that is all the
 * timing there is: no table of cycle counts is needed, and a program that
 * hits a hardware register hits it in the right cycle.
 *
 * Interrupts: the chip looks at its lines before the last cycle of an
 * instruction (poll), and what it saw then decides what comes next.
 *
 * Every documented instruction is here, decimal mode as the NMOS chip does
 * it (N, V and Z come from the binary sum), and the undocumented ones. */
#include "cpu6502.h"
#ifndef CPU_TEST                        /* host tests bring their own memory */
#include "bus.h"
#else
uint8_t cpu_read(uint16_t addr);
void cpu_write(uint16_t addr, uint8_t value);
#define cpu_read_last cpu_read
#endif

struct cpu cpu;

#define RD(a)     cpu_read((uint16_t)(a))
#define WR(a, v)  cpu_write((uint16_t)(a), (uint8_t)(v))
#define FETCH()   cpu_read(cpu.pc++)

static inline void poll(void)
{
    if (cpu_interrupted())
        cpu.service = 1;
}

/* the last cycle of an instruction */
static inline uint8_t last_rd(uint16_t a)            { poll(); return cpu_read_last(a); }
static inline void    last_wr(uint16_t a, uint8_t v) { poll(); cpu_write(a, v); }

void cpu_push(uint8_t v) { WR(0x100 | cpu.s, v); cpu.s--; }
uint8_t cpu_pull(void)   { cpu.s++; return RD(0x100 | cpu.s); }

static inline void nz(uint8_t v)
{
    cpu.p = (uint8_t)((cpu.p & ~(FLAG_N | FLAG_Z)) | (v & FLAG_N) | (v ? 0 : FLAG_Z));
}

static inline void setf(uint8_t f, int on)
{
    cpu.p = on ? (cpu.p | f) : (cpu.p & ~f);
}

/* ---- interrupts ---------------------------------------------------------- */

void cpu_irq(int source, int asserted)
{
    cpu.irq_line = (uint8_t)(asserted ? cpu.irq_line | source : cpu.irq_line & ~source);
}

void cpu_nmi(void)
{
    cpu.nmi_pending = 1;
}

void cpu_reset(void)
{
    cpu.s = 0xFD;
    cpu.p = FLAG_I | FLAG_U;
    cpu.a = cpu.x = cpu.y = 0;
    cpu.nmi_pending = cpu.service = cpu.jammed = 0;
    cpu.pc = RD(0xFFFC);
    cpu.pc |= (uint16_t)(RD(0xFFFD) << 8);
}

/* The last five cycles of BRK, IRQ and NMI, which are one and the same
 * thing to the chip. It picks the vector after pushing PC: an NMI that came
 * in by then takes the sequence over, whatever started it, and one that
 * comes in during the next cycle is lost. The lines are not looked at
 * before the last cycle, so the handler's first instruction always runs. */
static void interrupt(uint8_t brk_flag)
{
    cpu_push(cpu.pc >> 8);
    cpu_push(cpu.pc & 0xFF);
    uint16_t vector = cpu.nmi_pending ? 0xFFFA : 0xFFFE;
    cpu_push((uint8_t)((cpu.p & ~FLAG_B) | FLAG_U | brk_flag));
    cpu.nmi_pending = 0;
    cpu.p |= FLAG_I;
    uint8_t lo = RD(vector);
    cpu.pc = (uint16_t)(lo | RD(vector + 1) << 8);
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
    uint8_t a = cpu.a;
    setf(FLAG_C, r < 0x100);
    setf(FLAG_V, (a ^ m) & (a ^ r) & 0x80);
    nz((uint8_t)r);
    cpu.a = (uint8_t)r;
    if (cpu.p & FLAG_D) {
        int lo = (a & 0x0F) - (m & 0x0F) - (int)borrow;
        int hi = (a >> 4) - (m >> 4);
        if (lo < 0) { lo -= 6; hi--; }
        if (hi < 0) hi -= 6;
        cpu.a = (uint8_t)((hi << 4) | (lo & 0x0F));
    }
}

static void cmp(uint8_t reg, uint8_t m)
{
    setf(FLAG_C, reg >= m);
    nz((uint8_t)(reg - m));
}

static void bit(uint8_t m)
{
    setf(FLAG_Z, !(cpu.a & m));
    cpu.p = (uint8_t)((cpu.p & 0x3F) | (m & 0xC0));
}

static uint8_t asl(uint8_t v) { setf(FLAG_C, v & 0x80); v <<= 1; nz(v); return v; }
static uint8_t lsr(uint8_t v) { setf(FLAG_C, v & 1); v >>= 1; nz(v); return v; }
static uint8_t inc(uint8_t v) { v++; nz(v); return v; }
static uint8_t dec(uint8_t v) { v--; nz(v); return v; }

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

/* AND, ROR, and flags from the adder it passes through on the way */
static void arr(uint8_t m)
{
    uint8_t t = cpu.a & m;
    cpu.a = (uint8_t)(t >> 1 | (cpu.p & FLAG_C) << 7);
    nz(cpu.a);
    setf(FLAG_V, (t ^ cpu.a) & 0x40);
    if (cpu.p & FLAG_D) {
        if ((t & 0x0F) + (t & 0x01) > 0x05)
            cpu.a = (uint8_t)((cpu.a & 0xF0) | ((cpu.a + 6) & 0x0F));
        setf(FLAG_C, (t & 0xF0) + (t & 0x10) > 0x50);
        if (cpu.p & FLAG_C)
            cpu.a = (uint8_t)(cpu.a + 0x60);
    } else
        setf(FLAG_C, cpu.a & 0x40);
}

/* ---- addressing modes ------------------------------------------------------
 * ea_...() fetch the operand and leave only the access itself to do. */

static inline uint16_t ea_zp(void) { return FETCH(); }

static inline uint16_t ea_zpi(uint8_t i)    /* zp,X and zp,Y */
{
    uint8_t z = FETCH();
    RD(z);                                  /* a cycle to add the index */
    return (uint8_t)(z + i);
}

static inline uint16_t ea_abs(void)
{
    uint8_t lo = FETCH();
    return (uint16_t)(lo | FETCH() << 8);
}

static inline uint16_t ea_izx(void)         /* (zp,X) */
{
    uint8_t z = (uint8_t)ea_zpi(cpu.x), lo = RD(z);
    return (uint16_t)(lo | RD((uint8_t)(z + 1)) << 8);
}

static inline uint16_t ea_ind(void)         /* (zp) of (zp),Y */
{
    uint8_t z = FETCH(), lo = RD(z);
    return (uint16_t)(lo | RD((uint8_t)(z + 1)) << 8);
}

/* Only the low byte has the index added at first. A read happens there
 * at once: if no carry was needed it was the right place, and the cycle to
 * correct the high byte is saved. A write cannot be tried like that. */
static inline uint16_t no_carry(uint16_t base, uint16_t ea)
{
    return (uint16_t)((base & 0xFF00) | (ea & 0x00FF));
}

static inline uint16_t ea_index_rd(uint16_t base, uint8_t i)
{
    uint16_t ea = (uint16_t)(base + i);
    if ((ea ^ base) & 0xFF00)
        RD(no_carry(base, ea));
    return ea;
}

static inline uint16_t ea_index_wr(uint16_t base, uint8_t i)
{
    uint16_t ea = (uint16_t)(base + i);
    RD(no_carry(base, ea));
    return ea;
}

static uint8_t rd_imm(void)         { uint8_t v = last_rd(cpu.pc); cpu.pc++; return v; }
static uint8_t rd_zp(void)          { return last_rd(ea_zp()); }
static uint8_t rd_zpi(uint8_t i)    { return last_rd(ea_zpi(i)); }
static uint8_t rd_abs(void)         { return last_rd(ea_abs()); }
static uint8_t rd_absi(uint8_t i)   { return last_rd(ea_index_rd(ea_abs(), i)); }
static uint8_t rd_izx(void)         { return last_rd(ea_izx()); }
static uint8_t rd_izy(void)         { return last_rd(ea_index_rd(ea_ind(), cpu.y)); }

static void wr_zp(uint8_t v)                { last_wr(ea_zp(), v); }
static void wr_zpi(uint8_t i, uint8_t v)    { last_wr(ea_zpi(i), v); }
static void wr_abs(uint8_t v)               { last_wr(ea_abs(), v); }
static void wr_absi(uint8_t i, uint8_t v)   { last_wr(ea_index_wr(ea_abs(), i), v); }
static void wr_izx(uint8_t v)               { last_wr(ea_izx(), v); }
static void wr_izy(uint8_t v)               { last_wr(ea_index_wr(ea_ind(), cpu.y), v); }

/* An accident of the chip's buses: these stores write the register ANDed
 * with the high byte of the base address + 1, and when the index crosses a
 * page that value also ends up as the high byte of the address. */
static void wr_high(uint16_t base, uint8_t i, uint8_t v)
{
    uint16_t ea = ea_index_wr(base, i);
    v &= (uint8_t)((base >> 8) + 1);
    if ((ea ^ base) & 0xFF00)
        ea = (uint16_t)(v << 8 | (ea & 0xFF));
    last_wr(ea, v);
}

/* read, modify, write: the old value is written first */
static inline uint8_t rmw(uint16_t ea, uint8_t (*op)(uint8_t))
{
    uint8_t v = RD(ea);
    WR(ea, v);
    v = op(v);
    last_wr(ea, v);
    return v;
}

static void branch(int taken)
{
    int8_t off = (int8_t)rd_imm();
    if (!taken)
        return;
    uint16_t from = cpu.pc;
    cpu.pc = (uint16_t)(from + off);
    RD(from);                               /* the lines are not looked at here */
    if ((from ^ cpu.pc) & 0xFF00)
        last_rd(no_carry(from, cpu.pc));
}

/* ---- the instructions ---------------------------------------------------- */

void cpu_step(void)
{
    if (cpu.service) {
        cpu.service = 0;
        RD(cpu.pc);                         /* an opcode, not executed */
        RD(cpu.pc);
        interrupt(0);
        return;
    }
    if (cpu.jammed) {
        RD(0xFFFF);
        return;
    }

    uint8_t op = FETCH(), m;

#define IMPLIED(what)   last_rd(cpu.pc); what; break

    switch (op) {
    /* ---- loads and stores ---- */
#define LOAD(what) nz(what); break
    case 0xA9: LOAD(cpu.a = rd_imm());
    case 0xA5: LOAD(cpu.a = rd_zp());
    case 0xB5: LOAD(cpu.a = rd_zpi(cpu.x));
    case 0xAD: LOAD(cpu.a = rd_abs());
    case 0xBD: LOAD(cpu.a = rd_absi(cpu.x));
    case 0xB9: LOAD(cpu.a = rd_absi(cpu.y));
    case 0xA1: LOAD(cpu.a = rd_izx());
    case 0xB1: LOAD(cpu.a = rd_izy());
    case 0xA2: LOAD(cpu.x = rd_imm());
    case 0xA6: LOAD(cpu.x = rd_zp());
    case 0xB6: LOAD(cpu.x = rd_zpi(cpu.y));
    case 0xAE: LOAD(cpu.x = rd_abs());
    case 0xBE: LOAD(cpu.x = rd_absi(cpu.y));
    case 0xA0: LOAD(cpu.y = rd_imm());
    case 0xA4: LOAD(cpu.y = rd_zp());
    case 0xB4: LOAD(cpu.y = rd_zpi(cpu.x));
    case 0xAC: LOAD(cpu.y = rd_abs());
    case 0xBC: LOAD(cpu.y = rd_absi(cpu.x));
    case 0x85: wr_zp(cpu.a); break;
    case 0x95: wr_zpi(cpu.x, cpu.a); break;
    case 0x8D: wr_abs(cpu.a); break;
    case 0x9D: wr_absi(cpu.x, cpu.a); break;
    case 0x99: wr_absi(cpu.y, cpu.a); break;
    case 0x81: wr_izx(cpu.a); break;
    case 0x91: wr_izy(cpu.a); break;
    case 0x86: wr_zp(cpu.x); break;
    case 0x96: wr_zpi(cpu.y, cpu.x); break;
    case 0x8E: wr_abs(cpu.x); break;
    case 0x84: wr_zp(cpu.y); break;
    case 0x94: wr_zpi(cpu.x, cpu.y); break;
    case 0x8C: wr_abs(cpu.y); break;

    /* ---- transfers, the stack ---- */
    case 0xAA: IMPLIED(nz(cpu.x = cpu.a));
    case 0xA8: IMPLIED(nz(cpu.y = cpu.a));
    case 0x8A: IMPLIED(nz(cpu.a = cpu.x));
    case 0x98: IMPLIED(nz(cpu.a = cpu.y));
    case 0xBA: IMPLIED(nz(cpu.x = cpu.s));
    case 0x9A: IMPLIED(cpu.s = cpu.x);
    case 0x48:                                              /* PHA */
        RD(cpu.pc);
        poll();
        cpu_push(cpu.a);
        break;
    case 0x08:                                              /* PHP */
        RD(cpu.pc);
        poll();
        cpu_push(cpu.p | FLAG_B | FLAG_U);
        break;
    case 0x68:                                              /* PLA */
        RD(cpu.pc);
        RD(0x100 | cpu.s);                  /* a cycle to count S up */
        poll();
        nz(cpu.a = cpu_pull());
        break;
    case 0x28:                                              /* PLP */
        RD(cpu.pc);
        RD(0x100 | cpu.s);
        poll();                             /* with the old I flag */
        cpu.p = (uint8_t)((cpu_pull() & ~FLAG_B) | FLAG_U);
        break;

    /* ---- logic and arithmetic ---- */
#define ALU(base, what) \
    case base + 0x09: m = rd_imm();         what; break; \
    case base + 0x05: m = rd_zp();          what; break; \
    case base + 0x15: m = rd_zpi(cpu.x);    what; break; \
    case base + 0x0D: m = rd_abs();         what; break; \
    case base + 0x1D: m = rd_absi(cpu.x);   what; break; \
    case base + 0x19: m = rd_absi(cpu.y);   what; break; \
    case base + 0x01: m = rd_izx();         what; break; \
    case base + 0x11: m = rd_izy();         what; break;
    ALU(0x00, nz(cpu.a |= m))
    ALU(0x20, nz(cpu.a &= m))
    ALU(0x40, nz(cpu.a ^= m))
    ALU(0x60, adc(m))
    ALU(0xC0, cmp(cpu.a, m))
    ALU(0xE0, sbc(m))
    case 0xEB: sbc(rd_imm()); break;                        /* undocumented twin */

    case 0xE0: cmp(cpu.x, rd_imm()); break;
    case 0xE4: cmp(cpu.x, rd_zp()); break;
    case 0xEC: cmp(cpu.x, rd_abs()); break;
    case 0xC0: cmp(cpu.y, rd_imm()); break;
    case 0xC4: cmp(cpu.y, rd_zp()); break;
    case 0xCC: cmp(cpu.y, rd_abs()); break;
    case 0x24: bit(rd_zp()); break;
    case 0x2C: bit(rd_abs()); break;

    /* ---- shifts, increments ---- */
#define RMW(base, op) \
    case base + 0x06: rmw(ea_zp(), op); break; \
    case base + 0x16: rmw(ea_zpi(cpu.x), op); break; \
    case base + 0x0E: rmw(ea_abs(), op); break; \
    case base + 0x1E: rmw(ea_index_wr(ea_abs(), cpu.x), op); break;
    RMW(0x00, asl)
    RMW(0x20, rol)
    RMW(0x40, lsr)
    RMW(0x60, ror)
    RMW(0xC0, dec)
    RMW(0xE0, inc)
    case 0x0A: IMPLIED(cpu.a = asl(cpu.a));
    case 0x2A: IMPLIED(cpu.a = rol(cpu.a));
    case 0x4A: IMPLIED(cpu.a = lsr(cpu.a));
    case 0x6A: IMPLIED(cpu.a = ror(cpu.a));
    case 0xE8: IMPLIED(nz(++cpu.x));
    case 0xC8: IMPLIED(nz(++cpu.y));
    case 0xCA: IMPLIED(nz(--cpu.x));
    case 0x88: IMPLIED(nz(--cpu.y));

    /* ---- jumps ---- */
    case 0x4C: {                                            /* JMP abs */
        uint8_t lo = FETCH();
        cpu.pc = (uint16_t)(lo | last_rd(cpu.pc) << 8);
        break;
    }
    case 0x6C: {                                            /* JMP (abs) */
        uint16_t p = ea_abs();
        uint8_t lo = RD(p);                 /* the pointer wraps within its page */
        cpu.pc = (uint16_t)(lo | last_rd(no_carry(p, (uint16_t)(p + 1))) << 8);
        break;
    }
    case 0x20: {                                            /* JSR */
        uint8_t lo = FETCH();
        RD(0x100 | cpu.s);
        cpu_push(cpu.pc >> 8);
        cpu_push(cpu.pc & 0xFF);
        cpu.pc = (uint16_t)(lo | last_rd(cpu.pc) << 8);
        break;
    }
    case 0x60:                                              /* RTS */
        RD(cpu.pc);
        RD(0x100 | cpu.s);
        cpu.pc = cpu_pull();
        cpu.pc |= (uint16_t)(cpu_pull() << 8);
        last_rd(cpu.pc);
        cpu.pc++;
        break;
    case 0x40:                                              /* RTI */
        RD(cpu.pc);
        RD(0x100 | cpu.s);
        cpu.p = (uint8_t)((cpu_pull() & ~FLAG_B) | FLAG_U);
        cpu.pc = cpu_pull();
        poll();                             /* with the new I flag */
        cpu.pc |= (uint16_t)(cpu_pull() << 8);
        break;
    case 0x00:                                              /* BRK */
        RD(cpu.pc++);
        interrupt(FLAG_B);
        break;

    case 0x10: branch(!(cpu.p & FLAG_N)); break;
    case 0x30: branch(cpu.p & FLAG_N); break;
    case 0x50: branch(!(cpu.p & FLAG_V)); break;
    case 0x70: branch(cpu.p & FLAG_V); break;
    case 0x90: branch(!(cpu.p & FLAG_C)); break;
    case 0xB0: branch(cpu.p & FLAG_C); break;
    case 0xD0: branch(!(cpu.p & FLAG_Z)); break;
    case 0xF0: branch(cpu.p & FLAG_Z); break;

    /* ---- flags ---- */
    case 0x18: IMPLIED(cpu.p &= ~FLAG_C);
    case 0x38: IMPLIED(cpu.p |= FLAG_C);
    case 0x58: IMPLIED(cpu.p &= ~FLAG_I);   /* too late for this instruction's poll */
    case 0x78: IMPLIED(cpu.p |= FLAG_I);
    case 0xB8: IMPLIED(cpu.p &= ~FLAG_V);
    case 0xD8: IMPLIED(cpu.p &= ~FLAG_D);
    case 0xF8: IMPLIED(cpu.p |= FLAG_D);

    /* ---- NOPs, documented and not: they read what they address ---- */
    case 0xEA: case 0x1A: case 0x3A: case 0x5A: case 0x7A: case 0xDA: case 0xFA:
        last_rd(cpu.pc); break;
    case 0x80: case 0x82: case 0x89: case 0xC2: case 0xE2: rd_imm(); break;
    case 0x04: case 0x44: case 0x64: rd_zp(); break;
    case 0x14: case 0x34: case 0x54: case 0x74: case 0xD4: case 0xF4: rd_zpi(cpu.x); break;
    case 0x0C: rd_abs(); break;
    case 0x1C: case 0x3C: case 0x5C: case 0x7C: case 0xDC: case 0xFC: rd_absi(cpu.x); break;

    /* ---- undocumented: two instructions decoded at once ---- */
    case 0xA7: LOAD(cpu.a = cpu.x = rd_zp());               /* LAX */
    case 0xB7: LOAD(cpu.a = cpu.x = rd_zpi(cpu.y));
    case 0xAF: LOAD(cpu.a = cpu.x = rd_abs());
    case 0xBF: LOAD(cpu.a = cpu.x = rd_absi(cpu.y));
    case 0xA3: LOAD(cpu.a = cpu.x = rd_izx());
    case 0xB3: LOAD(cpu.a = cpu.x = rd_izy());
    case 0x87: wr_zp(cpu.a & cpu.x); break;                 /* SAX */
    case 0x97: wr_zpi(cpu.y, cpu.a & cpu.x); break;
    case 0x8F: wr_abs(cpu.a & cpu.x); break;
    case 0x83: wr_izx(cpu.a & cpu.x); break;

#define COMBINED(base, op, what) \
    case base + 0x07: m = rmw(ea_zp(), op); what; break; \
    case base + 0x17: m = rmw(ea_zpi(cpu.x), op); what; break; \
    case base + 0x0F: m = rmw(ea_abs(), op); what; break; \
    case base + 0x1F: m = rmw(ea_index_wr(ea_abs(), cpu.x), op); what; break; \
    case base + 0x1B: m = rmw(ea_index_wr(ea_abs(), cpu.y), op); what; break; \
    case base + 0x03: m = rmw(ea_izx(), op); what; break; \
    case base + 0x13: m = rmw(ea_index_wr(ea_ind(), cpu.y), op); what; break;
    COMBINED(0x00, asl, nz(cpu.a |= m))                     /* SLO */
    COMBINED(0x20, rol, nz(cpu.a &= m))                     /* RLA */
    COMBINED(0x40, lsr, nz(cpu.a ^= m))                     /* SRE */
    COMBINED(0x60, ror, adc(m))                             /* RRA */
    COMBINED(0xC0, dec, cmp(cpu.a, m))                      /* DCP */
    COMBINED(0xE0, inc, sbc(m))                             /* ISC */

    case 0x0B: case 0x2B:                                   /* ANC */
        nz(cpu.a &= rd_imm());
        setf(FLAG_C, cpu.a & 0x80);
        break;
    case 0x4B: cpu.a = lsr(cpu.a & rd_imm()); break;        /* ALR */
    case 0x6B: arr(rd_imm()); break;                        /* ARR */
    case 0xCB:                                              /* SBX */
        m = rd_imm();
        cpu.x &= cpu.a;
        cmp(cpu.x, m);
        cpu.x = (uint8_t)(cpu.x - m);
        break;
    case 0xBB: LOAD(cpu.a = cpu.x = cpu.s = cpu.s & rd_absi(cpu.y));    /* LAS */

    /* ---- undocumented, and not the same on every chip ---- */
    case 0x8B: LOAD(cpu.a = cpu.a & cpu.x & rd_imm());      /* ANE */
    case 0xAB: LOAD(cpu.a = cpu.x = cpu.a & rd_imm());      /* LXA */
    case 0x93: wr_high(ea_ind(), cpu.y, cpu.a & cpu.x); break;          /* SHA */
    case 0x9F: wr_high(ea_abs(), cpu.y, cpu.a & cpu.x); break;
    case 0x9C: wr_high(ea_abs(), cpu.x, cpu.y); break;                  /* SHY */
    case 0x9E: wr_high(ea_abs(), cpu.y, cpu.x); break;                  /* SHX */
    case 0x9B:                                                          /* SHS */
        cpu.s = cpu.a & cpu.x;
        wr_high(ea_abs(), cpu.y, cpu.s);
        break;

    /* ---- $02 nn: trap into the OS; other JAMs halt the CPU. The C code
     * may take its time and serve interrupts meanwhile, so what the lines
     * say is looked at when it is done. ---- */
    case 0x02:
        cpu_trap(FETCH());
        poll();
        break;
    default:
        RD(cpu.pc);
        cpu.pc--;
        cpu.jammed = 1;
        break;
    }
}
