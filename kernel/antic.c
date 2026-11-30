/* antic.c - ANTIC and GTIA, scan line by scan line.
 *
 * ANTIC reads the display list: blank lines, jumps and the 14 graphics
 * modes (2-F) with load memory scan, horizontal and vertical fine
 * scrolling and display list interrupts. It fetches screen data and
 * character shapes with DMA, plus player/missile graphics.
 *
 * GTIA turns each colour clock into a colour. The PRIOR register is
 * evaluated with the enable equations of the GTIA itself, so the
 * "illegal" combinations mix colours (OR them) as the chip does. Also:
 * the hi-res luminance trick of modes 2, 3 and F, multicolour players, the
 * fifth player, GTIA modes 9/10/11 and the 15 collision registers.
 *
 * A line is first built as playfield classes per hi-res pixel:
 *   0 = background, 1-4 = PF0-PF3, 3|LIT = a lit hi-res pixel,
 *   GTIA+v = a GTIA mode pixel of value v. */
#include "antic.h"
#include "lib.h"

struct antic antic;
struct gtia gtia;

static const uint8_t mode_height[16] = { 0, 0, 8, 10, 8, 16, 8, 16, 8, 4, 4, 2, 1, 2, 1, 1 };
/* bytes per mode line in a normal (40 character) playfield */
static const uint8_t mode_bytes[16]  = { 0, 0, 40, 40, 40, 40, 20, 20, 10, 10, 20, 20, 20, 40, 40, 40 };

#define LIT  8
#define GTIA 16

static struct {
    uint8_t ir, mode;
    int blank;                  /* this scan line shows no playfield */
    int row, row_end;           /* current row in the mode line, last row */
    int first;                  /* first scan line of this mode line */
    int jvb;                    /* waiting for vertical blank */
    int prev_vs;                /* previous mode line had vertical scrolling */
    int last_was_mode;          /* the instruction now ending fetched data */
    uint16_t msc;               /* memory scan counter */
    int bytes, left;            /* bytes fetched, colour clock of the first */
    uint8_t data[64];           /* fetched screen data (char codes or bitmap) */
} a;

static uint8_t cls[512];        /* hi-res pixels, indexed from colour clock 0 */

/* ---- registers ------------------------------------------------------------ */

static uint16_t sel[16][16];    /* [playfield bits][player bits] -> enabled registers */
static uint8_t mix[16][16];     /* ... -> resulting colour */
static int sel_prior = -1, mix_dirty = 1;

void antic_reset(void)
{
    memset(&antic, 0, sizeof antic);
    memset(&gtia, 0, sizeof gtia);
    memset(&a, 0, sizeof a);
    antic.nmist = 0x1F;
    a.blank = 1;
    sel_prior = -1;
    mix_dirty = 1;
}

void antic_write(int reg, uint8_t v)
{
    switch (reg) {
    case 0x0: antic.dmactl = v & 0x3F; break;
    case 0x1: antic.chactl = v & 7; break;
    case 0x2: antic.dlist = (uint16_t)((antic.dlist & 0xFF00) | v); break;
    case 0x3: antic.dlist = (uint16_t)((antic.dlist & 0x00FF) | v << 8); break;
    case 0x4: antic.hscrol = v & 15; break;
    case 0x5: antic.vscrol = v & 15; break;
    case 0x7: antic.pmbase = v; break;
    case 0x9: antic.chbase = v; break;
    case 0xE: antic.nmien = v & 0xC0; break;
    case 0xF: antic.nmist = 0x1F; break;     /* NMIRES */
    }
}

uint8_t antic_read(int reg, int line)
{
    switch (reg) {
    case 0xB: return (uint8_t)(line >> 1);   /* VCOUNT */
    case 0xC: case 0xD: return 0;            /* light pen */
    case 0xF: return antic.nmist;
    default:  return 0xFF;
    }
}

void gtia_write(int reg, uint8_t v)
{
    if (reg < 4)        gtia.hposp[reg] = v;
    else if (reg < 8)   gtia.hposm[reg - 4] = v;
    else if (reg < 12)  gtia.sizep[reg - 8] = v & 3;
    else if (reg == 12) gtia.sizem = v;
    else if (reg < 17)  gtia.grafp[reg - 13] = v;
    else if (reg == 17) gtia.grafm = v;
    else if (reg < 22)  { gtia.colpm[reg - 18] = v & 0xFE; mix_dirty = 1; }
    else if (reg < 26)  { gtia.colpf[reg - 22] = v & 0xFE; mix_dirty = 1; }
    else if (reg == 26) { gtia.colbk = v & 0xFE; mix_dirty = 1; }
    else if (reg == 27) { gtia.prior = v; mix_dirty = 1; }
    else if (reg == 28) gtia.vdelay = v;
    else if (reg == 29) gtia.gractl = v & 7;
    else if (reg == 30) {                   /* HITCLR */
        memset(gtia.mpf, 0, 4); memset(gtia.ppf, 0, 4);
        memset(gtia.mpl, 0, 4); memset(gtia.ppl, 0, 4);
    } else
        gtia.consol_out = v;
}

