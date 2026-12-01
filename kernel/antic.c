/* antic.c - ANTIC, cycle by cycle (see antic.h).
 *
 * What each cycle of a line is for is worked out in advance: a pattern has
 * one byte per cycle and lists the cycles in which there is something to
 * do, so the cycles in between cost nothing. Patterns are built by running
 * the chip's own DMA clock (see build()) and kept, because a screen needs
 * only a few different ones. When a program writes DMACTL or HSCROL in
 * mid-line, the rest of the line is built again with the new value.
 *
 * Playfield data becomes colour codes for GTIA as soon as it arrives: a
 * bitmap byte fetched in cycle x shows at colour clock 2(x+4), the shape
 * of a character at 2(x+3). */
#include "antic.h"
#include "bus.h"
#include "cpu6502.h"
#include "gtia.h"
#include "machine.h"
#include "sound.h"
#include "lib.h"

uint32_t antic_next, antic_line_clock;
int antic_line, antic_rdy_low, antic_frames;
struct playfield playfield;

/* ---- registers --------------------------------------------------------------- */

static uint8_t dmactl, chactl, hscrol, vscrol, pmbase, chbase, nmien, nmist;
static uint16_t dlist, msc;             /* display list and memory scan counters */
static uint8_t ir;                      /* instruction register */

/* A register write in cycle n decides about DMA from cycle n + 2 on. */
static uint8_t dmactl_old;              /* before the last write, ... */
static uint32_t dmactl_when, nmist_when, chars_when;    /* ... and when that was */

static uint8_t dmactl_latched(void)
{
    return mach_clock - dmactl_when < 2 ? dmactl_old : dmactl;
}

#define MODE        (ir & 15)
#define SCROLLED    (MODE >= 2 && (ir & 0x10))
#define VSCROLLED   (MODE >= 2 && (ir & 0x20))
#define HIRES       (MODE == 2 || MODE == 3 || MODE == 15)
#define CHARACTERS  (MODE >= 2 && MODE <= 7)

static const uint8_t mode_height[16] = { 0, 1, 8, 10, 8, 16, 8, 16, 8, 4, 4, 2, 1, 2, 1, 1 };
/* cycles between two bytes: the length of the DMA clock's ring */
static const uint8_t mode_rate[16] = { 8, 8, 2, 2, 2, 2, 4, 4, 8, 8, 4, 4, 4, 2, 2, 2 };

/* ---- the state of the line ------------------------------------------------- */

static struct {
    uint8_t active;                     /* lines 8-247 */
    uint8_t first;                      /* this line begins a mode line */
    uint8_t ended;                      /* the mode line ends with this scan line */
    uint8_t end_known;
    uint8_t jvb;                        /* waiting for the vertical blank */
    uint8_t row;                        /* row counter, 4 bits */
    uint8_t vs_end;                     /* ends at row VSCROL, not at the normal height */
    uint8_t literal;                    /* every tap of the DMA clock is followed (see build) */
    uint8_t address_lo;
    uint8_t inverse;                    /* bit 7 of the last character */
    uint8_t ring2;                      /* what is in the DMA clock in cycle 2 */
} L;

static uint8_t buf[48], buf_pos;        /* the line buffer and its address counter */
static uint8_t names[8];                /* character names of the last 8 cycles */

/* CHBASE and CHACTL as the fetches see them */
static struct {
    uint8_t written;                    /* one was written, and may not count yet */
    uint8_t base, ctl;
    uint8_t mask;                       /* the bits of a name that choose the character */
    uint16_t row;                       /* address of this row of character 0 */
} chars;

/* Things that happen in some lines only, and the cycle they are due in. */
#define NEVER 255
static uint8_t at_list, at_nmi, at_wsync, at_capture, at_pm, at_any;
static uint8_t nmi_bit, nmi_now;        /* what this line interrupts for */
static uint8_t wsync_pipe;
static uint8_t capture_taps;            /* the taps of the last cycle want its bus data */
static uint8_t pm_wait, pm_first;       /* GTIA waits for, has seen the first halted cycle */

