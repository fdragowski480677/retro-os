/* menu.c - the F12 menu (see menu.h).
 *
 * The menu is a 40 x 25 grid of characters in the middle of the picture,
 * the part every screen shows. What is on it is made from scratch after
 * every key (compose), and only the rows that changed are drawn: over a
 * dimmed copy of what the machine's picture showed when F12 was pressed,
 * through the video layer, so it works in every colour depth.
 *
 * A page is a list of items (items[]), rebuilt before every drawing so that
 * what they say is always true; Enter, Left and Right act on the selected
 * item. Pages stack: Esc goes back to the one it was opened from. */
#include "menu.h"
#include "audio.h"
#include "atari.h"
#include "cart.h"
#include "dos.h"
#include "filekind.h"
#include "keyboard.h"
#include "lib.h"
#include "machine.h"
#include "pack.h"
#include "pokey.h"
#include "sio.h"
#include "tape.h"
#include "video.h"
#include "xos.h"
#ifdef HOST_SIM
void sim_machine_frame(void);
#else
#include "io.h"
#endif

extern const uint8_t font8x8[128 * 8];      /* generated: build/gen/font.c */

#define COLS 40
#define ROWS 25
#define BOX_TOP 1                           /* the panel: rows 1-22, columns 1-38 */
#define BOX_BOTTOM 22
#define BOX_LEFT 1
#define BOX_RIGHT 38
#define ITEM_ROW 3                          /* items: rows 3-19 */
#define ITEM_ROWS 17
#define MSG_ROW 20
#define HINT_ROW 21                         /* two lines */
#define BASICF 0x03F8                       /* the OS: non-zero = BASIC is off */

/* ---- looks: Atari colour bytes ---------------------------------------------- */

enum { A_NONE, A_TEXT, A_SEL, A_TITLE, A_HINT, A_MSG, A_COUNT };
static const uint8_t fg[A_COUNT] = { 0x00, 0x0E, 0x00, 0x0E, 0x0A, 0x1E };
static const uint8_t bg[A_COUNT] = { 0x00, 0x92, 0x9A, 0x36, 0x92, 0x92 };

static uint8_t orig[MACH_PIC_H][MACH_PIC_W];    /* the picture when F12 was pressed */
static uint8_t dimmed[256];
static int vx, vy, vw, vh, gx, gy;              /* what is visible; where the grid starts */
static char chr[ROWS][COLS], prev_chr[ROWS][COLS];
static uint8_t att[ROWS][COLS], prev_att[ROWS][COLS];
static int open_now;

/* ---- the state ---------------------------------------------------------------- */

enum { P_MAIN, P_FILES, P_DRIVES, P_TAPE, P_CART, P_OPTS };
enum { F_RUN, F_DISK, F_TAPE, F_CART };         /* what the file list is for */
enum { M_FILES = 1, M_DRIVES, M_TAPE, M_CART, M_OPTS, M_RESET, M_COLD, M_LEAVE, M_CLOSE,
       T_STATE, T_REWIND, T_EJECT, T_INSERT,
       C_STATE, C_REMOVE, C_INSERT,
       O_TV, O_VOLUME, O_STICK2, O_SWAP, O_BASIC };

struct level {
    int page, mode, unit;                       /* mode and unit: for the file list */
    int sel, top;
};
static struct level stack[4];
static int depth;

#define MAX_ITEMS 132
static struct { char text[38]; int id; } items[MAX_ITEMS];  /* id: a file's index in the pack, or M_... */
static int nitems;
static char msg[38];
static char drive_name[4][13];

/* what the menu types into BASIC, a character a frame */
static char typebuf[64];
static int typepos, typewait;

static struct level *cur(void) { return &stack[depth]; }

/* ---- small text helpers -------------------------------------------------------- */

static char *add(char *d, const char *s)
{
    while (*s)
        *d++ = *s++;
    return d;
}

static char *addn(char *d, unsigned v)
{
    char t[10];
    int n = 0;
    do
        t[n++] = (char)('0' + v % 10);
    while (v /= 10);
    while (n)
        *d++ = t[--n];
    return d;
}

static char *padto(char *d, const char *start, int width)
{
    while (d - start < width)
        *d++ = ' ';
    return d;
}