uint8_t gtia_read(int reg)
{
    if (reg < 4)  return gtia.mpf[reg];
    if (reg < 8)  return gtia.ppf[reg - 4];
    if (reg < 12) return gtia.mpl[reg - 8];
    if (reg < 16) return gtia.ppl[reg - 12];
    return 0xFF;
}

/* The GTIA priority logic: which colour registers are enabled for a
 * combination of playfields and players. Bits 0-3 COLPM0-3, 4-7
 * COLPF0-3, 8 COLBK; the colours of all enabled registers are ORed. */
static void build_sel(void)
{
    int pr = gtia.prior;
    int pri0 = pr & 1, pri1 = (pr >> 1) & 1, pri2 = (pr >> 2) & 1, pri3 = (pr >> 3) & 1;
    int multi = (pr >> 5) & 1;
    int pri01 = pri0 | pri1, pri12 = pri1 | pri2, pri23 = pri2 | pri3, pri03 = pri0 | pri3;
    for (int pf = 0; pf < 16; pf++)
        for (int p = 0; p < 16; p++) {
            int p0 = p & 1, p1 = (p >> 1) & 1, p2 = (p >> 2) & 1, p3 = (p >> 3) & 1;
            int f0 = pf & 1, f1 = (pf >> 1) & 1, f2 = (pf >> 2) & 1, f3 = (pf >> 3) & 1;
            int p01 = p0 | p1, p23 = p2 | p3, f01 = f0 | f1, f23 = f2 | f3;
            int sp0 = p0 && !(f01 && pri23) && !(pri2 && f23);
            int sp1 = p1 && !(f01 && pri23) && !(pri2 && f23) && (!p0 || multi);
            int sp2 = p2 && !p01 && !(f23 && pri12) && !(f01 && !pri0);
            int sp3 = p3 && !p01 && !(f23 && pri12) && !(f01 && !pri0) && (!p2 || multi);
            int sf3 = f3 && !(p23 && pri03) && !(p01 && !pri2);
            int sf0 = f0 && !(p23 && pri0) && !(p01 && pri01) && !sf3;
            int sf1 = f1 && !(p23 && pri0) && !(p01 && pri01) && !sf3;
            int sf2 = f2 && !(p23 && pri03) && !(p01 && !pri2) && !sf3;
            int sb = !p01 && !p23 && !f01 && !f23;
            sel[pf][p] = (uint16_t)(sp0 | sp1 << 1 | sp2 << 2 | sp3 << 3 | sf0 << 4 |
                                    sf1 << 5 | sf2 << 6 | sf3 << 7 | sb << 8);
        }
    sel_prior = pr & 0x2F;
    mix_dirty = 1;
}

static void build_mix(void)
{
    uint8_t reg[9];
    memcpy(reg, gtia.colpm, 4);
    memcpy(reg + 4, gtia.colpf, 4);
    reg[8] = gtia.colbk;
    for (int pf = 0; pf < 16; pf++)
        for (int p = 0; p < 16; p++) {
            uint16_t s = sel[pf][p];
            uint8_t c = 0;
            for (int i = 0; i < 9; i++)
                if (s & (1 << i))
                    c |= reg[i];
            mix[pf][p] = c;
        }
    mix_dirty = 0;
}

/* ---- display list --------------------------------------------------------- */

static uint8_t dl_byte(void)
{
    uint8_t v = antic_mem(antic.dlist);
    /* the display list counter wraps inside a 1K block */
    antic.dlist = (uint16_t)((antic.dlist & 0xFC00) | ((antic.dlist + 1) & 0x03FF));
    return v;
}

static int pf_width(void)                   /* 0 none, 1 narrow, 2 normal, 3 wide */
{
    return antic.dmactl & 3;
}

static const int width_left[4]  = { 0, 64, 48, 32 };
static const int width_right[4] = { 0, 192, 208, 224 };