static void next_rare(void)
{
    uint8_t n = at_list;
    if (at_nmi < n) n = at_nmi;
    if (at_wsync < n) n = at_wsync;
    if (at_capture < n) n = at_capture;
    if (at_pm < n) n = at_pm;
    at_any = n;
}

/* ---- the DMA clock -------------------------------------------------------------
 *
 * An eight-stage shift register, clocked once per cycle, whose first 2, 4 or
 * 8 stages (by mode) are closed to a ring. One bit is injected where the
 * playfield starts, and it goes round until the ring is opened for one
 * cycle where the playfield stops. Taps at stages 0, 2 and 3 ask for a
 * character name, a bitmap byte and the shape of a character.
 *
 * Nothing else decides when the playfield is fetched. If DMACTL or HSCROL
 * are changed so that the stop comes in the wrong cycle, the bit is missed
 * and goes on into the next line; and a bit that has left a short ring but
 * is still in the register is caught again if the next mode has a longer
 * one (the mode 8/9 scrolling bug). Such a line is "literal". */

enum { T_NAME = 0x01, T_BITMAP = 0x04, T_SHAPE = 0x08,      /* taps */
       C_DMA = 0x10,                    /* ANTIC takes the bus for them */
       C_REFRESH = 0x20, C_PLAYER = 0x40, C_ADDRESS = 0x80 };

struct pattern {
    uint16_t key;
    uint8_t use[LINE_CYCLES];           /* what a cycle is for */
    uint8_t next[LINE_CYCLES];          /* the next cycle with something to do */
    uint8_t ring[LINE_CYCLES];          /* the DMA clock in that cycle */
    uint8_t late[LINE_CYCLES];          /* a refresh waits for a free cycle */
};

#define CACHE 64
static struct pattern cache[CACHE], special, idle;
static const struct pattern *pat = &idle;

static int fetch_width(void)            /* 0 none, 1 narrow, 2 normal, 3 wide */
{
    int w = dmactl & 3;
    return w && w < 3 && SCROLLED ? w + 1 : w;
}

/* one step of the clock, with the registers as they are in cycle x */
static uint8_t clock_step(uint8_t ring, int x)
{
    if (!L.active || MODE < 2)
        return 0;
    int w = fetch_width(), late = SCROLLED ? hscrol >> 1 : 0;
    int bit = (ring >> (mode_rate[MODE] - 1)) & 1;
    if (w) {
        if (x == 81 + 8 * w + late || x == 105 + late)      /* stop; the wide one always works */
            bit = 0;
        if (x == 33 - 8 * w + late)                         /* start */
            bit = 1;
    }
    return (uint8_t)(ring << 1 | bit);
}

/* Work out cycles x to 113, from the state of the clock in cycle x. Cycle
 * `keep` and those before it stay as they are. */
