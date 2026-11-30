/* display.c - what ANTIC and GTIA do on the Atari.
 *
 * GRAPHICS modes 0-15 with their real geometry: e.g. GRAPHICS 3 is 40x24
 * pixels, each 8x8 hi-res pixels, two bits per pixel, 10 bytes per line.
 * Colours come from the colour registers like on the Atari:
 *   two-colour modes    0 = COLBK, 1 = COLPF0
 *   four-colour modes   0 = COLBK, 1 = COLPF0, 2 = COLPF1, 3 = COLPF2
 *   GR.0 / GR.8         0 = COLPF2, 1 = luminance of COLPF1 on hue of COLPF2
 *   GR.1 / GR.2         character bits 6-7 pick COLPF0-3 on COLBK
 */
#include "display.h"
#include "atari.h"
#include "video.h"
#include "lib.h"
#include "machine.h"

struct mode {
    uint8_t text;       /* 0 = bitmap, else ANTIC character mode 2/4/5/6/7 */
    uint8_t antic;
    uint8_t lines, lines_split;
    uint8_t scan;       /* scan lines per mode line */
    uint8_t bytes;      /* bytes per mode line */
    uint8_t bpp;        /* bitmap: bits per pixel */
    uint8_t pxw;        /* hi-res pixels per pixel (bitmap) / per glyph bit (text) */
    uint16_t pf_size;   /* memory taken from RAMTOP, incl. the text window */
    uint8_t hop;        /* $10: display list may not cross 1K, $20: 4K LMS */
    uint16_t width;     /* positions across */
};

static const struct mode modes[16] = {
    /* text antic lines split scan bytes bpp pxw pf_size hop width */
    { 2, 0x2,  24,  24,  8, 40, 0, 1, 0x03C0, 0x00,  40 },   /* 0  */
    { 6, 0x6,  24,  20,  8, 20, 0, 2, 0x0280, 0x00,  20 },   /* 1  */
    { 7, 0x7,  12,  10, 16, 20, 0, 2, 0x0190, 0x00,  20 },   /* 2  */
    { 0, 0x8,  24,  20,  8, 10, 2, 8, 0x0190, 0x00,  40 },   /* 3  */
    { 0, 0x9,  48,  40,  4, 10, 1, 4, 0x0280, 0x00,  80 },   /* 4  */
    { 0, 0xA,  48,  40,  4, 20, 2, 4, 0x0460, 0x00,  80 },   /* 5  */
    { 0, 0xB,  96,  80,  2, 20, 1, 2, 0x0820, 0x00, 160 },   /* 6  */
    { 0, 0xD,  96,  80,  2, 40, 2, 2, 0x0FA0, 0x10, 160 },   /* 7  */
    { 0, 0xF, 192, 160,  1, 40, 1, 1, 0x1EB0, 0x30, 320 },   /* 8  */
    { 0, 0xF, 192, 192,  1, 40, 4, 4, 0x1EB0, 0x30,  80 },   /* 9  GTIA */
    { 0, 0xF, 192, 192,  1, 40, 4, 4, 0x1EB0, 0x30,  80 },   /* 10 GTIA */
    { 0, 0xF, 192, 192,  1, 40, 4, 4, 0x1EB0, 0x30,  80 },   /* 11 GTIA */
    { 4, 0x4,  24,  20,  8, 40, 0, 2, 0x0460, 0x00,  40 },   /* 12 */
    { 5, 0x5,  12,  10, 16, 40, 0, 2, 0x0280, 0x00,  40 },   /* 13 */
    { 0, 0xC, 192, 160,  1, 20, 1, 2, 0x0FA0, 0x10, 160 },   /* 14 */
    { 0, 0xE, 192, 160,  1, 40, 2, 2, 0x1EB0, 0x30, 160 },   /* 15 */
};