static void fetch_line(void)
{
    int w = pf_width();
    if ((a.ir & 0x10) && w && w < 3)        /* horizontal scrolling fetches more */
        w++;
    int nb = mode_bytes[a.mode];
    a.bytes = w == 0 ? 0 : w == 1 ? nb * 4 / 5 : w == 3 ? nb * 6 / 5 : nb;
    a.left = width_left[w] + ((a.ir & 0x10) ? antic.hscrol : 0);
    for (int i = 0; i < a.bytes; i++)       /* 4K wrap of the memory counter */
        a.data[i] = antic_mem((uint16_t)((a.msc & 0xF000) | ((a.msc + i) & 0x0FFF)));
}

int antic_line_start(int line, int *dli)
{
    int stolen = 9;                         /* memory refresh */
    *dli = 0;
    if (line == FIRST_LINE) {
        a.jvb = 0;
        a.row = 0;
        a.row_end = -1;
        a.prev_vs = 0;
        a.last_was_mode = 0;
    }
    if (line < FIRST_LINE || line >= VBL_LINE || !(antic.dmactl & 0x20)) {
        a.blank = 1;
        a.first = 0;
        return stolen;
    }

    if (a.jvb) {
        a.blank = 1;
        a.first = 0;
    } else if (a.row >= a.row_end) {
        /* the previous mode line is done: advance past its data and
         * fetch the next instruction */
        if (a.last_was_mode)
            a.msc = (uint16_t)((a.msc & 0xF000) | ((a.msc + a.bytes) & 0x0FFF));
        a.last_was_mode = 0;
        uint8_t ir = dl_byte();
        stolen++;
        a.ir = ir;
        a.mode = ir & 15;
        a.first = 1;
        if (a.mode == 0) {                  /* 1-8 blank lines */
            a.blank = 1;
            a.row = 0;
            a.row_end = (ir >> 4) & 7;
            a.prev_vs = 0;
        } else if (a.mode == 1) {           /* jump, or jump and wait for VBL */
            uint16_t lo = dl_byte(), hi = dl_byte();
            stolen += 2;
            antic.dlist = (uint16_t)(lo | hi << 8);
            a.blank = 1;
            a.row = a.row_end = 0;
            a.mode = 0;
            a.prev_vs = 0;
            if (ir & 0x40)
                a.jvb = 1;
        } else {
            if (ir & 0x40) {                /* load memory scan */
                uint16_t lo = dl_byte(), hi = dl_byte();
                stolen += 2;
                a.msc = (uint16_t)(lo | hi << 8);
            }
            a.blank = 0;
            int h = mode_height[a.mode];
            int vs = (ir & 0x20) != 0;
            a.row = (vs && !a.prev_vs) ? antic.vscrol : 0;
            a.row_end = (!vs && a.prev_vs) ? antic.vscrol : h - 1;
            if (a.row_end < a.row)          /* the row counter wraps at 16 */
                a.row_end += 16;
            a.prev_vs = vs;
            a.last_was_mode = 1;
            fetch_line();
        }
    } else {
        a.row++;
        a.first = 0;
    }

    if (!a.blank && a.bytes) {
        if (a.first)
            stolen += a.bytes;              /* screen data / character names */
        if (a.mode <= 7)
            stolen += a.bytes;              /* character shapes, every line */
    }
    if (antic.dmactl & 0x08) stolen += 4;   /* players */
    if (antic.dmactl & 0x0C) stolen += 1;   /* missiles */

    /* a display list interrupt on the last line of the instruction (and
     * on every line while a JVB with the DLI bit waits) */
    if ((a.ir & 0x80) && (a.jvb || a.row >= a.row_end)) {
        antic.nmist = (uint8_t)((antic.nmist & ~0x40) | 0x80);
        if (antic.nmien & 0x80)
            *dli = 1;
    }
    if (stolen > LINE_CYCLES - 8)
        stolen = LINE_CYCLES - 8;
    return stolen;
}

/* ---- playfield ------------------------------------------------------------ */