static void say(const char *s)
{
    char *e = add(msg, s);
    *e = 0;
}

static int upper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 32 : c;
}

/* ---- the items ------------------------------------------------------------------- */

static void item(const char *text, int id)
{
    if (nitems >= MAX_ITEMS)
        return;
    char *e = add(items[nitems].text, text);
    *e = 0;
    items[nitems++].id = id;
}

static int kind_of(int i)
{
    uint32_t len;
    const uint8_t *data = pack_data(i, &len);
    return file_kind(pack_name(i), data, len);
}

static int wanted(int mode, int kind)
{
    switch (mode) {
    case F_DISK: return kind == FK_DISK;
    case F_TAPE: return kind == FK_CAS;
    case F_CART: return kind == FK_CAR || kind == FK_ROM;
    default:     return 1;
    }
}

static void file_item(int i)
{
    if (nitems >= MAX_ITEMS)
        return;
    uint32_t len;
    pack_data(i, &len);
    char *s = items[nitems].text, *p = s;
    p = add(p, pack_name(i));
    p = padto(p, s, 13);
    p = add(p, file_kind_text(kind_of(i)));
    p = padto(p, s, 27);
    char t[12], *e = addn(t, (len + 1023) / 1024);
    *e = 0;
    for (int n = (int)(e - t); n < 4; n++)
        *p++ = ' ';
    p = add(p, t);
    *p++ = 'K';
    *p = 0;
    items[nitems++].id = i;
}

static int drive_kb(int unit)
{
    uint32_t len = 0;
    disk_file(unit, &len);
    return len > 16 ? (int)((len - 16 + 1023) / 1024) : 0;
}

static void drive_item(int unit)
{
    char text[38], *p = text;
    p = add(p, "D");
    p = addn(p, (unsigned)unit);
    p = add(p, ": ");
    if (disk_present(unit)) {
        char *s = p;
        p = add(p, drive_name[unit - 1][0] ? drive_name[unit - 1] : "IMAGE");
        p = padto(p, s, 13);
        p = addn(p, (unsigned)drive_kb(unit));
        p = add(p, "K  ");
        p = add(p, disk_protected(unit) ? "READ ONLY" : "WRITABLE");
    } else
        p = add(p, "(EMPTY)");
    *p = 0;
    item(text, unit);
}

static int basic_is_on(void)
{
    return !vmem[BASICF];
}

static void option_item(const char *label, const char *value, int id)
{
    char text[38], *p = text;
    p = add(p, label);
    p = padto(p, text, 24);
    p = add(p, value);
    *p = 0;
    item(text, id);
}

static void rebuild(void)
{
    struct level *l = cur();
    nitems = 0;
    switch (l->page) {
    case P_MAIN:
        item("PROGRAMS AND DISKS", M_FILES);
        item("DISK DRIVES", M_DRIVES);
        item("CASSETTE", M_TAPE);
        item("CARTRIDGE", M_CART);
        item("SETTINGS", M_OPTS);
        item("RESET (KEEPS THE BASIC PROGRAM)", M_RESET);
        item("COLD START (POWER OFF AND ON)", M_COLD);
        if (machine_has_medium())
            item("LEAVE THE PROGRAM, BACK TO BASIC", M_LEAVE);
        item("CLOSE THE MENU", M_CLOSE);
        break;
    case P_FILES:
        for (int i = 0; i < pack_count(); i++)
            if (wanted(l->mode, kind_of(i)))
                file_item(i);
        break;
    case P_DRIVES:
        for (int u = 1; u <= 4; u++)
            drive_item(u);
        break;
    case P_TAPE:
        item(tape_present() ? "A TAPE IS IN THE RECORDER" : "THE RECORDER IS EMPTY", T_STATE);
        item("REWIND", T_REWIND);
        item("TAKE THE TAPE OUT", T_EJECT);
        item("PUT A TAPE IN ...", T_INSERT);
        break;
    case P_CART:
        item(cart_present() ? "A CARTRIDGE IS IN" : "NO CARTRIDGE", C_STATE);
        item("TAKE IT OUT, BACK TO BASIC", C_REMOVE);
        item("PUT A CARTRIDGE IN ...", C_INSERT);
        break;
    case P_OPTS: {
        char v[16], *p = v;
        option_item("TV SYSTEM", machine_ntsc() ? "NTSC" : "PAL", O_TV);
        if (audio_name()) {
            p = addn(p, (unsigned)audio_get_volume());
            p = add(p, " OF 10");
            *p = 0;
            option_item("VOLUME", v, O_VOLUME);
        } else
            option_item("VOLUME", "NO SOUND CARD", O_VOLUME);
        option_item("JOYSTICK 1 ON W A S D", kbd_stick2_enabled() ? "ON" : "OFF", O_STICK2);
        option_item("SWAP THE JOYSTICKS", kbd_swapped() ? "ON" : "OFF", O_SWAP);
        option_item("BASIC (COLD START)",
                    machine_has_medium() ? "(A PROGRAM RUNS)" : basic_is_on() ? "ON" : "OFF", O_BASIC);
        break;
    }
    }
    if (l->sel >= nitems)
        l->sel = nitems ? nitems - 1 : 0;
    if (l->sel < 0)
        l->sel = 0;
    if (l->sel < l->top)
        l->top = l->sel;
    if (l->sel >= l->top + ITEM_ROWS)
        l->top = l->sel - ITEM_ROWS + 1;
}