static void build(struct pattern *p, int x, int keep, uint8_t ring, uint8_t late)
{
    int taps = CHARACTERS ? T_NAME | T_SHAPE : MODE >= 2 ? T_BITMAP : 0;
    int on = L.active && (dmactl & 3);
    int players = L.active && (dmactl & 8);
    int address = L.active && (dmactl & 0x20) && !L.jvb &&
                  (MODE == 1 || (MODE >= 2 && (ir & 0x40) && L.first));
    int from = x;

    for (;; x++) {
        if (x > keep) {
            int use = ring & taps;
            /* from cycle 106 to the next line's cycle 0 the bus is the CPU's;
             * what would be fetched there is read off the bus all the same */
            if (on && x >= 1 && x <= 105 && (use & (L.first ? taps : T_SHAPE)))
                use |= C_DMA;
            if (players && x >= 2 && x <= 5)
                use |= C_PLAYER;
            if (address && (x == 6 || x == 7))
                use |= C_ADDRESS;
            if (x >= 25 && x <= 57 && (x & 3) == 1)
                late = 1;
            if (late && !(use & (C_DMA | C_PLAYER | C_ADDRESS))) {
                use |= C_REFRESH;
                late = 0;
            }
            p->use[x] = (uint8_t)use;
            p->ring[x] = ring;
            p->late[x] = late;
        }
        if (x == LINE_CYCLES - 1)
            break;
        ring = clock_step(ring, x);
    }
    /* replayed bitmaps and names come from the line buffer: nothing to do
     * then and there, unless it is a line where everything is followed */
    int skip = L.first || L.literal ? 0 : T_NAME | T_BITMAP;
    uint8_t n = LINE_CYCLES;
    for (x = LINE_CYCLES - 1; x >= from; x--) {
        p->next[x] = n;
        if (p->use[x] & ~skip)
            n = (uint8_t)x;
    }
    if (from)
        p->next[from - 1] = n;
}

/* the pattern for a line whose clock is at rest, from cycle 2 on */
static void choose_pattern(void)
{
    int w = L.active ? dmactl & 3 : 0, mode = L.active ? MODE : 0, key = mode;
    if (mode < 2 || !w)
        w = 0;
    key |= w << 4 | L.first << 6;
    if (w && SCROLLED)
        key |= 1 << 7 | (hscrol >> 1) << 8;
    if (L.active && (dmactl & 8))
        key |= 1 << 11;
    if (L.active && (dmactl & 0x20) && !L.jvb && (MODE == 1 || (MODE >= 2 && (ir & 0x40) && L.first)))
        key |= 1 << 12;
    key |= 1 << 13;                             /* never 0 */
    struct pattern *p = &cache[(key ^ key >> 4 ^ key >> 9) & (CACHE - 1)];
    if (p->key != key) {
        p->key = (uint16_t)key;
        memset(p->use, 0, 2);
        memset(p->ring, 0, 2);
        memset(p->late, 0, 2);
        build(p, 2, 1, 0, 0);
        p->next[0] = p->next[1];
    }
    pat = p;
}

/* ---- playfield data -> colour codes -------------------------------------------- */

typedef uint32_t __attribute__((may_alias, aligned(1))) four;

static uint32_t pairs[256];             /* four pixels of two bits */
static uint32_t bits[16];               /* four pixels of one bit */

static void make_tables(void)
{
    for (int v = 0; v < 256; v++)
        pairs[v] = (uint32_t)(v >> 6 | (v >> 4 & 3) << 8 | (v >> 2 & 3) << 16) | (uint32_t)(v & 3) << 24;
    for (int v = 0; v < 16; v++)
        bits[v] = (uint32_t)(v >> 3 | (v >> 2 & 1) << 8 | (v >> 1 & 1) << 16) | (uint32_t)(v & 1) << 24;
}

static void clear_playfield(void)
{
    four *p = (four *)playfield.code;
    for (unsigned i = 0; i < sizeof playfield.code / 4; i++)
        p[i] = 0;
}

/* Codes are ORed in: so does the shift register if a byte comes too early. */
static void show_bitmap(int x, uint8_t v)
{
    four *p = (four *)(playfield.code + 8 + 2 * (x + 4));
    switch (MODE) {
    case 8:
        for (int i = 0; i < 4; i++)
            p[i] |= (uint32_t)(v >> (6 - 2 * i) & 3) * 0x01010101u;
        break;
    case 9:
        for (int i = 0; i < 8; i += 2)
            p[i / 2] |= (uint32_t)(v >> (7 - i) & 1) * 0x0101u | (uint32_t)(v >> (6 - i) & 1) * 0x01010000u;
        break;
    case 10:
        for (int i = 0; i < 4; i += 2)
            p[i / 2] |= (uint32_t)(v >> (6 - 2 * i) & 3) * 0x0101u |
                        (uint32_t)(v >> (4 - 2 * i) & 3) * 0x01010000u;
        break;
    case 11: case 12:
        p[0] |= bits[v >> 4];
        p[1] |= bits[v & 15];
        break;
    default:
        p[0] |= pairs[v];
        break;
    }
}