static void playfield(void)
{
    memset(cls, 0, sizeof cls);
    if (a.blank || !pf_width() || !a.bytes)
        return;
    int r = a.row & 15, x = a.left * 2;     /* hi-res pixel position */
    int gt = gtia.prior & 0xC0;
    uint8_t chb = antic.chbase;
    int reflect = antic.chactl & 4;

    for (int i = 0; i < a.bytes; i++) {
        uint8_t v = a.data[i];
        switch (a.mode) {
        case 2: case 3: {
            int fr;
            if (a.mode == 2)
                fr = r & 7;
            else if ((v & 0x60) == 0x60)    /* lower case: descenders at the bottom */
                fr = r < 2 ? -1 : r < 8 ? r : r < 10 ? r - 8 : -1;
            else
                fr = r < 8 ? r : -1;
            uint8_t g = 0;
            if (fr >= 0) {
                if (reflect) fr = 7 - fr;
                g = antic_mem((uint16_t)(((chb & 0xFC) << 8) + (v & 0x7F) * 8 + fr));
            }
            if (v & 0x80) {
                if (antic.chactl & 1) g = 0;            /* blank inverse */
                if (antic.chactl & 2) g = (uint8_t)~g;  /* show inverse */
            }
            for (int b = 0; b < 8; b++)
                cls[x++] = (g & (0x80 >> b)) ? 3 | LIT : 3;
            break;
        }
        case 4: case 5: {
            int fr = a.mode == 5 ? (r >> 1) & 7 : r & 7;
            if (reflect) fr = 7 - fr;
            uint8_t g = antic_mem((uint16_t)(((chb & 0xFC) << 8) + (v & 0x7F) * 8 + fr));
            for (int p = 0; p < 4; p++) {
                int c = (g >> (6 - 2 * p)) & 3;
                uint8_t k = (c == 3 && (v & 0x80)) ? 4 : (uint8_t)c;
                cls[x++] = k;
                cls[x++] = k;
            }
            break;
        }
        case 6: case 7: {
            int fr = a.mode == 7 ? (r >> 1) & 7 : r & 7;
            if (reflect) fr = 7 - fr;
            uint8_t g = antic_mem((uint16_t)(((chb & 0xFE) << 8) + (v & 0x3F) * 8 + fr));
            uint8_t k = (uint8_t)(1 + (v >> 6));
            for (int b = 0; b < 8; b++) {
                uint8_t c = (g & (0x80 >> b)) ? k : 0;
                cls[x++] = c;
                cls[x++] = c;
            }
            break;
        }
        case 8: case 0xA: case 0xD: case 0xE: {     /* 2 bits per pixel */
            int w = a.mode == 8 ? 8 : a.mode == 0xA ? 4 : 2;
            for (int p = 0; p < 4; p++) {
                uint8_t c = (v >> (6 - 2 * p)) & 3;
                for (int k = 0; k < w; k++)
                    cls[x++] = c;
            }
            break;
        }
        case 9: case 0xB: case 0xC: {               /* 1 bit per pixel */
            int w = a.mode == 9 ? 4 : 2;
            for (int b = 0; b < 8; b++) {
                uint8_t c = (v & (0x80 >> b)) ? 1 : 0;
                for (int k = 0; k < w; k++)
                    cls[x++] = c;
            }
            break;
        }
        case 0xF:
            for (int b = 0; b < 8; b++)
                cls[x++] = (v & (0x80 >> b)) ? 3 | LIT : 3;
            break;
        }
    }

    /* GTIA modes regroup the hi-res bits of modes 2, 3 and F into
     * nibbles; mode 10 is one colour clock later than 9 and 11 */
    if (gt && (a.mode == 2 || a.mode == 3 || a.mode == 0xF)) {
        int start = a.left * 2;
        int shift = gt == 0x80 ? 2 : 0;
        for (int p = x - 4; p >= start; p -= 4) {
            int v = 0;
            for (int k = 0; k < 4; k++)
                v = v << 1 | ((cls[p + k] & LIT) ? 1 : 0);
            for (int k = 0; k < 4; k++)
                if (p + k + shift < (int)sizeof cls)
                    cls[p + k + shift] = (uint8_t)(GTIA + v);
        }
        if (shift)
            cls[start] = cls[start + 1] = GTIA + 8;    /* background */
    }

    /* only the DMACTL window is shown (scrolling fetches extra data) */
    int w = pf_width();
    int l = width_left[w] * 2, rgt = width_right[w] * 2;
    memset(cls, 0, (size_t)l);
    memset(cls + rgt, 0, sizeof cls - (size_t)rgt);
}

/* ---- players and missiles ----------------------------------------------- */

static void pm_dma(int line)
{
    if (line < FIRST_LINE || line >= VBL_LINE)
        return;
    int single = antic.dmactl & 0x10;
    uint16_t base = single ? (uint16_t)((antic.pmbase & 0xF8) << 8)
                           : (uint16_t)((antic.pmbase & 0xFC) << 8);
    int l = single ? line : line >> 1;
    if ((antic.dmactl & 0x0C) && (gtia.gractl & 1))
        gtia.grafm = antic_mem((uint16_t)(base + (single ? 768 : 384) + l));
    if ((antic.dmactl & 0x08) && (gtia.gractl & 2))
        for (int i = 0; i < 4; i++)
            gtia.grafp[i] = antic_mem((uint16_t)(base + (single ? 1024 + 256 * i : 512 + 128 * i) + l));
}