/* ---- drawing ----------------------------------------------------------------------- */

static void put(int r, int c, const char *s, int a, int max)
{
    for (; *s && max > 0 && c < COLS; s++, c++, max--) {
        chr[r][c] = *s;
        att[r][c] = (uint8_t)a;
    }
}

static const char *title(void)
{
    struct level *l = cur();
    switch (l->page) {
    case P_MAIN:   return "MENU";
    case P_FILES:  return l->mode == F_DISK ? "CHOOSE A DISK" :
                          l->mode == F_TAPE ? "CHOOSE A TAPE" :
                          l->mode == F_CART ? "CHOOSE A CARTRIDGE" : "PROGRAMS AND DISKS";
    case P_DRIVES: return "DISK DRIVES";
    case P_TAPE:   return "CASSETTE";
    case P_CART:   return "CARTRIDGE";
    default:       return "SETTINGS";
    }
}

static const char *hint(int line)
{
    struct level *l = cur();
    static const char *const h[6][2] = {
        { "UP DOWN: CHOOSE   ENTER: OPEN", "ESC OR F12: CLOSE THE MENU" },
        { "ENTER: RUN  SHIFT+ENTER: +BASIC", "1-4: DISK TO DRIVE  A-Z: FIND" },
        { "ENTER: PUT IN / TAKE OUT  P: PROTECT", "B: BLANK DISK  S: SAVE TO PACK" },
        { "ENTER: DO IT", "ESC: BACK" },
        { "ENTER: DO IT", "ESC: BACK" },
        { "LEFT RIGHT OR ENTER: CHANGE", "ESC: BACK" },
    };
    if (l->page == P_FILES && l->mode != F_RUN)
        return line ? "ESC: BACK WITHOUT CHOOSING" : "ENTER: CHOOSE";
    return h[l->page][line];
}

static void compose(void)
{
    struct level *l = cur();
    memset(chr, ' ', sizeof chr);
    memset(att, A_NONE, sizeof att);
    for (int r = BOX_TOP; r <= BOX_BOTTOM; r++)
        for (int c = BOX_LEFT; c <= BOX_RIGHT; c++)
            att[r][c] = A_TEXT;
    for (int c = BOX_LEFT; c <= BOX_RIGHT; c++)
        att[BOX_TOP][c] = A_TITLE;
    put(BOX_TOP, 2, "RETRO OS", A_TITLE, 8);
    put(BOX_TOP, 11, title(), A_TITLE, 20);
    if (l->page == P_FILES && nitems) {       /* where in the list */
        char t[16], *p = t;
        p = addn(p, (unsigned)l->sel + 1);
        p = add(p, "/");
        p = addn(p, (unsigned)nitems);
        *p = 0;
        put(BOX_TOP, BOX_RIGHT - 1 - (int)(p - t), t, A_TITLE, 10);
    }
    if (!nitems)
        put(ITEM_ROW, 3, "(NOTHING OF THAT KIND ON THE DISK)", A_TEXT, 34);
    for (int i = 0; i < ITEM_ROWS && l->top + i < nitems; i++) {
        int r = ITEM_ROW + i;
        put(r, 3, items[l->top + i].text, A_TEXT, 34);
        if (l->top + i == l->sel)
            for (int c = 2; c <= 37; c++)
                att[r][c] = A_SEL;
    }
    put(MSG_ROW, 2, msg, A_MSG, 36);
    put(HINT_ROW, 2, hint(0), A_HINT, 36);
    put(HINT_ROW + 1, 2, hint(1), A_HINT, 36);
}