static struct {
    int mode, split, lines;
    const struct mode *m;
    uint16_t savmsc, txtmsc;
    uint8_t gtia_bk;            /* COLBK used for the last GTIA 9/11 drawing */
    int dirty;                  /* full redraw pending */
    int dma;
} d = { 0, 0, 24, &modes[0], 0x9C40, 0x9F60, 0, 0, 1 };

int display_mode(void)            { return d.mode; }
int display_split(void)           { return d.split; }
int display_width(void)           { return d.m->width; }
int display_height(void)          { return d.m->lines; }
int display_is_text(void)         { return d.m->text != 0; }
uint16_t display_savmsc(void)     { return d.savmsc; }
int display_bytes_per_line(void)  { return d.m->bytes; }
int display_bpp(void)             { return d.m->text ? 8 : d.m->bpp; }

/* ---- drawing ------------------------------------------------------------ */

static uint8_t pix[PF_W];

static void put_rows(int x, int y, int n, int scan)
{
    for (int s = 0; s < scan; s++)
        video_span(x, y + s, pix, n);
}

static const uint8_t *glyph_base(int half)
{
    uint8_t chbas = vmem[CHBAS];
    return vmem + ((half ? chbas & 0xFE : chbas & 0xFC) << 8);
}

/* ANTIC mode 2 character (GR.0 and the text window) at cell (col, row). */
static void draw_mode2(uint8_t code, int col, int y0)
{
    const uint8_t *font = glyph_base(0) + (code & 0x7F) * 8;
    uint8_t chact = vmem[CHACT];
    for (int r = 0; r < 8; r++) {
        uint8_t g = font[(chact & 4) ? 7 - r : r];
        if (code & 0x80) {
            if (chact & 1) g = 0;           /* blank inverse characters */
            if (chact & 2) g = (uint8_t)~g; /* show them inverted */
        }
        for (int b = 0; b < 8; b++)
            pix[b] = (g & (0x80 >> b)) ? CR_HIFG : CR_PF2;
        video_span(col * 8, y0 + r, pix, 8);
    }
}

static void draw_char(uint8_t code, int col, int y0)
{
    const struct mode *m = d.m;
    switch (m->text) {
    case 2:
        draw_mode2(code, col, y0);
        return;
    case 6:
    case 7: {                               /* 20 columns, 64 characters, 4 colours */
        const uint8_t *font = glyph_base(1) + (code & 0x3F) * 8;
        uint8_t fg = (uint8_t)(CR_PF0 + (code >> 6));
        int tall = m->text == 7 ? 2 : 1;
        for (int r = 0; r < 8; r++) {
            uint8_t g = font[r];
            for (int b = 0; b < 8; b++)
                pix[2 * b] = pix[2 * b + 1] = (g & (0x80 >> b)) ? fg : CR_BK;
            put_rows(col * 16, y0 + r * tall, 16, tall);
        }
        return;
    }
    default: {                              /* ANTIC 4/5: four-colour characters */
        const uint8_t *font = glyph_base(0) + (code & 0x7F) * 8;
        int tall = m->text == 5 ? 2 : 1;
        for (int r = 0; r < 8; r++) {
            uint8_t g = font[r];
            for (int p = 0; p < 4; p++) {
                int v = (g >> (6 - 2 * p)) & 3;
                uint8_t c = v == 0 ? CR_BK : v == 1 ? CR_PF0 : v == 2 ? CR_PF1
                          : (code & 0x80) ? CR_PF3 : CR_PF2;
                pix[2 * p] = pix[2 * p + 1] = c;
            }
            put_rows(col * 8, y0 + r * tall, 8, tall);
        }
        return;
    }
    }
}

static uint8_t gtia_color(int v)
{
    uint8_t bk = vmem[COLOR4];
    switch (d.mode) {
    case 9:  return (uint8_t)(((bk & 0xF0) | v) >> 1);            /* 16 luminances */
    case 11: return (uint8_t)(((v << 4) | (bk & 0x0E)) >> 1);       /* 16 hues */
    default: return v < 4 ? (uint8_t)(CR_PM0 + v) : v < 8 ? (uint8_t)(CR_PF0 + v - 4) : CR_BK;
    }
}

