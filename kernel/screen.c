#include "screen.h"
#include "atari.h"
#include "display.h"
#include "editor.h"
#include "memmap.h"

#define ERR_CURSOR 141                      /* cursor out of range */

static uint8_t to_internal(uint8_t c)
{
    uint8_t b = c & 0x7F;
    b = b < 32 ? b + 64 : b < 96 ? b - 32 : b;
    return b | (c & 0x80);
}

static uint8_t to_atascii(uint8_t c)
{
    uint8_t b = c & 0x7F;
    b = b < 64 ? b + 32 : b < 96 ? b - 64 : b;
    return b | (c & 0x80);
}

int s_open(uint8_t aux1, uint8_t aux2)
{
    int err = display_open(aux2 & 15, (aux1 & 0x10) != 0, !(aux1 & 0x20));
    e_reset_state();
    if (display_mode() == 0) {
        vmem[ROWCRS] = 0;
        pokew_raw(COLCRS, vmem[LMARGN]);
    }
    e_show_cursor();
    return err;
}

static int check_position(int *x, int *y)
{
    *x = peekw(COLCRS);
    *y = vmem[ROWCRS];
    int h = display_mode() == 0 ? (vmem[BOTSCR] ? vmem[BOTSCR] : 24) : display_height();
    if (*x >= display_width() || *y >= h)
        return ERR_CURSOR;
    return 0;
}

/* Address, bit shift and mask of the pixel (or character) at (x, y). */
static uint16_t locate(int x, int y, int *shift, uint8_t *mask)
{
    int bpp = display_bpp(), per_byte = 8 / bpp;
    uint16_t a = (uint16_t)(display_savmsc() + y * display_bytes_per_line() + x / per_byte);
    *shift = (per_byte - 1 - x % per_byte) * bpp;
    *mask = (uint8_t)(((1 << bpp) - 1) << *shift);
    return a;
}

static void plot(int x, int y, uint8_t value)
{
    int shift;
    uint8_t mask;
    uint16_t a = locate(x, y, &shift, &mask);
    if (display_is_text())
        vmem[a] = to_internal(value);
    else
        vmem[a] = (uint8_t)((vmem[a] & ~mask) | ((value << shift) & mask));
    display_write(a);
}

static uint8_t read_point(int x, int y)
{
    int shift;
    uint8_t mask;
    uint16_t a = locate(x, y, &shift, &mask);
    if (display_is_text())
        return to_atascii(vmem[a]);
    return (uint8_t)((vmem[a] & mask) >> shift);
}

static void advance(void)
{
    int x = peekw(COLCRS) + 1;
    if (x >= display_width()) {
        x = 0;
        vmem[ROWCRS]++;
    }
    pokew_raw(COLCRS, (uint16_t)x);
}

static void set_last(int x, int y)
{
    vmem[OLDROW] = (uint8_t)y;
    pokew_raw(OLDCOL, (uint16_t)x);
}

int s_put(uint8_t c)
{
    int x, y;
    if (display_mode() == 0 && vmem[SWPFLG] == 0) {
        if (check_position(&x, &y))
            return ERR_CURSOR;
        set_last(x, y);
        e_put_char_gr0(c);
        return 0;
    }
    if (c == A_EOL && display_is_text()) {  /* GR.1/2: next line */
        vmem[ROWCRS]++;
        pokew_raw(COLCRS, 0);
        return 0;
    }
    if (check_position(&x, &y))
        return ERR_CURSOR;
    set_last(x, y);
    plot(x, y, c);
    advance();
    return 0;
}

int s_get(uint8_t *c)
{
    int x, y;
    if (check_position(&x, &y))
        return ERR_CURSOR;
    *c = read_point(x, y);
    set_last(x, y);
    advance();
    return 0;
}

/* Fill to the right of a line point until a pixel that is not 0, wrapping
 * around to the left edge - the classic Atari fill. */
static void fill_right(int x, int y, uint8_t color)
{
    int w = display_width();
    for (int n = 0; n < w; n++) {
        x = x + 1 < w ? x + 1 : 0;
        if (read_point(x, y))
            break;
        plot(x, y, color);
    }
}

/* Bresenham from (OLDCOL, OLDROW) to (COLCRS, ROWCRS); the start point is
 * not drawn again, the end point is. */
int s_draw(int fill)
{
    int x1, y1;
    if (check_position(&x1, &y1))
        return ERR_CURSOR;
    int x0 = peekw(OLDCOL), y0 = vmem[OLDROW];
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y1 - y0 : y0 - y1;
    int sx = x1 >= x0 ? 1 : -1, sy = y1 >= y0 ? 1 : -1;
    int err = dx - dy, n = dx > dy ? dx : dy;
    uint8_t color = vmem[ATACHR], fill_color = vmem[FILDAT];
    int x = x0, y = y0;
    int text0 = display_mode() == 0;
    for (int i = 0; i < n; i++) {
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 < dx)  { err += dx; y += sy; }
        plot(x, y, color);
        if (fill)
            fill_right(x, y, fill_color);
    }
    set_last(x1, y1);
    if (text0)
        e_show_cursor();
    return 0;
}