static void set_chars(void)
{
    if (chars.written && mach_clock - chars_when >= 2) {
        chars.written = 0;
        chars.base = chbase;
        chars.ctl = chactl;
    }
    int row = MODE == 5 || MODE == 7 ? L.row >> 1 : L.row & 7;
    if (chars.ctl & 4)                  /* upside down */
        row ^= 7;
    chars.mask = MODE >= 6 ? 0x3F : 0x7F;
    chars.row = (uint16_t)((chars.base & (MODE >= 6 ? 0xFE : 0xFC)) << 8 | row);
}

static uint16_t shape_address(uint8_t name)
{
    if (chars.written)
        set_chars();
    return (uint16_t)(chars.row | (name & chars.mask) << 3);
}

static int blank_row(uint8_t name)      /* the rows outside an 8-row character */
{
    if ((name & 0x60) == 0x60 && MODE == 3)
        return L.row < 2;               /* lower case moves down two rows */
    return (name & 0x60) != 0x60 && (L.row & 14) == 8;
}

static void show_shape(int x, uint8_t name, uint8_t v)
{
    four *p = (four *)(playfield.code + 8 + 2 * (x + 3));
    switch (MODE) {
    case 2: case 3:
        if (blank_row(name))
            v = 0;
        if (dmactl & 3)
            L.inverse = name & 0x80;
        if (L.inverse) {
            if (chars.ctl & 1) v = 0;
            if (chars.ctl & 2) v = (uint8_t)~v;
        }
        p[0] |= pairs[v];
        break;
    case 4: case 5: {
        uint32_t c = pairs[v];
        if (name & 0x80)                /* 3 -> 7: PF3 instead of PF2 */
            c |= (c & c >> 1 & 0x01010101u) << 2;
        p[0] |= c;
        break;
    }
    default: {                          /* modes 6 and 7 */
        static const uint8_t color[4] = { 1, 2, 3, 7 };
        uint32_t c = color[name >> 6];
        p[0] |= bits[v >> 4] * c;
        p[1] |= bits[v & 15] * c;
        break;
    }
    }
}

/* ---- the line buffer -------------------------------------------------------------
 * 48 bytes; the address counter has 63 positions, and nobody answers in the
 * others. It is held at 0 until cycle 8. */

static void buf_advance(int x)
{
    buf_pos = x < 8 || buf_pos == 62 ? 0 : buf_pos + 1;
}

static uint8_t buf_read(void)           { return buf_pos < 48 ? buf[buf_pos] : 0xFF; }
static void    buf_write(uint8_t v)     { if (buf_pos < 48) buf[buf_pos] = v; }

static uint16_t msc_next(void)          /* the counter wraps inside a 4K block */
{
    return (uint16_t)((msc & 0xF000) | ((msc + 1) & 0x0FFF));
}

/* A line after the first one of a bitmap mode shows the line buffer again.
 * No DMA is involved, so it is all done as soon as the pattern is known. */
static void replay_bitmap(void)
{
    clear_playfield();
    buf_pos = 0;
    for (int x = 8; x < LINE_CYCLES; x++)
        if (pat->use[x] & T_BITMAP) {
            show_bitmap(x, buf_read());
            buf_advance(x);
        }
}