static int icode(char c)                    /* ASCII to the font's order */
{
    int b = c & 0x7F;
    return b < 32 ? b + 64 : b < 96 ? b - 32 : b;
}

static void render_line(int y, uint8_t *out)
{
    const uint8_t *src = orig[y];
    for (int x = 0; x < MACH_PIC_W; x++)
        out[x] = dimmed[src[x]];
    int ly = y - gy;
    if (ly < 0 || ly >= ROWS * 8)
        return;
    int r = ly >> 3, g = ly & 7;
    for (int c = 0; c < COLS; c++) {
        int a = att[r][c];
        if (!a)
            continue;
        uint8_t bits = font8x8[icode(chr[r][c]) * 8 + g];
        uint8_t *px = out + gx + c * 8;
        for (int b = 0; b < 8; b++)
            px[b] = (bits & (0x80 >> b)) ? fg[a] : bg[a];
    }
}

/* Draw what compose() made: all of it, or the rows that differ from the last time. */
static void draw(int all)
{
    uint8_t line[MACH_PIC_W];
    uint32_t dirty = 0;
    for (int r = 0; r < ROWS; r++)
        if (all || memcmp(chr[r], prev_chr[r], COLS) || memcmp(att[r], prev_att[r], COLS))
            dirty |= 1u << r;
    for (int y = vy; y < vy + vh; y++) {
        int ly = y - gy;
        if (!all && (ly < 0 || ly >= ROWS * 8 || !(dirty >> (ly >> 3) & 1)))
            continue;
        render_line(y, line);
        video_machine_line(y, line);
    }
    memcpy(prev_chr, chr, sizeof chr);
    memcpy(prev_att, att, sizeof att);
}

int menu_text(int r, char out[41])
{
    if (!open_now || r < 0 || r >= ROWS)
        return 0;
    memcpy(out, chr[r], COLS);
    int n = COLS;
    while (n > 0 && out[n - 1] == ' ')
        n--;
    out[n] = 0;
    return 1;
}

/* ---- leaving ------------------------------------------------------------------------ */

static void leave(int restore)
{
    kbd_menu_open(0);
    audio_set_paused(0);
    open_now = 0;
    if (restore) {                          /* the machine's own picture, at once */
        for (int y = vy; y < vy + vh; y++)
            video_machine_line(y, orig[y]);
    }
}

/* ---- doing things ----------------------------------------------------------------------- */

static void go(int page, int mode, int unit)
{
    if (depth >= 3)
        return;
    depth++;
    stack[depth] = (struct level){ page, mode, unit, 0, 0 };
}

static void back(void)
{
    if (depth > 0)
        depth--;
}

static void type_for_basic(const char *what, const char *name)
{
    char *p = typebuf;
    p = add(p, what);
    p = add(p, " \"D:");
    p = add(p, name);
    p = add(p, "\"\n");
    *p = 0;
    typepos = 0;
    typewait = 2;
}

/* A file the user chose to run. Returns 1 if the menu is over. */
static int run_file(int i, int with_basic)
{
    uint32_t len;
    const uint8_t *data = pack_data(i, &len);
    const char *name = pack_name(i);
    int kind = file_kind(name, data, len);
    switch (kind) {
    case FK_UNKNOWN:
        say("THAT IS NOT A PROGRAM.");
        return 0;
    case FK_BASIC:
    case FK_LISTING:
        type_for_basic(kind == FK_BASIC ? "RUN" : "ENTER", name);
        if (machine_has_medium()) {         /* BASIC first: it gets the text a while after RESET */
            typewait = 200;
            leave(0);
            machine_stop(MACHINE_EXIT);
        }
        return 1;
    case FK_CAS:
        if (tape_insert(data, len) && !tape_is_boot()) {
            say("TAPE IN THE RECORDER: USE CLOAD");
            return 0;
        }
        break;
    }
    leave(0);                               /* the machine is switched off and on with the medium in */
    machine_run(name, data, len, kind == FK_DISK && with_basic);
    return 1;                               /* (not reached unless it refused) */
}

