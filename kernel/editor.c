#include "editor.h"
#include "memmap.h"
#include "video.h"
#include "keyboard.h"
#include "sound.h"
#include "lib.h"

#define SCR  (vmem + SCREEN_ADDR)       /* 40x24 bytes of internal codes */
#define ROW  vmem[ROWCRS]
#define COL  vmem[COLCRS]

/* Logical lines: like the Atari, one line of input can span up to three
 * screen rows. line_start[r] is 1 if row r begins a logical line and 0 if
 * it continues the row above (the Atari keeps this as a bitmap, LOGMAP). */
#define MAX_ROWS_PER_LINE 3
static uint8_t line_start[24];

static int drawn_row = -1, drawn_col = -1;   /* where the cursor is drawn */
static int esc_pending;

/* Screen memory holds Atari "internal" codes, not ATASCII:
 *   ATASCII 32..95 -> 0..63,  0..31 -> 64..95,  96..127 -> 96..127
 * Bit 7 (inverse video) is kept as is. */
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

static int lmargin(void)
{
    return vmem[LMARGN] > 39 ? 39 : vmem[LMARGN];
}

static int rmargin(void)
{
    int r = vmem[RMARGN] > 39 ? 39 : vmem[RMARGN];
    return r < lmargin() ? lmargin() : r;
}

static void clamp_cursor(void)
{
    if (ROW > 23) ROW = 23;
    if (COL > 39) COL = 39;
    vmem[COLCRS + 1] = 0;
}

static int logical_first(int row)
{
    while (row > 0 && !line_start[row])
        row--;
    return row;
}

static int logical_last(int row)
{
    while (row < 23 && !line_start[row + 1])
        row++;
    return row;
}

/* The Atari cursor is simply the character under it shown in inverse. */
static void draw_cell(int row, int col)
{
    int cursor = !vmem[CRSINH] && row == ROW && col == COL;
    video_draw_char(col, row, SCR[row * 40 + col], cursor);
}

static void draw_rows(int first, int last)
{
    for (int r = first; r <= last; r++)
        for (int c = 0; c < 40; c++)
            draw_cell(r, c);
}

void e_cursor_update(void)
{
    clamp_cursor();
    if (drawn_row >= 0 && (drawn_row != ROW || drawn_col != COL))
        draw_cell(drawn_row, drawn_col);       /* un-draw the old cursor */
    draw_cell(ROW, COL);
    drawn_row = ROW;
    drawn_col = COL;
}

void e_redraw_cell(int offset)
{
    if (offset >= 0 && offset < SCREEN_SIZE)
        draw_cell(offset / 40, offset % 40);
}

void e_redraw_all(void)
{
    clamp_cursor();
    video_clear_border();
    draw_rows(0, 23);
    drawn_row = ROW;
    drawn_col = COL;
}

static void scroll_up(void)
{
    memmove(SCR, SCR + 40, SCREEN_SIZE - 40);
    memset(SCR + SCREEN_SIZE - 40, 0, 40);    /* internal code 0 = space */
    memmove(line_start, line_start + 1, 23);
    line_start[0] = 1;
    line_start[23] = 1;
    e_redraw_all();
}

static void next_row(void)
{
    COL = (uint8_t)lmargin();
    if (ROW < 23)
        ROW++;
    else
        scroll_up();
}

/* EOL: the next row starts a new logical line. */
static void newline(void)
{
    next_row();
    line_start[ROW] = 1;
}

/* Ran past the right margin: continue the logical line on the next row,
 * unless it already has three rows. */
static void wrap(void)
{
    int rows = ROW - logical_first(ROW) + 1;
    next_row();
    line_start[ROW] = rows >= MAX_ROWS_PER_LINE;
}

static void clear_screen(void)
{
    memset(SCR, 0, SCREEN_SIZE);
    memset(line_start, 1, sizeof line_start);
    ROW = 0;
    COL = (uint8_t)lmargin();
    e_redraw_all();
}

void e_init(void)
{
    clear_screen();
}

void e_putglyph(uint8_t c)
{
    clamp_cursor();
    SCR[ROW * 40 + COL] = to_internal(c);
    draw_cell(ROW, COL);
    if (COL >= rmargin())
        wrap();
    else
        COL++;
    e_cursor_update();
}

/* Screen offsets of every cell from the cursor to the end of its logical
 * line - so insert/delete character work across wrapped rows. */
static int cells_to_line_end(int *cells)
{
    int n = 0, l = lmargin(), r = rmargin(), last = logical_last(ROW);
    for (int row = ROW; row <= last; row++)
        for (int c = (row == ROW ? COL : l); c <= r; c++)
            cells[n++] = row * 40 + c;
    return n;
}