static void draw_bitmap_byte(uint8_t v, int c, int y0)
{
    const struct mode *m = d.m;
    int per_byte = 8 / m->bpp, n = 0;
    for (int i = 0; i < per_byte; i++) {
        uint8_t color;
        if (m->bpp == 1) {
            int bit = (v >> (7 - i)) & 1;
            color = d.mode == 8 ? (bit ? CR_HIFG : CR_PF2) : (bit ? CR_PF0 : CR_BK);
        } else if (m->bpp == 2) {
            int val = (v >> (6 - 2 * i)) & 3;
            color = val == 0 ? CR_BK : (uint8_t)(CR_PF0 + val - 1);
        } else {
            color = gtia_color(i == 0 ? v >> 4 : v & 15);
        }
        for (int k = 0; k < m->pxw; k++)
            pix[n++] = color;
    }
    put_rows(c * per_byte * m->pxw, y0, n, m->scan);
}

static void draw_line_byte(int r, int c)
{
    uint8_t v = vmem[(uint16_t)(d.savmsc + r * d.m->bytes + c)];
    if (d.m->text)
        draw_char(v, c, r * d.m->scan);
    else
        draw_bitmap_byte(v, c, r * d.m->scan);
}

static void draw_window_cell(int row, int col)
{
    draw_mode2(vmem[(uint16_t)(d.txtmsc + row * 40 + col)], col, d.lines * d.m->scan + row * 8);
}

void display_write(uint16_t addr)
{
    if (machine_active)                     /* ANTIC draws the picture */
        return;
    if (!d.dma)
        return;
    uint16_t off = (uint16_t)(addr - d.savmsc);
    if (off < d.lines * d.m->bytes) {
        draw_line_byte(off / d.m->bytes, off % d.m->bytes);
        return;
    }
    if (d.split) {
        off = (uint16_t)(addr - d.txtmsc);
        if (off < 160) {
            draw_window_cell(off / 40, off % 40);
            return;
        }
    }
    /* a write into the character set in use: redraw text later */
    if (d.m->text || d.split) {
        uint16_t font = (uint16_t)((vmem[CHBAS] & 0xFC) << 8);
        if ((uint16_t)(addr - font) < 1024)
            d.dirty = 1;
    }
}

void display_redraw(void)
{
    if (machine_active)                     /* ANTIC draws the picture */
        return;
    d.dirty = 0;
    video_fill_border();
    if (!d.dma) {
        video_fill(0, 0, PF_W, PF_H, CR_BK);
        return;
    }
    for (int r = 0; r < d.lines; r++)
        for (int c = 0; c < d.m->bytes; c++)
            draw_line_byte(r, c);
    if (d.split)
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 40; c++)
                draw_window_cell(r, c);
}

void display_colors(void)
{
    if (machine_active)                     /* ANTIC draws the picture */
        return;
    uint8_t c[9];
    for (int i = 0; i < 9; i++) {
        c[i] = vmem[PCOLR0 + i];
        c[i] = (uint8_t)((c[i] ^ vmem[COLRSH]) & vmem[DRKMSK]);   /* attract mode */
    }
    for (int i = 0; i < 4; i++)
        video_set_reg((uint8_t)(CR_PM0 + i), c[i]);
    for (int i = 0; i < 4; i++)
        video_set_reg((uint8_t)(CR_PF0 + i), c[4 + i]);
    video_set_reg(CR_BK, c[8]);
    video_set_reg(CR_HIFG, (uint8_t)((c[6] & 0xF0) | (c[5] & 0x0E)));
    if ((d.mode == 9 || d.mode == 11) && vmem[COLOR4] != d.gtia_bk) {
        d.gtia_bk = vmem[COLOR4];
        d.dirty = 1;
    }
}

void display_config(void)
{
    uint8_t dma = vmem[SDMCTL];
    d.dma = (dma & 0x20) && (dma & 3);
    d.dirty = 1;
}