static void mount(int unit, int i)
{
    uint32_t len;
    const uint8_t *data = pack_data(i, &len);
    if (kind_of(i) == FK_DISK && disk_mount(unit, (uint8_t *)data, len)) {
        char *e = add(drive_name[unit - 1], pack_name(i));
        *e = 0;
        char t[24], *p = add(t, "IN DRIVE D");
        p = addn(p, (unsigned)unit);
        p = add(p, ":");
        *p = 0;
        say(t);
    } else
        say("THAT IS NOT A DISK.");
}

static void blank_disk(int unit)
{
    if (disk_mount_blank(unit, 128, 720) && !dos_format(unit)) {
        add(drive_name[unit - 1], "BLANK")[0] = 0;
        say("A BLANK DISK IS IN THE DRIVE");
    } else
        say("NO BLANK DISK POSSIBLE");
}

static void save_disk(int unit)
{
    uint32_t len;
    const uint8_t *img = disk_file(unit, &len);
    if (!img) {
        say("THE DRIVE IS EMPTY");
        return;
    }
    char name[13], *p = add(name, "DISK");
    p = addn(p, (unsigned)unit);
    add(p, ".ATR")[0] = 0;
    if (pack_save(name, img, len) == 1) {
        char t[38], *q = add(t, "SAVED AS ");
        q = add(q, name);
        *q = 0;
        say(t);
    } else
        say("NO ROOM ON THE DISK");
}

/* Enter, Left (-1) or Right (+1) on the selected item. Returns 1 if the menu is over. */
static int activate(int dir)
{
    struct level *l = cur();
    if (!nitems)
        return 0;
    int id = items[l->sel].id;
    switch (l->page) {
    case P_MAIN:
        if (dir)
            return 0;
        switch (id) {
        case M_FILES:  go(P_FILES, F_RUN, 0); break;
        case M_DRIVES: go(P_DRIVES, 0, 0); break;
        case M_TAPE:   go(P_TAPE, 0, 0); break;
        case M_CART:   go(P_CART, 0, 0); break;
        case M_OPTS:   go(P_OPTS, 0, 0); break;
        case M_RESET:  leave(0); machine_reset(1);
        case M_COLD:   leave(0); machine_reset(2);
        case M_LEAVE:  leave(0); machine_stop(MACHINE_EXIT);
        case M_CLOSE:  return 1;
        }
        break;
    case P_FILES:
        if (dir)
            return 0;
        if (l->mode == F_RUN)
            return run_file(id, kbd_shift());
        if (l->mode == F_DISK) {
            mount(l->unit, id);
            back();
        } else if (l->mode == F_TAPE) {
            uint32_t len;
            const uint8_t *d = pack_data(id, &len);
            say(tape_insert(d, len) ? "TAPE IN THE RECORDER" : "THAT IS NOT A TAPE.");
            back();
        } else
            return run_file(id, 0);
        break;
    case P_DRIVES:
        if (dir)
            return 0;
        if (disk_present(id)) {
            disk_eject(id);
            drive_name[id - 1][0] = 0;
            say("THE DISK IS OUT");
        } else
            go(P_FILES, F_DISK, id);
        break;
    case P_TAPE:
        if (dir)
            return 0;
        if (id == T_REWIND) {
            tape_rewind();
            say("THE TAPE IS REWOUND");
        } else if (id == T_EJECT) {
            tape_eject();
            say("THE TAPE IS OUT");
        } else if (id == T_INSERT)
            go(P_FILES, F_TAPE, 0);
        break;
    case P_CART:
        if (dir)
            return 0;
        if (id == C_REMOVE) {
            if (machine_has_medium()) {
                leave(0);
                machine_stop(MACHINE_EXIT);
            }
            say("THERE IS NO CARTRIDGE TO TAKE OUT");
        } else if (id == C_INSERT)
            go(P_FILES, F_CART, 0);
        break;
    case P_OPTS:
        switch (id) {
        case O_TV:
            machine_set_ntsc(!machine_ntsc());
            break;
        case O_VOLUME: {
            int v = audio_get_volume() + (dir ? dir : 1);
            if (!dir && v > 10)
                v = 0;
            audio_set_volume(v);
            break;
        }
        case O_STICK2:
            kbd_set_stick2(!kbd_stick2_enabled());
            break;
        case O_SWAP:
            kbd_set_swap(!kbd_swapped());
            break;
        case O_BASIC:
            if (dir)
                break;
            if (machine_has_medium()) {
                say("LEAVE THE PROGRAM FIRST.");
                break;
            }
            leave(0);
            xos_medium(-1, 0, 0, !basic_is_on());
            machine_reset(2);
        }
        break;
    }
    return 0;
}