static void delete_char(void)
{
    int cells[MAX_ROWS_PER_LINE * 40];
    int n = cells_to_line_end(cells);
    if (n == 0)
        return;
    for (int i = 0; i < n - 1; i++)
        SCR[cells[i]] = SCR[cells[i + 1]];
    SCR[cells[n - 1]] = 0;
    draw_rows(ROW, logical_last(ROW));
}

static void insert_char(void)
{
    int cells[MAX_ROWS_PER_LINE * 40];
    int n = cells_to_line_end(cells);
    if (n == 0)
        return;
    for (int i = n - 1; i > 0; i--)
        SCR[cells[i]] = SCR[cells[i - 1]];
    SCR[cells[0]] = 0;
    draw_rows(ROW, logical_last(ROW));
}

static void delete_line(void)                 /* the whole logical line goes */
{
    int first = logical_first(ROW), count = logical_last(ROW) - first + 1;
    memmove(SCR + first * 40, SCR + (first + count) * 40, (24 - first - count) * 40);
    memset(SCR + (24 - count) * 40, 0, count * 40);
    memmove(line_start + first, line_start + first + count, 24 - first - count);
    memset(line_start + 24 - count, 1, count);
    line_start[first] = 1;
    ROW = (uint8_t)first;
    COL = (uint8_t)lmargin();
    e_redraw_all();
}

static void insert_line(void)                 /* a blank line above this one */
{
    memmove(SCR + (ROW + 1) * 40, SCR + ROW * 40, (23 - ROW) * 40);
    memset(SCR + ROW * 40, 0, 40);
    memmove(line_start + ROW + 1, line_start + ROW, 23 - ROW);
    line_start[ROW] = 1;
    if (ROW < 23)
        line_start[ROW + 1] = 1;
    e_redraw_all();
}

void e_putc(uint8_t c)
{
    if (esc_pending) {              /* ESC: show the next code, don't do it */
        esc_pending = 0;
        e_putglyph(c);
        return;
    }
    clamp_cursor();
    int l = lmargin(), r = rmargin();

    switch (c) {
    case A_ESC:       esc_pending = 1; return;
    case A_EOL:       newline(); break;
    case A_CLEAR:     clear_screen(); break;
    case A_UP:        ROW = ROW ? ROW - 1 : 23; break;      /* cursor wraps */
    case A_DOWN:      ROW = ROW < 23 ? ROW + 1 : 0; break;
    case A_LEFT:      COL = COL > l ? COL - 1 : r; break;
    case A_RIGHT:     COL = COL < r ? COL + 1 : l; break;
    case A_BACKSPACE:
        if (COL > l) {
            COL--;
        } else if (ROW > 0 && !line_start[ROW]) {   /* back into the row above */
            ROW--;
            COL = (uint8_t)r;
        } else {
            break;
        }
        SCR[ROW * 40 + COL] = 0;
        draw_cell(ROW, COL);
        break;
    case A_TAB: {
        int t = ((COL - l) / 8 + 1) * 8 + l;
        if (t > r)
            wrap();
        else
            COL = (uint8_t)t;
        break;
    }
    case A_DEL_LINE:  delete_line(); break;
    case A_INS_LINE:  insert_line(); break;
    case A_DEL_CHAR:  delete_char(); break;
    case A_INS_CHAR:  insert_char(); break;
    case A_BELL:      sound_bell(); break;
    default:          e_putglyph(c); return;
    }
    e_cursor_update();
}

void e_puts(const char *s)
{
    for (; *s; s++)
        e_putc(*s == '\n' ? A_EOL : (uint8_t)*s);
}

int e_column(void)
{
    return COL - lmargin();
}

int e_at_home(void)
{
    return ROW == 0 && COL == lmargin();
}

/* Like the Atari's "GET RECORD" from E:. Keys are echoed and edit the
 * screen until RETURN; then the whole logical line under the cursor - not
 * just what was typed - is returned. Trailing spaces are dropped. */
int e_getline(uint8_t *buf, int max)
{
    e_cursor_update();
    for (;;) {
        int key = kbd_getkey();
        if (!vmem[NOCLIK])
            sound_click();
        if (key != A_EOL) {
            e_putc((uint8_t)key);
            continue;
        }
        clamp_cursor();
        int first = logical_first(ROW), last = logical_last(ROW), n = 0;
        for (int row = first; row <= last; row++)
            for (int c = lmargin(); c <= rmargin() && n < max; c++)
                buf[n++] = to_atascii(SCR[row * 40 + c]);
        while (n > 0 && buf[n - 1] == ' ')
            n--;
        ROW = (uint8_t)last;                /* continue below the whole line */
        newline();
        e_cursor_update();
        return n;
    }
}