static uint8_t pl_bits[256], ms_bits[256];   /* per colour clock */

static int pm_build(void)
{
    static const int mult[4] = { 1, 2, 1, 4 };
    int any = 0;
    memset(pl_bits, 0, sizeof pl_bits);
    memset(ms_bits, 0, sizeof ms_bits);
    for (int i = 0; i < 4; i++) {
        uint8_t g = gtia.grafp[i];
        if (!g)
            continue;
        any = 1;
        int w = mult[gtia.sizep[i]], x = gtia.hposp[i];
        for (int b = 0; b < 8; b++)
            if (g & (0x80 >> b))
                for (int k = 0; k < w; k++)
                    pl_bits[(x + b * w + k) & 255] |= (uint8_t)(1 << i);
    }
    for (int i = 0; i < 4; i++) {
        int g = (gtia.grafm >> (2 * i)) & 3;
        if (!g)
            continue;
        any = 1;
        int w = mult[(gtia.sizem >> (2 * i)) & 3], x = gtia.hposm[i];
        for (int b = 0; b < 2; b++)
            if (g & (2 >> b))
                for (int k = 0; k < w; k++)
                    ms_bits[(x + b * w + k) & 255] |= (uint8_t)(1 << i);
    }
    return any;
}

static uint8_t gtia_pixel(int v)
{
    switch (gtia.prior & 0xC0) {
    case 0x40:                              /* 16 luminances of one hue */
        return (uint8_t)(gtia.colbk | v);
    case 0xC0:                              /* 16 hues at one luminance */
        return v ? (uint8_t)(gtia.colbk | v << 4) : (uint8_t)(gtia.colbk & 0xF0);
    default:                                /* 9 colour registers */
        if (v < 4)  return gtia.colpm[v];
        if (v < 8)  return gtia.colpf[v - 4];
        if (v >= 12) return gtia.colpf[v - 12];
        return gtia.colbk;
    }
}

static inline uint8_t hires_lum(uint8_t c)
{
    return (uint8_t)((c & 0xF0) | (gtia.colpf[1] & 0x0E));
}

void antic_line_draw(int line, uint8_t out[SCR_W])
{
    pm_dma(line);
    playfield();
    int any_pm = pm_build();
    if ((gtia.prior & 0x2F) != sel_prior)
        build_sel();
    if (mix_dirty)
        build_mix();

    const uint8_t *k = cls + 64;            /* colour clock 32 = hi-res pixel 64 */
    if (!any_pm) {
        for (int x = 0; x < SCR_W; x++) {
            uint8_t c = k[x];
            if (c & GTIA)
                out[x] = gtia_pixel(c - GTIA);
            else if (c & LIT)
                out[x] = hires_lum(gtia.colpf[2]);
            else
                out[x] = mix[c ? 1 << (c - 1) : 0][0];
        }
        return;
    }

    int fifth = gtia.prior & 0x10;
    for (int cc = 32; cc < 224; cc++) {
        int p = pl_bits[cc], m = ms_bits[cc];
        int x = (cc - 32) * 2;
        uint8_t c0 = k[x], c1 = k[x + 1];
        if (p | m) {                        /* collisions, once per colour clock */
            int pfc = 0;
            for (int h = 0; h < 2; h++) {
                uint8_t c = h ? c1 : c0;
                if (c & GTIA) continue;
                if (c & LIT) pfc |= 4;
                else if (c && !(c == 3 && (a.mode == 2 || a.mode == 3 || a.mode == 0xF)))
                    pfc |= 1 << (c - 1);
            }
            for (int i = 0; i < 4; i++) {
                if (p & (1 << i)) {
                    gtia.ppf[i] |= (uint8_t)pfc;
                    gtia.ppl[i] |= (uint8_t)(p & ~(1 << i));
                }
                if (m & (1 << i)) {
                    gtia.mpf[i] |= (uint8_t)pfc;
                    gtia.mpl[i] |= (uint8_t)p;
                }
            }
        }
        int pp = fifth ? p : (p | m);
        int extra = (fifth && m) ? 8 : 0;   /* fifth player: missiles are PF3 */
        for (int h = 0; h < 2; h++) {
            uint8_t c = h ? c1 : c0, col;
            if (c & GTIA)
                col = (pp || extra) ? mix[extra][pp] : gtia_pixel(c - GTIA);
            else {
                int pf = (c & 7) ? 1 << ((c & 7) - 1) : 0;
                col = mix[pf | extra][pp];
                if (c & LIT)
                    col = hires_lum(col);
            }
            out[x + h] = col;
        }
    }
}
