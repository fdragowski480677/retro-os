/* display.c - the GRAPHICS modes, the way the OS sets them up.
 *
 * GRAPHICS modes 0-15 with their real geometry: e.g. GRAPHICS 3 is 40x24
 * pixels, each 8x8 hi-res pixels, two bits per pixel, 10 bytes per line.
 * Opening a mode only builds a display list and screen memory and sets the
 * OS variables (SDLSTL, SAVMSC, MEMTOP ...); the vertical blank copies the
 * shadow registers to ANTIC and GTIA, which draw the picture.
 */
#include "display.h"
#include "atari.h"
#include "lib.h"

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
} d = { 0, 0, 24, &modes[0], 0x9C40, 0x9F60 };

int display_mode(void)            { return d.mode; }
int display_split(void)           { return d.split; }
int display_width(void)           { return d.m->width; }
int display_height(void)          { return d.m->lines; }
int display_is_text(void)         { return d.m->text != 0; }
uint16_t display_savmsc(void)     { return d.savmsc; }
int display_bytes_per_line(void)  { return d.m->bytes; }
int display_bpp(void)             { return d.m->text ? 8 : d.m->bpp; }

/* ---- opening a mode -------------------------------------------------------
 * Same arithmetic as the OS: the playfield ends at RAMTOP, the display list
 * sits just below it (or below the page the screen starts in, for the big modes), and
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
    uint16_t base = m->hop ? (uint16_t)(savmsc & 0xFF00) : savmsc;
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
    vmem[GPRIOR] = mode == 9 ? 0x40 : mode == 10 ? 0x80 : mode == 11 ? 0xC0 : 0;
    return 0;

no_memory:
    if (mode != 0)
        display_open(0, 0, 1);
    return 147;
}