/* The taps of cycle x get their byte, from DMA or whatever was on the bus. */
static void deliver(int x, uint8_t taps, uint8_t v)
{
    if (taps & T_NAME) {
        if (L.first) {
            buf_write(v);
            msc = msc_next();
        } else
            v = buf_read();
        names[x & 7] = v;
        buf_advance(x);
    }
    if (taps & T_BITMAP) {
        if (L.first) {
            buf_write(v);
            msc = msc_next();
        } else
            v = buf_read();
        /* fetches in two cycles running: the first one's data is read out
         * of the buffer when the address has already moved on */
        if (x > 0 && (pat->use[x - 1] & T_BITMAP))
            show_bitmap(x - 1, v);
        if (x == LINE_CYCLES - 1 || !(pat->use[x + 1] & T_BITMAP))
            show_bitmap(x, v);
        buf_advance(x);
    }
    if (taps & T_SHAPE)
        show_shape(x, names[(x - 3) & 7], v);
}

/* ---- DMA ------------------------------------------------------------------------ */

static uint8_t dma(uint16_t a)
{
    const uint8_t *page = mach_rd[a >> 8];
    return mach_bus = page ? page[a & 0xFF] : antic_mem(a);
}

static uint16_t pm_address(int what)    /* 0-3 a player, -1 the missiles */
{
    if (dmactl & 0x10)
        return (uint16_t)((pmbase & 0xF8) << 8 | (0x400 + what * 0x100) | antic_line);
    return (uint16_t)(((pmbase & 0xFC) << 8 | (0x200 + what * 0x80)) + (antic_line >> 1));
}

static uint16_t dl_next(void)           /* wraps inside a 1K block */
{
    return (uint16_t)((dlist & 0xFC00) | ((dlist + 1) & 0x03FF));
}

/* GTIA does not know what ANTIC fetches. It takes the first byte for which
 * the CPU is halted in horizontal blank for the missiles, and the bytes on
 * the bus two to five cycles later for the players. */
static void pm_halted(int x, uint8_t v)
{
    pm_wait = 0;
    if (gtia_gractl & 1)
        gtia_dma(4, v);
    if (gtia_gractl & 2) {
        pm_first = (uint8_t)x;
        at_pm = (uint8_t)(x + 3);
        next_rare();
    }
}

/* The usual cases, in which a cycle has one purpose; -1 if it is not one. */
static int plain_cycle(int x, uint8_t use)
{
    if (use == C_REFRESH)
        return 1;
    if (use == (T_SHAPE | C_DMA)) {
        uint8_t name;
        if (L.first)
            name = names[(x - 3) & 7];
        else {                              /* the name's own tap was 3 cycles ago */
            name = buf_read();
            buf_advance(x);
        }
        show_shape(x, name, dma(shape_address(name)));
        return 1;
    }
    if (use == (T_BITMAP | C_DMA)) {
        uint8_t v = dma(msc);
        msc = msc_next();
        buf_write(v);
        buf_advance(x);
        show_bitmap(x, v);
        return 1;
    }
    if (use == (T_NAME | C_DMA)) {
        uint8_t v = names[x & 7] = dma(msc);
        msc = msc_next();
        buf_write(v);
        buf_advance(x);
        return 1;
    }
    return -1;
}

/* The general case. If several requests fall on one cycle, all addresses
 * are on the bus at once (and the result is their AND), and everybody gets
 * the byte. */
static int any_cycle(int x, uint8_t use, uint16_t address, int wanted)
{
    uint8_t taps = use & (T_NAME | T_BITMAP | T_SHAPE);
    if (!L.first && !L.literal) {           /* names and bitmaps are replayed */
        taps &= T_SHAPE;
        if (taps) {
            names[(x - 3) & 7] = buf_read();
            buf_advance(x);
        }
    }
    if (use & C_DMA) {
        wanted = 1;
        if (L.first && (taps & (T_NAME | T_BITMAP)))
            address &= msc;
        if (taps & T_SHAPE)
            address &= shape_address(names[(x - 3) & 7]);
    }
    if (use & C_PLAYER) {
        wanted = 1;
        address &= pm_address(x - 2);
    }
    if (use & C_ADDRESS) {
        wanted = 1;
        address &= dlist;
    }
    if (!wanted) {
        if (use & C_REFRESH) {              /* nobody drives the bus */
            if (taps)
                deliver(x, taps, mach_bus);
            return 1;
        }
        if (taps & (L.first ? T_NAME | T_BITMAP | T_SHAPE : T_SHAPE)) {
            /* they will get the byte the CPU is about to move */
            capture_taps = taps;
            at_capture = (uint8_t)(x + 1);
            next_rare();
        } else if (taps)
            deliver(x, taps, 0);
        return 0;
    }
    uint8_t v = dma(address);
    if (taps)
        deliver(x, taps, v);
    if (use & C_ADDRESS) {
        dlist = dl_next();
        if (x == 6)
            L.address_lo = v;
        else {
            uint16_t a = (uint16_t)(v << 8 | L.address_lo);
            if (MODE == 1) {
                dlist = a;
                L.jvb = (ir & 0x40) != 0;
            } else
                msc = a;
        }
    }
    return 1;
}

