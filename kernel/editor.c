/* editor.c - the Atari screen editor (E:).
 *
 * All state lives in the Atari memory, like in the OS: the cursor in
 * ROWCRS/COLCRS, margins in LMARGN/RMARGN, logical lines in LOGMAP, tab
 * stops in TABMAP. The cursor is the character under it with bit 7
 * flipped; OLDCHR/OLDADR remember the original.
 */
#include "editor.h"
#include "atari.h"
#include "display.h"
#include "keyboard.h"
#include "memmap.h"
#include "sound.h"
#include "lib.h"

#define ROW   vmem[ROWCRS]
#define COL   vmem[COLCRS]

static int swapped;                     /* using the text window's variables */
static int cursor_drawn[2];             /* [0] main screen, [1] text window */
static uint8_t line_buf[128];           /* for e_get_byte */
static int line_len, line_pos;
/* BUFSTR: where the current input started. While the cursor stays on that
 * logical line, RETURN reads from there - so INPUT doesn't read its own
 * "?" prompt. */
static int input_row = -1, input_col;
static int input_active;                /* a line input paused by K_WOULD_BLOCK */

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

static int rows(void)   { return vmem[BOTSCR] ? vmem[BOTSCR] : 24; }
static int lmargin(void) { return vmem[LMARGN] > 39 ? 39 : vmem[LMARGN]; }
static int rmargin(void)
{
    int r = vmem[RMARGN] > 39 ? 39 : vmem[RMARGN];
    return r < lmargin() ? lmargin() : r;
}

static uint16_t cell(int r, int c) { return (uint16_t)(peekw(SAVMSC) + r * 40 + c); }

static void put_cell(int r, int c, uint8_t code)
{
    uint16_t a = cell(r, c);
    vmem[a] = code;
    display_write(a);
}

static void redraw_rows(int first, int last)
{
    for (int r = first; r <= last; r++)
        for (int c = 0; c < 40; c++)
            display_write(cell(r, c));
}

/* ---- logical lines ------------------------------------------------------ */

static int is_start(int r)       { return vmem[LOGMAP + r / 8] & (0x80 >> (r % 8)); }
static void set_start(int r, int on)
{
    uint8_t bit = (uint8_t)(0x80 >> (r % 8));
    if (on)
        vmem[LOGMAP + r / 8] |= bit;
    else
        vmem[LOGMAP + r / 8] &= (uint8_t)~bit;
}

static int lline_first(int r)
{
    while (r > 0 && !is_start(r))
        r--;
    return r;
}

static int lline_last(int r)
{
    while (r + 1 < rows() && !is_start(r + 1))
        r++;
    return r;
}

static void logmap_shift_up(int first, int count)
{
    for (int r = first; r < rows(); r++)
        set_start(r, r + count < rows() ? is_start(r + count) : 1);
}

/* ---- context and cursor -------------------------------------------------- */

static void swap_context(void)
{
    for (int i = 0; i < 12; i++) {
        uint8_t t = vmem[ROWCRS + i];
        vmem[ROWCRS + i] = vmem[TXTROW + i];
        vmem[TXTROW + i] = t;
    }
    vmem[SWPFLG] ^= 0xFF;
}

static void clamp(void)
{
    if (ROW >= rows())
        ROW = (uint8_t)(rows() - 1);
    if (COL > 39)
        COL = 39;
    vmem[COLCRS + 1] = 0;
}

static void cursor_off(void)
{
    if (cursor_drawn[swapped]) {
        uint16_t a = peekw(OLDADR);
        vmem[a] = vmem[OLDCHR];
        display_write(a);
        cursor_drawn[swapped] = 0;
    }
}

static void cursor_on(void)
{
    clamp();
    if (vmem[CRSINH])
        return;
    uint16_t a = cell(ROW, COL);
    pokew_raw(OLDADR, a);
    vmem[OLDCHR] = vmem[a];
    vmem[a] ^= 0x80;
    display_write(a);
    cursor_drawn[swapped] = 1;
}

static void clear_screen(void);

static void enter(void)
{
    if (display_mode() != 0 && !display_split())
        e_open();                           /* no text window: back to GRAPHICS 0 */
    if (display_split() && !vmem[SWPFLG]) {
        swap_context();
        swapped = 1;
    }
    cursor_off();
}

static void leave(void)
{
    cursor_on();
    if (swapped) {
        swap_context();
        swapped = 0;
    }
}

void e_reset_state(void)
{
    input_active = 0;
    cursor_drawn[0] = cursor_drawn[1] = 0;
    swapped = 0;
    vmem[ESCFLG] = 0;
    line_len = line_pos = 0;
    for (int i = 0; i < 4; i++)
        vmem[LOGMAP + i] = 0xFF;
}

void e_open(void)
{
    display_open(0, 0, 1);
    e_reset_state();
    ROW = 0;
    COL = (uint8_t)lmargin();
    e_show_cursor();
}