/* a letter or digit: where it takes you in the page */
static int letter(int k)
{
    struct level *l = cur();
    if (l->page == P_FILES && l->mode == F_RUN && k >= '1' && k <= '4' && nitems) {
        mount(k - '0', items[l->sel].id);
        return 0;
    }
    if (l->page == P_DRIVES && nitems) {
        int unit = items[l->sel].id;
        if (k == 'p' && disk_present(unit)) {
            disk_protect(unit, !disk_protected(unit));
            say(disk_protected(unit) ? "WRITE PROTECTED" : "WRITABLE AGAIN");
        } else if (k == 'b')
            blank_disk(unit);
        else if (k == 's')
            save_disk(unit);
        return 0;
    }
    if (l->page == P_FILES) {               /* the next file that starts with this letter */
        for (int n = 1; n <= nitems; n++) {
            int i = (l->sel + n) % nitems;
            if (upper(pack_name(items[i].id)[0]) == upper(k)) {
                l->sel = i;
                break;
            }
        }
    }
    return 0;
}

/* One key. Returns 1 if the menu is over. */
static int handle(int k)
{
    struct level *l = cur();
    switch (k) {
    case MK_UP:    l->sel--; break;
    case MK_DOWN:  l->sel++; break;
    case MK_PGUP:  l->sel -= ITEM_ROWS; break;
    case MK_PGDN:  l->sel += ITEM_ROWS; break;
    case MK_HOME:  l->sel = 0; break;
    case MK_END:   l->sel = nitems - 1; break;
    case MK_LEFT:  return activate(-1);
    case MK_RIGHT: return activate(1);
    case MK_ENTER: return activate(0);
    case MK_ESC:
        if (!depth)
            return 1;
        back();
        break;
    case MK_CLOSE: return 1;
    default:
        if (k > ' ' && k < 127)
            return letter(k);
    }
    return 0;
}

/* ---- the main loop ------------------------------------------------------------------------- */

static void wait(void)
{
#ifdef HOST_SIM
    sim_machine_frame();
#else
    pack_service();
    cpu_sti_hlt();                          /* until the timer or a key */
#endif
}

void menu_run(void)
{
    video_machine_visible(&vx, &vy, &vw, &vh);
    gx = vx + (vw - COLS * 8) / 2;
    gy = vy + (vh - ROWS * 8) / 2;
    video_machine_save(orig);
    for (int c = 0; c < 256; c++)
        dimmed[c] = (uint8_t)((c & 0xF0) | (((c >> 1 & 7) >> 1) << 1));
    audio_set_paused(1);
    kbd_menu_open(1);
    open_now = 1;
    depth = 0;
    stack[0] = (struct level){ P_MAIN, 0, 0, 0, 0 };
    msg[0] = 0;
    rebuild();
    compose();
    draw(1);

    for (;;) {
        int k = kbd_menu_key();
        if (!k) {
            if (kbd_reset_pending())        /* F5: the machine takes it at the next frame */
                break;
            wait();
            continue;
        }
        msg[0] = 0;
        int over = handle(k);
        if (over)
            break;
        rebuild();
        compose();
        draw(0);
    }
    leave(1);
}

/* ---- typing for BASIC ------------------------------------------------------------------------ */

void menu_frame(void)
{
    if (!typebuf[typepos])
        return;
    if (typewait > 0) {
        typewait--;
        return;
    }
    if (pokey_key_pending())
        return;
    char c = typebuf[typepos++];
    int code = c == '\n' ? 12 : kbd_code_for_char((uint8_t)c);
    if (code >= 0)
        pokey_key(code);
}