/* ---- scan lines --------------------------------------------------------------- */

static int lines(void) { return machine_ntsc() ? 262 : 312; }

static uint8_t end_row(void)
{
    return L.vs_end ? vscrol : MODE == 0 ? (ir >> 4) & 7 : (uint8_t)(mode_height[MODE] - 1);
}

/* cycle 109: is this the last scan line of the mode line? */
static void check_end(void)
{
    if (!L.end_known) {
        L.ended = L.row == end_row();
        L.end_known = 1;
    }
}

/* Cycle 0 or 1: the instruction register has what this line shows. */
static void begin_mode(void)
{
    playfield.hires = HIRES;
    playfield.scrolled = SCROLLED;
    playfield.unblanked = !L.active && HIRES;
    if (!L.literal) {                       /* do old bits in the clock last? */
        uint8_t ring = L.ring2;
        for (int x = 2; x < 8 && ring; x++)
            ring = clock_step(ring, x);
        L.literal = ring != 0;
    }
    if (L.literal) {
        memset(special.use, 0, 2);
        build(&special, 2, 1, L.ring2, 0);
        special.next[0] = special.next[1];
        pat = &special;
        set_chars();
    } else {
        choose_pattern();
        set_chars();
        if (L.active && !L.first && MODE >= 8)
            replay_bitmap();
    }
}

/* cycle 1 of a new mode line: the display list instruction. With DMA off
 * the one in the register is executed again. */
static int instruction(void)
{
    int on = (dmactl_latched() & 0x20) && !L.jvb;
    int taken = 0, vs_before = VSCROLLED;
    if (L.literal)
        taken = any_cycle(1, special.use[1], on ? dlist : 0xFFFF, on);
    else if (on) {
        dma(dlist);
        taken = 1;
    }
    if (on) {
        ir = mach_bus;
        dlist = dl_next();
    }
    L.vs_end = !VSCROLLED && vs_before;
    L.row = VSCROLLED && !vs_before ? vscrol : 0;
    begin_mode();
    return taken;
}