void e_show_cursor(void)
{
    if (display_mode() != 0 && !display_split())
        return;
    int sw = display_split() && !vmem[SWPFLG];
    if (sw) {
        swap_context();
        swapped = 1;
    }
    cursor_off();
    leave();
}

/* ---- screen operations ------------------------------------------------------ */

static void clear_screen(void)
{
    memset(vmem + cell(0, 0), 0, (size_t)rows() * 40);
    for (int r = 0; r < rows(); r++)
        set_start(r, 1);
    redraw_rows(0, rows() - 1);
    ROW = 0;
    COL = (uint8_t)lmargin();
}

static void delete_rows(int first, int count)
{
    int n = rows();
    if (input_row >= first + count)
        input_row -= count;
    else if (input_row >= first)
        input_row = -1;
    memmove(vmem + cell(first, 0), vmem + cell(first + count, 0), (size_t)(n - first - count) * 40);
    memset(vmem + cell(n - count, 0), 0, (size_t)count * 40);
    logmap_shift_up(first, count);
    redraw_rows(first, n - 1);
}

/* Delete the logical line containing row r; returns how many rows went. */
static int delete_logical_line(int r)
{
    int first = lline_first(r), count = lline_last(r) - first + 1;
    delete_rows(first, count);
    return count;
}

static void insert_row(int r, int start)
{
    int n = rows();
    if (input_row >= r && ++input_row >= n)
        input_row = -1;
    memmove(vmem + cell(r + 1, 0), vmem + cell(r, 0), (size_t)(n - 1 - r) * 40);
    memset(vmem + cell(r, 0), 0, 40);
    for (int i = n - 1; i > r; i--)
        set_start(i, is_start(i - 1));
    set_start(r, start);
    redraw_rows(r, n - 1);
}

/* Moving below the bottom: the top logical line scrolls away (all of it). */
static void scroll_if_needed(void)
{
    if (ROW >= rows()) {
        ROW = (uint8_t)rows();
        ROW -= (uint8_t)delete_logical_line(0);
    }
}

static void newline(void)
{
    COL = (uint8_t)lmargin();
    ROW++;
    scroll_if_needed();
}

/* Ran past the right margin: continue the logical line on the next row if
 * it has fewer than 3 rows, pushing other lines down to make room. */
static void wrap(void)
{
    int prev = ROW, extend = prev - lline_first(prev) < 2;
    COL = (uint8_t)lmargin();
    ROW++;
    if (ROW >= rows()) {
        scroll_if_needed();
        if (extend)
            set_start(ROW, 0);
    } else if (extend) {
        if (is_start(ROW))
            insert_row(ROW, 0);
    } else {
        set_start(ROW, 1);
    }
}

static void put_char(uint8_t c)
{
    clamp();
    put_cell(ROW, COL, to_internal(c));
    if (COL >= rmargin())
        wrap();
    else
        COL++;
}

static int tab_bit(int pos)  { return vmem[TABMAP + pos / 8] & (0x80 >> (pos % 8)); }

static void do_tab(void)
{
    int first = lline_first(ROW), pos = (ROW - first) * 40 + COL;
    do
        pos++;
    while (pos < 120 && !tab_bit(pos));
    int row = first, col = pos;
    while (col >= 40) {
        col -= 40;
        row++;
        if (row >= rows()) {
            ROW = (uint8_t)row;
            scroll_if_needed();
            row = ROW;
            col = lmargin();
            break;
        }
        if (is_start(row)) {
            col = lmargin();
            break;
        }
    }
    ROW = (uint8_t)row;
    COL = (uint8_t)col;
}

static void set_tab(int on)
{
    int pos = (ROW - lline_first(ROW)) * 40 + COL;
    uint8_t bit = (uint8_t)(0x80 >> (pos % 8));
    if (on)
        vmem[TABMAP + pos / 8] |= bit;
    else
        vmem[TABMAP + pos / 8] &= (uint8_t)~bit;
}

/* Cells from the cursor to the end of its logical line, margins excluded. */
static int cells_to_end(uint16_t *out)
{
    int n = 0, last = lline_last(ROW);
    for (int r = ROW; r <= last; r++)
        for (int c = (r == ROW ? COL : lmargin()); c <= rmargin(); c++)
            out[n++] = cell(r, c);
    return n;
}

static void delete_char(void)
{
    uint16_t cells[120];
    int n = cells_to_end(cells);
    for (int i = 0; i + 1 < n; i++)
        vmem[cells[i]] = vmem[cells[i + 1]];
    if (n)
        vmem[cells[n - 1]] = 0;
    redraw_rows(ROW, lline_last(ROW));
}