void display_service(void)
{
    if (machine_active)                     /* ANTIC draws the picture */
        return;
    if (d.dirty)
        display_redraw();
}

/* ---- opening a mode -------------------------------------------------------
 * Same arithmetic as the OS: the playfield ends at RAMTOP, the display list
 * sits just below it (or below the next page down for the big modes), and
 * MEMTOP ends one byte below the display list. In GRAPHICS 0 with RAMTOP
 * $A0 that gives screen $9C40 (40000), display list $9C20 (39968) and
 * MEMTOP $9C1F (39967). */
static void build_display_list(uint16_t dl, int split)
{
    const struct mode *m = d.m;
    uint16_t p = dl, addr = d.savmsc;
    vmem[p++] = 0x70;
    vmem[p++] = 0x70;
    vmem[p++] = 0x70;                       /* 24 blank scan lines */
    for (int i = 0; i < d.lines; i++, addr += m->bytes) {
        if (i == 0 || ((m->hop & 0x20) && (addr & 0x0FFF) == 0)) {
            vmem[p++] = (uint8_t)(0x40 | m->antic);   /* load memory scan */
            pokew_raw(p, addr);
            p += 2;
        } else {
            vmem[p++] = m->antic;
        }
    }
    if (split) {
        vmem[p++] = 0x42;
        pokew_raw(p, d.txtmsc);
        p += 2;
        vmem[p++] = 0x02;
        vmem[p++] = 0x02;
        vmem[p++] = 0x02;
    }
    vmem[p++] = 0x41;                       /* jump and wait for vertical blank */
    pokew_raw(p, dl);
}

int display_open(int mode, int split, int clear)
{
    mode &= 15;
    if (mode == 0) {
        split = 0;
        clear = 1;
    }
    if (mode >= 9 && mode <= 11)
        split = 0;
    const struct mode *m = &modes[mode];
    unsigned ramtop = (unsigned)vmem[RAMTOP] << 8;
    if (ramtop < m->pf_size + 0x200u)
        goto no_memory;

    uint16_t savmsc = (uint16_t)(ramtop - m->pf_size);
    int lines = split ? m->lines_split : m->lines;
    uint16_t base = m->hop ? (uint16_t)((savmsc & 0xFF00) - 0x100) : savmsc;
    int dl_size = 8 + lines + (split ? 6 : 0) + ((m->hop & 0x20) ? 3 : 0);
    uint16_t dl = (uint16_t)(base - dl_size);
    if ((uint16_t)(dl - 1) < peekw(APPMHI))
        goto no_memory;

    d.mode = mode;
    d.split = split;
    d.lines = lines;
    d.m = m;
    d.savmsc = savmsc;
    d.txtmsc = (uint16_t)(ramtop - 160);
    d.gtia_bk = vmem[COLOR4];

    pokew_raw(SAVMSC, savmsc);
    pokew_raw(TXTMSC, d.txtmsc);
    pokew_raw(MEMTOP, (uint16_t)(dl - 1));
    pokew_raw(SDLSTL, dl);
    vmem[DINDEX] = (uint8_t)mode;
    vmem[TINDEX] = 0;
    vmem[BOTSCR] = split ? 4 : 24;
    vmem[SWPFLG] = 0;
    vmem[ROWCRS] = 0;
    pokew_raw(COLCRS, mode == 0 ? vmem[LMARGN] : 0);
    vmem[OLDROW] = 0;
    pokew_raw(OLDCOL, 0);
    vmem[TXTROW] = 0;
    pokew_raw(TXTCOL, vmem[LMARGN]);
    pokew_raw(OLDADR, 0);
    pokew_raw(TXTOLD + 4, 0);

    if (clear)
        memset(vmem + savmsc, 0, ramtop - savmsc);
    else if (split)
        memset(vmem + d.txtmsc, 0, 160);
    build_display_list(dl, split);
    display_config();
    display_colors();
    display_redraw();
    return 0;

no_memory:
    if (mode != 0)
        display_open(0, 0, 1);
    return 147;
}