/* cycle 0 */
static int line_start(void)
{
    if (at_capture == LINE_CYCLES)              /* the last cycle's byte */
        deliver(LINE_CYCLES - 1, capture_taps, mach_bus);
    check_end();
    uint8_t ring = clock_step(pat->ring[LINE_CYCLES - 1], LINE_CYCLES - 1);
    gtia_line_end();
    sound_line();

    antic_line_clock += LINE_CYCLES;
    if (++antic_line >= lines())
        antic_line = 0;
    if (antic_line == VBL_LINE) {
        ir &= 0xBF;
        L.jvb = 0;
        antic_frames++;
    }
    L.active = antic_line >= FIRST_LINE && antic_line < VBL_LINE;
    L.first = L.active && (L.ended || antic_line == FIRST_LINE);
    L.row = (L.row + 1) & 15;
    L.end_known = 0;
    playfield.visible = L.active;
    clear_playfield();
    buf_pos = 0;
    pm_wait = (gtia_gractl & 3) != 0;

    at_list = L.first ? 1 : NEVER;
    at_nmi = L.active ? (L.first || (ir & 0x80) ? 6 : NEVER) : antic_line == VBL_LINE ? 6 : NEVER;
    at_wsync = wsync_pipe ? 0 : antic_rdy_low ? 105 : NEVER;
    at_capture = at_pm = NEVER;

    /* bits in the closed part of the DMA clock mean that it never stopped */
    if (!L.active)
        ring = 0;
    L.literal = (ring & ((1 << mode_rate[MODE]) - 1)) != 0;
    L.ring2 = ring ? clock_step(clock_step(ring, 0), 1) : 0;
    uint8_t use = 0;
    if (L.literal) {
        build(&special, 0, -1, ring, 0);
        use = special.use[0];
        pat = &special;
    } else if (L.first)
        pat = &idle;
    if (!L.first)
        begin_mode();

    /* players need missile DMA too, or GTIA would count wrong */
    int missiles = L.active && (dmactl_latched() & 0x0C), taken = 0;
    if (missiles || use)
        taken = any_cycle(0, use, missiles ? pm_address(-1) : 0xFFFF, missiles);
    return taken;
}

/* what happens in some lines only, in cycle x */
static int rare_cycle(int x)
{
    int taken = 0;
    if (x == at_capture) {                      /* the byte the CPU moved in the last cycle */
        at_capture = NEVER;
        deliver(x - 1, capture_taps, mach_bus);
    }
    if (x == at_pm) {                           /* so was this one, a player's */
        int i = x - pm_first - 3;
        gtia_dma(i, mach_bus);
        at_pm = i < 3 ? (uint8_t)(x + 1) : NEVER;
    }
    if (x == at_list) {
        at_list = NEVER;
        taken = instruction();
    }
    if (x == at_nmi)
        switch (x) {
        case 6:                                 /* does this line interrupt? */
            nmi_bit = !L.active ? 0x40 : (ir & 0x80) && L.row == end_row() ? 0x80 : 0;
            at_nmi = nmi_bit ? 7 : NEVER;
            break;
        case 7:
            nmist = (uint8_t)((nmist & 0x3F) | nmi_bit);
            nmist_when = mach_clock;
            nmi_now = nmien & nmi_bit;
            at_nmi = 8;
            break;
        case 8:
            if (nmi_now)
                cpu_nmi();
            at_nmi = !nmi_now && (nmien & nmi_bit) ? 9 : NEVER;
            break;
        default:                                /* enabled only in cycle 7 */
            cpu_nmi();
            at_nmi = NEVER;
            break;
        }
    if (x == at_wsync) {                        /* a write takes two cycles to act */
        wsync_pipe <<= 1;
        if (wsync_pipe & 4)
            antic_rdy_low = 1;
        wsync_pipe &= 3;
        if (x == 105)
            antic_rdy_low = 0;
        at_wsync = wsync_pipe ? (uint8_t)(x + 1) : antic_rdy_low && x < 105 ? 105 : NEVER;
    }
    next_rare();
    return taken;
}

/* when to come back */
static void find_next(int x)
{
    int n = pat->next[x];
    if (at_any < n)
        n = at_any;
    antic_next = antic_line_clock + (uint32_t)n;
}

int antic_cycle(void)
{
    int x = (int)(mach_clock - antic_line_clock), taken = 0;
    if (x >= LINE_CYCLES) {
        taken = line_start();
        x = 0;
        next_rare();
        if (x == at_any)
            rare_cycle(x);
    } else {
        if (x == at_any)
            taken = rare_cycle(x);
        uint8_t use = pat->use[x];
        if (use) {
            int t = L.literal ? -1 : plain_cycle(x, use);
            if (t < 0)
                t = any_cycle(x, use, 0xFFFF, 0);
            taken |= t;
        }
    }
    if (taken && pm_wait && x <= 16)
        pm_halted(x, mach_bus);
    find_next(x);
    return taken;
}