static void insert_char(void)
{
    uint16_t cells[120];
    int n = cells_to_end(cells);
    int first = lline_first(ROW), last = lline_last(ROW);
    if (n && vmem[cells[n - 1]] && last - first < 2) {   /* extend the logical line */
        if (last + 1 >= rows()) {
            int gone = delete_logical_line(0);
            ROW -= (uint8_t)gone;
            last -= gone;
            insert_row(rows() - 1, 0);
        } else {
            insert_row(last + 1, 0);
        }
        n = cells_to_end(cells);
    }
    for (int i = n - 1; i > 0; i--)
        vmem[cells[i]] = vmem[cells[i - 1]];
    if (n)
        vmem[cells[0]] = 0;
    redraw_rows(ROW, lline_last(ROW));
}

static void wait_ssflag(void)
{
    while (vmem[SSFLAG] && vmem[BRKKEY])
        kbd_idle();
    vmem[SSFLAG] = 0;
}

/* One character through the editor, cursor already off. */
static void edit_put(uint8_t c)
{
    if (c == A_EOL) {
        newline();
        return;
    }
    if (c == 0x7D && !vmem[ESCFLG] && !vmem[DSPFLG]) {
        clear_screen();
        return;
    }
    wait_ssflag();
    if (vmem[ESCFLG] || vmem[DSPFLG]) {
        vmem[ESCFLG] = 0;
        put_char(c);
        return;
    }
    switch (c) {
    case 0x1B: vmem[ESCFLG] = 1; break;
    case 0x1C: ROW = ROW ? ROW - 1 : (uint8_t)(rows() - 1); break;
    case 0x1D: ROW = ROW + 1 < rows() ? ROW + 1 : 0; break;
    case 0x1E: COL = COL > lmargin() ? COL - 1 : (uint8_t)rmargin(); break;
    case 0x1F: COL = COL < rmargin() ? COL + 1 : (uint8_t)lmargin(); break;
    case 0x7E:                              /* backspace */
        if (COL > lmargin()) {
            COL--;
        } else if (ROW > 0 && !is_start(ROW)) {
            ROW--;
            COL = (uint8_t)rmargin();
        } else {
            break;
        }
        put_cell(ROW, COL, 0);
        break;
    case 0x7F: do_tab(); break;
    case 0x9C:                              /* delete line */
        ROW = (uint8_t)lline_first(ROW);
        delete_logical_line(ROW);
        COL = (uint8_t)lmargin();
        break;
    case 0x9D: insert_row(ROW, 1); break;   /* insert line */
    case 0x9E: set_tab(0); break;
    case 0x9F: set_tab(1); break;
    case 0xFD: sound_bell(); break;
    case 0xFE: delete_char(); break;
    case 0xFF: insert_char(); break;
    default:   put_char(c); break;
    }
}

int e_put(uint8_t c)
{
    enter();
    edit_put(c);
    leave();
    return 0;
}

/* S: output in GRAPHICS 0: no control characters except EOL and CLEAR. */
void e_put_char_gr0(uint8_t c)
{
    cursor_off();
    if (c == A_EOL)
        newline();
    else if (c == 0x7D)
        clear_screen();
    else {
        wait_ssflag();
        put_char(c);
    }
    cursor_on();
}

int e_get_record(uint8_t *buf, int max, int *len)
{
    int err;
    enter();
    if (!input_active) {
        clamp();
        input_row = ROW;
        input_col = COL;
    }
    for (;;) {
        cursor_on();
        uint8_t c;
        err = k_get(&c);
        if (err == K_WOULD_BLOCK) {         /* a 6502 program runs: come back later */
            input_active = 1;
            leave();
            return err;
        }
        cursor_off();
        if (err)
            break;
        if (c == A_EOL) {
            /* Read from where the input began - even if typing ran past
             * 120 characters into a new logical line, as on the Atari. */
            int first = lline_first(ROW), last = lline_last(ROW), n = 0;
            int from_row = first, from_col = lmargin(), end = last;
            if (input_row >= 0) {
                from_row = input_row;
                from_col = input_col;
                end = lline_last(input_row);
            }
            for (int r = from_row; r <= end; r++)
                for (int col = r == from_row ? from_col : lmargin(); col <= rmargin() && n < max; col++)
                    buf[n++] = to_atascii(vmem[cell(r, col)]);
            while (n > 0 && buf[n - 1] == ' ')
                n--;
            *len = n;
            ROW = (uint8_t)last;
            newline();
            break;
        }
        if (c == 0x1C || c == 0x1D)
            input_row = -1;                 /* up/down: forget where input began */
        edit_put(c);
        if (COL == 33 && ROW == lline_first(ROW) + 2)
            sound_bell();                   /* 7 characters left in the line */
    }
    input_active = 0;
    leave();
    return err;
}

int e_get_byte(uint8_t *c)
{
    if (line_pos >= line_len) {
        int n = 0, err = e_get_record(line_buf, 120, &n);
        if (err)
            return err;
        line_buf[n] = A_EOL;
        line_len = n + 1;
        line_pos = 0;
    }
    *c = line_buf[line_pos++];
    return 0;
}