/* ---- registers --------------------------------------------------------------- */

/* DMACTL or HSCROL changed: work out the rest of the line again. */
static void rebuild(void)
{
    int x = (int)(mach_clock - antic_line_clock);
    if (x >= LINE_CYCLES - 1 || at_list != NEVER)       /* too late, or nothing decided yet */
        return;
    if (pat != &special) {
        special = *pat;
        pat = &special;
    }
    build(&special, x + 1, x + 1, special.ring[x + 1], special.late[x + 1]);
    if (L.active && !L.first && !L.literal && MODE >= 8)
        replay_bitmap();
}

static int cycle(void) { return (int)(mach_clock - antic_line_clock); }

void antic_write(int reg, uint8_t v)
{
    switch (reg) {
    case 0x0:
        v &= 0x3F;
        if ((dmactl ^ v) & 3)
            gtia_playfield(PF_WIDTH, v & 3);
        dmactl_old = dmactl;
        dmactl_when = mach_clock;
        dmactl = v;
        if ((dmactl_old ^ v) & 0x2F)
            rebuild();
        break;
    case 0x1:
        chactl = v & 7;
        chars.written = 1;
        chars_when = mach_clock;
        break;
    case 0x2: dlist = (uint16_t)((dlist & 0xFF00) | v); break;
    case 0x3: dlist = (uint16_t)((dlist & 0x00FF) | v << 8); break;
    case 0x4: {
        uint8_t old = hscrol;
        hscrol = v & 15;
        if ((old ^ hscrol) & 1)
            gtia_playfield(PF_DELAY, hscrol & 1);
        if ((old ^ hscrol) & 14 && SCROLLED)
            rebuild();
        break;
    }
    case 0x5:
        if (cycle() >= 109)                     /* this line has already been decided */
            check_end();
        vscrol = v & 15;
        break;
    case 0x7: pmbase = v; break;
    case 0x9:
        chbase = v;
        chars.written = 1;
        chars_when = mach_clock;
        break;
    case 0xA:
        wsync_pipe |= 1;
        at_wsync = (uint8_t)(cycle() + 1);
        break;
    case 0xE: nmien = v & 0xC0; break;
    case 0xF:                                   /* NMIRES */
        nmist = (uint8_t)(0x1F | (nmist_when == mach_clock ? nmi_bit : 0));
        break;
    }
    next_rare();
    find_next(cycle());
    mach_reschedule();
}

uint8_t antic_read(int reg)
{
    int x = cycle(), line = antic_line;
    switch (reg) {
    case 0xB:                                   /* VCOUNT, counting in cycle 111 */
        if (x >= 111)
            line++;
        if (line == lines() && x > 111)         /* back to 0 one cycle later */
            line = 0;
        return (uint8_t)(line >> 1);
    case 0xC: return 0x00;                      /* no light pen */
    case 0xD: return 0xFF;
    case 0xF: return nmist;
    default:  return 0xFF;
    }
}

void antic_reset(void)
{
    if (!pairs[255])
        make_tables();
    nmien = 0;
    nmist = 0x1F;
    antic_write(0x0, 0);
    dmactl_old = 0;
    chactl = hscrol = vscrol = pmbase = chbase = 0;
    memset(&chars, 0, sizeof chars);
    ir = 0;
    dlist = msc = 0;
    memset(&L, 0, sizeof L);
    memset(&idle, 0, sizeof idle);
    memset(idle.next, LINE_CYCLES, sizeof idle.next);
    pat = &idle;
    wsync_pipe = 0;
    antic_rdy_low = 0;
    at_list = at_nmi = at_wsync = at_capture = at_pm = NEVER;
    next_rare();
    antic_line = VBL_LINE + 8;                  /* well before the next frame */
    antic_line_clock = mach_clock;
    find_next(0);
    mach_reschedule();
}
