/* keyboard.c - PS/2 keyboard -> Atari key codes, and the K: device. */
#include "keyboard.h"
#include "atari.h"
#include "machine.h"
#include "arch.h"
#include "io.h"
#include "pokey.h"
#include "sound.h"
#ifndef HOST_SIM
#include "idt.h"
#endif

/* The Atari key table (KEYDEF): ATASCII for each of the 64 key codes,
 * plain / with SHIFT / with CONTROL. $80 = no character, $81 = inverse
 * key, $82 = CAPS, $83 = Shift+CAPS, $84 = Ctrl+CAPS, $85 = Ctrl+3 (EOF). */
static const uint8_t keydef[192] = {
    /*  L    J    ;    F1   F2   K    +    *  */
    0x6C,0x6A,0x3B,0x80,0x80,0x6B,0x2B,0x2A,
    /*  O         P    U   Ret   I    -    =  */
    0x6F,0x80,0x70,0x75,0x9B,0x69,0x2D,0x3D,
    /*  V  Help   C    F3   F4   B    X    Z  */
    0x76,0x80,0x63,0x80,0x80,0x62,0x78,0x7A,
    /*  4         3    6   Esc   5    2    1  */
    0x34,0x80,0x33,0x36,0x1B,0x35,0x32,0x31,
    /*  ,  Spc    .    N         M    /   Inv */
    0x2C,0x20,0x2E,0x6E,0x80,0x6D,0x2F,0x81,
    /*  R         E    Y   Tab   T    W    Q  */
    0x72,0x80,0x65,0x79,0x7F,0x74,0x77,0x71,
    /*  9         0    7   Bks   8    <    >  */
    0x39,0x80,0x30,0x37,0x7E,0x38,0x3C,0x3E,
    /*  F    H    D        Caps  G    S    A  */
    0x66,0x68,0x64,0x80,0x82,0x67,0x73,0x61,
    /* SHIFT */
    0x4C,0x4A,0x3A,0x80,0x80,0x4B,0x5C,0x5E, 0x4F,0x80,0x50,0x55,0x9B,0x49,0x5F,0x7C,
    0x56,0x80,0x43,0x80,0x80,0x42,0x58,0x5A, 0x24,0x80,0x23,0x26,0x1B,0x25,0x22,0x21,
    0x5B,0x20,0x5D,0x4E,0x80,0x4D,0x3F,0x80, 0x52,0x80,0x45,0x59,0x9F,0x54,0x57,0x51,
    0x28,0x80,0x29,0x27,0x9C,0x40,0x7D,0x9D, 0x46,0x48,0x44,0x80,0x83,0x47,0x53,0x41,
    /* CONTROL */
    0x0C,0x0A,0x7B,0x80,0x80,0x0B,0x1E,0x1F, 0x0F,0x80,0x10,0x15,0x9B,0x09,0x1C,0x1D,
    0x16,0x80,0x03,0x80,0x80,0x02,0x18,0x1A, 0x80,0x80,0x85,0x80,0x1B,0x80,0xFD,0x80,
    0x00,0x20,0x60,0x0E,0x80,0x0D,0x80,0x80, 0x12,0x80,0x05,0x19,0x9E,0x14,0x17,0x11,
    0x80,0x80,0x80,0x80,0xFE,0x80,0x7D,0xFF, 0x06,0x08,0x04,0x80,0x84,0x07,0x13,0x01,
};

#define KEY_SHIFT 0x40
#define KEY_CTRL  0x80
#define K_UP      (14 | KEY_CTRL)
#define K_DOWN    (15 | KEY_CTRL)
#define K_LEFT    (6 | KEY_CTRL)
#define K_RIGHT   (7 | KEY_CTRL)
#define K_RETURN  12
#define K_BKSP    52
#define K_TAB     44
#define K_ESC     28
#define K_SPACE   33
#define K_CAPS    60
#define K_INVERSE 39
#define K_HELP    17

static int8_t code_for[128];                /* ATASCII -> key code (+$40 if shifted) */
static volatile int consol_keys;            /* bit 0 START, 1 SELECT, 2 OPTION */
static volatile int stick_bits;             /* bit 0 up, 1 down, 2 left, 3 right */
static volatile int fire, key_down, reset_request;
static volatile int pad_bits;               /* keypad joystick, same bits as stick_bits */
static volatile int stick2_bits, stick2_fire;
static volatile int menu_open, menu_request, stick2_on, swapped;

/* keys for the menu: a ring, filled by the interrupt handler (or the
 * simulator's script) and emptied by menu.c */
static volatile int menu_q[16];
static volatile unsigned menu_head, menu_tail;

static void menu_push(int key)
{
    unsigned next = (menu_head + 1) % 16;
    if (next != menu_tail) {                /* a full ring drops the key */
        menu_q[menu_head] = key;
        menu_head = next;
    }
}

int kbd_menu_key(void)
{
    if (menu_head == menu_tail)
        return MK_NONE;
    int k = menu_q[menu_tail];
    menu_tail = (menu_tail + 1) % 16;
    return k;
}

int kbd_menu_is_open(void) { return menu_open; }

int kbd_take_menu(void)
{
    int m = menu_request;
    menu_request = 0;
    return m;
}

int kbd_code_for_char(uint8_t c)
{
    return c < 128 ? code_for[c] : -1;
}

static void build_tables(void)
{
    for (int c = 0; c < 128; c++)
        code_for[c] = -1;
    for (int i = 127; i >= 0; i--) {        /* prefer unshifted keys */
        uint8_t a = keydef[i];
        if (a < 0x80)
            code_for[a] = (int8_t)i;
    }
}

int kbd_consol(void)    { return 7 & ~consol_keys; }
int kbd_trigger(void)   { return swapped ? stick2_fire : fire; }
int kbd_key_down(void)  { return key_down; }

int kbd_stick(void)
{
    return swapped ? 15 & ~stick2_bits : 15 & ~(stick_bits | pad_bits);
}

int kbd_stick2(void)    { return swapped ? 15 & ~(stick_bits | pad_bits) : 15 & ~stick2_bits; }
int kbd_trigger2(void)  { return swapped ? fire : stick2_fire; }

int  kbd_stick2_enabled(void) { return stick2_on; }
void kbd_set_swap(int on)     { swapped = on; }
int  kbd_swapped(void)        { return swapped; }
int  kbd_reset_pending(void)  { return reset_request; }

const uint8_t *kbd_keydef(void)
{
    return keydef;
}

void kbd_break(void)
{
    machine_break();
}

/* A key typed (the script of the simulator): POKEY's queue, then the
 * interrupt handler in the OS ROM, as for any key. */
void kbd_press(int code)
{
    if (!menu_open) {
        machine_key(code);
        return;
    }
    /* the simulator's script types Atari key codes: turn them into menu keys */
    switch (code) {
    case 14 | 0x80: menu_push(MK_UP); return;
    case 15 | 0x80: menu_push(MK_DOWN); return;
    case 6 | 0x80:  menu_push(MK_LEFT); return;
    case 7 | 0x80:  menu_push(MK_RIGHT); return;
    case 12:        menu_push(MK_ENTER); return;
    case 28:        menu_push(MK_ESC); return;
    case 52:        menu_push(MK_BACK); return;
    case 44:        menu_push(MK_TAB); return;
    }
    int c = keydef[(code & 0x3F) + ((code & KEY_SHIFT) ? 64 : 0)];
    if (c > ' ' && c < 0x7F)
        menu_push(c >= 'A' && c <= 'Z' ? c + 32 : c);
    else if (c == ' ')
        menu_push(' ');
}

int kbd_take_reset(void)
{
    int r = reset_request;
    reset_request = 0;
    return r;
}

/* ---- K: --------------------------------------------------------------- */

static int is_control(uint8_t c)            /* not affected by inverse video */
{
    uint8_t b = c & 0x7F;
    return (b >= 0x1B && b <= 0x1F) || b >= 0x7D;
}

static int blocked;                         /* K: has nothing to give right now */

int kbd_blocked(void)
{
    return blocked;
}

int k_get(uint8_t *out)
{
    for (;;) {
        if (vmem[CH] == 0xFF) {
            if (vmem[BRKKEY] == 0) {
                vmem[BRKKEY] = 0x80;
                blocked = 0;
                return 128;
            }
            blocked = 1;
            return K_WOULD_BLOCK;
        }
        blocked = 0;
        uint8_t code = vmem[CH];
        vmem[CH] = 0xFF;
        if (!vmem[NOCLIK])
            sound_click();
        if (code >= 0xC0)                   /* Ctrl+Shift: click only */
            continue;
        uint8_t c = keydef[(code & 0x3F) + ((code & KEY_CTRL) ? 128 : (code & KEY_SHIFT) ? 64 : 0)];
        switch (c) {
        case 0x80:
            continue;
        case 0x81:
            vmem[INVFLG] ^= 0x80;
            continue;
        case 0x82:                          /* XL/XE: CAPS toggles caps on/off */
            vmem[SHFLOK] = vmem[SHFLOK] ? 0 : 0x40;
            kbd_update_leds();
            continue;
        case 0x83:
            vmem[SHFLOK] = 0x40;
            kbd_update_leds();
            continue;
        case 0x84:
            vmem[SHFLOK] = 0x80;
            kbd_update_leds();
            continue;
        case 0x85:
            return 136;
        }
        if (c >= 'a' && c <= 'z') {
            if (vmem[SHFLOK] & 0x40)
                c -= 32;
            else if (vmem[SHFLOK] & 0x80)
                c &= 0x1F;
        }
        if (vmem[INVFLG] && !is_control(c))
            c ^= 0x80;
        vmem[ATACHR] = c;
        *out = c;
        return 0;
    }
}

#ifndef HOST_SIM
/* ---- PS/2 hardware ------------------------------------------------------ */

#define KBD_DATA    0x60
#define KBD_STATUS  0x64

/* US layout, scan code set 1, codes 0x00..0x39 */
static const char normal_map[] =
    "\0\x1b" "1234567890-=\b\t"
    "qwertyuiop[]\n\0"
    "asdfghjkl;'`\0\\"
    "zxcvbnm,./\0*\0 ";
static const char shift_map[] =
    "\0\x1b" "!@#$%^&*()_+\b\t"
    "QWERTYUIOP{}\n\0"
    "ASDFGHJKL:\"~\0|"
    "ZXCVBNM<>?\0*\0 ";

static int lshift, rshift, lctrl, rctrl, lalt, extended, pause_skip;
static int paused, turbo;
static int kp0, kp_enter;                   /* the fire keys of the keypad */
static unsigned pad_held;                   /* keypad keys down: bit n = scan code 0x47 + n */
static unsigned edge_down;                  /* keys that act once per press */
static uint8_t held_sc;                     /* scan code of the key pressed last, 0 = released */
static int held_code = -1;                  /* ... and what it is on the Atari */

static void wait_input_empty(void)
{
    for (int i = 0; i < 100000 && (inb(KBD_STATUS) & 2); i++)
        ;
}

void kbd_update_leds(void)
{
    uint32_t flags = irq_save();
    wait_input_empty();
    outb(KBD_DATA, 0xED);
    wait_input_empty();
    outb(KBD_DATA, (uint8_t)(((vmem[SHFLOK] & 0x40) ? 4 : 0) | (stick2_on ? 1 : 0)));
    irq_restore(flags);
}

static int stick_bit(uint8_t sc)
{
    switch (sc) {
    case 0x48: return 1;
    case 0x50: return 2;
    case 0x4B: return 4;
    case 0x4D: return 8;
    default:   return 0;
    }
}

/* The keypad as a joystick: for scan codes 0x47-0x53 (7 8 9 - 4 5 6 + 1 2 3 0 .)
 * the directions it pushes, in stick_bits' bits */
static const uint8_t pad_dirs[13] = { 1 | 4, 1, 1 | 8, 0, 4, 0, 8, 0, 2 | 4, 2, 2 | 8, 0, 0 };

/* 1 on the press, not on the PC's repeats of it */
static int press_edge(unsigned bit, int down)
{
    int was = edge_down & bit;
    edge_down = down ? edge_down | bit : edge_down & ~bit;
    return down && !was;
}

int kbd_paused(void) { return paused; }
int kbd_turbo(void)  { return turbo; }

static int translate(uint8_t sc, int shift, int ctrl)
{
    switch (sc) {                           /* keys that ignore the 0xE0 prefix */
    case 0x48: return K_UP;
    case 0x50: return K_DOWN;
    case 0x4B: return K_LEFT;
    case 0x4D: return K_RIGHT;
    case 0x47: return 54 | KEY_SHIFT;                       /* Home = CLEAR */
    case 0x52: return 55 | (shift ? KEY_SHIFT : KEY_CTRL);  /* Insert */
    case 0x53: return 52 | (shift ? KEY_SHIFT : KEY_CTRL);  /* Delete */
    }
    int mods = (shift ? KEY_SHIFT : 0) | (ctrl ? KEY_CTRL : 0);
    if (extended)
        return sc == 0x1C ? K_RETURN | mods : sc == 0x35 ? code_for['/'] : -1;
    switch (sc) {
    case 0x1C: return K_RETURN | mods;
    case 0x0E: return K_BKSP | mods;
    case 0x0F: return K_TAB | mods;
    case 0x01: return K_ESC | mods;
    case 0x39: return K_SPACE | mods;
    case 0x3A: return K_CAPS | mods;
    case 0x29:
    case 0x3B: return K_INVERSE;
    }
    if (sc >= sizeof normal_map - 1)
        return -1;
    uint8_t base = (uint8_t)normal_map[sc];
    if (!base)
        return -1;
    if (base >= 'a' && base <= 'z')
        return code_for[base] | mods;
    if (ctrl) {
        int code = code_for[base];
        return code < 0 ? -1 : ((code & 0x3F) | mods);
    }
    uint8_t c = (uint8_t)(shift ? shift_map[sc] : base);
    return code_for[c];                     /* includes Atari SHIFT if needed */
}

/* a key for the menu, from its scan code */
static void menu_scan(uint8_t sc, int shift)
{
    int k = MK_NONE;
    switch (sc) {
    case 0x48: k = MK_UP; break;
    case 0x50: k = MK_DOWN; break;
    case 0x4B: k = MK_LEFT; break;
    case 0x4D: k = MK_RIGHT; break;
    case 0x49: k = MK_PGUP; break;
    case 0x51: k = MK_PGDN; break;
    case 0x47: k = MK_HOME; break;
    case 0x4F: k = MK_END; break;
    case 0x1C: k = MK_ENTER; break;
    case 0x01: k = MK_ESC; break;
    case 0x58: k = MK_CLOSE; break;                 /* F12 again */
    case 0x0E: k = MK_BACK; break;
    case 0x0F: k = MK_TAB; break;
    case 0x39: k = ' '; break;
    default:
        if (!extended && sc < sizeof normal_map - 1 && normal_map[sc] > ' ')
            k = shift ? shift_map[sc] : normal_map[sc];
        break;
    }
    if (k)
        menu_push(k);
}

/* nothing is held: what was down when the menu opened or closed */
static void release_all(void)
{
    stick_bits = stick2_bits = pad_bits = 0;
    pad_held = 0;
    kp0 = kp_enter = 0;
    fire = stick2_fire = 0;
    held_sc = 0;
    held_code = -1;
    key_down = 0;
    pokey_key_set(-1, 0, 0);
}

void kbd_menu_open(int on)
{
    uint32_t flags = irq_save();
    menu_head = menu_tail = 0;
    menu_open = on;
    release_all();
    irq_restore(flags);
}

void kbd_set_stick2(int on)
{
    stick2_on = on;
    stick2_bits = 0;
    kbd_update_leds();
}

static void keyboard_irq(struct regs *r)
{
    (void)r;
    uint8_t sc = inb(KBD_DATA);
    if (sc == 0xFA || sc == 0xFE || sc == 0x00 || sc == 0xFF)
        return;
    if (pause_skip) {
        pause_skip--;
        return;
    }
    if (sc == 0xE1) {                       /* Pause key: BREAK */
        pause_skip = 5;
        kbd_break();
        return;
    }
    if (sc == 0xE0) {
        extended = 1;
        return;
    }
    int released = sc & 0x80;
    sc &= 0x7F;
    int down = !released;

    if (menu_open && sc != 0x2A && sc != 0x36 && sc != 0x1D && sc != 0x38) {   /* not a modifier */
        /* The keys that act once per press keep their state while the menu
         * is open, or the next F12 would find it still "down", and a held F12
         * would open the menu again as soon as it was closed. */
        int fresh = 1;
        if (sc == 0x58)
            fresh = press_edge(2, down);
        else if (sc == 0x43)
            press_edge(1, down);
        else if (sc == 0x46)
            press_edge(4, down);
        if (down && fresh) {
            if (sc == 0x3F)                                 /* F5 still resets */
                reset_request = lshift || rshift ? 2 : 1;
            menu_scan(sc, lshift || rshift);
        }
        extended = 0;
        return;
    }

    switch (sc) {
    case 0x2A: if (!extended) lshift = down; goto done;
    case 0x36: rshift = down; goto done;
    case 0x1D: if (extended) rctrl = down; else lctrl = down; goto done;
    case 0x38: if (!extended) lalt = down; goto done;
    case 0x3C: consol_keys = down ? consol_keys | 1 : consol_keys & ~1; goto done;
    case 0x3D: consol_keys = down ? consol_keys | 2 : consol_keys & ~2; goto done;
    case 0x3E: consol_keys = down ? consol_keys | 4 : consol_keys & ~4; goto done;
    case 0x43:                              /* F9 */
        if (press_edge(1, down))
            paused = !paused;
        goto done;
    case 0x44: turbo = down; goto done;     /* F10 */
    case 0x58:                              /* F12 */
        if (press_edge(2, down)) {
            menu_request = 1;
            paused = 0;                     /* the menu works on a paused machine too */
        }
        goto done;
    case 0x46:                              /* Scroll Lock: the second joystick */
        if (!extended && press_edge(4, down))
            kbd_set_stick2(!stick2_on);
        goto done;
    }
    if (stick2_on && !extended) {           /* W A S D */
        int b = sc == 0x11 ? 1 : sc == 0x1F ? 2 : sc == 0x1E ? 4 : sc == 0x20 ? 8 : 0;
        if (b) {
            stick2_bits = down ? stick2_bits | b : stick2_bits & ~b;
            goto done;
        }
    }
    if (!extended && sc >= 0x47 && sc <= 0x53 && sc != 0x4A && sc != 0x4E) {
        if (sc == 0x52)                     /* keypad 0 */
            kp0 = down;
        else
            pad_held = down ? pad_held | 1u << (sc - 0x47) : pad_held & ~(1u << (sc - 0x47));
        goto done;
    }
    if (extended && sc == 0x1C) {           /* keypad Enter fires; it is Return in BASIC */
        kp_enter = down;
        goto done;
    }
    if (stick_bit(sc))
        stick_bits = down ? stick_bits | stick_bit(sc) : stick_bits & ~stick_bit(sc);
    int repeat = down && sc == held_sc;     /* the PC's auto-repeat; the machine has its own */
    if (down)
        held_sc = sc;
    else if (sc == held_sc) {
        held_sc = 0;
        held_code = -1;
    }
    key_down = held_sc != 0;
    if (down && !repeat) {
        int shift = lshift || rshift, ctrl = lctrl || rctrl;
        held_code = -1;
        if (sc == 0x3F) {
            reset_request = shift ? 2 : 1;                  /* F5 */
            paused = 0;
        }
        else if (sc == 0x40) {
            held_code = K_HELP | (shift ? KEY_SHIFT : 0) | (ctrl ? KEY_CTRL : 0);
        } else if (sc == 0x41)
            kbd_break();                                    /* F7 = BREAK */
        else {
            held_code = translate(sc, shift, ctrl);
        }
    }
done:
    extended = 0;
    pad_bits = 0;
    for (int n = 0; n < 13; n++)
        if (pad_held & 1u << n)
            pad_bits |= pad_dirs[n];
    fire = rctrl || lalt || kp0 || kp_enter;
    stick2_fire = stick2_on && lshift;
    if (held_code >= 0)                     /* POKEY sees the keys themselves */
        pokey_key_set(held_code & 0x3F, held_code & KEY_SHIFT, held_code & KEY_CTRL);
    else
        pokey_key_set(-1, lshift || rshift, lctrl || rctrl);
}

/* ---- the 8042 keyboard controller --------------------------------------------
 * A BIOS usually leaves it ready, but not always (and USB "legacy"
 * emulation is a controller too): set it up ourselves, waiting for the
 * hardware only for as long as it can sensibly take. */

static int wait_write(void)                 /* the controller can take a byte */
{
    for (int i = 0; i < 20000; i++) {
        if (!(inb(KBD_STATUS) & 2))
            return 1;
        io_wait();
    }
    return 0;
}

static int wait_read(int ms)                /* a byte is waiting */
{
    for (int i = 0; i < ms * 1000; i++) {
        if (inb(KBD_STATUS) & 1)
            return 1;
        io_wait();
    }
    return 0;
}

static void controller(uint8_t cmd)
{
    if (wait_write())
        outb(KBD_STATUS, cmd);
}

static int to_keyboard(uint8_t b)           /* 1 if the keyboard acknowledged it */
{
    for (int tries = 0; tries < 3; tries++) {
        if (!wait_write())
            return 0;
        outb(KBD_DATA, b);
        if (!wait_read(50))
            return 0;
        uint8_t r = inb(KBD_DATA);
        if (r == 0xFA)
            return 1;
        if (r != 0xFE)                      /* anything but "send it again" */
            return 0;
    }
    return 0;
}

static void flush(void)
{
    for (int i = 0; i < 64 && (inb(KBD_STATUS) & 1); i++)
        inb(KBD_DATA);
}

static void controller_init(void)
{
    controller(0xAD);                       /* keyboard and mouse off meanwhile */
    controller(0xA7);
    flush();
    controller(0x20);                       /* read the configuration byte */
    uint8_t cfg = 0x45;                     /* a plain one if it does not answer */
    if (wait_read(50))
        cfg = inb(KBD_DATA);
    cfg = (uint8_t)((cfg | 0x41) & ~0x12);  /* IRQ 1 on, scan codes translated to
                                               set 1, keyboard clock on, no mouse IRQ */
    controller(0x60);
    if (wait_write())
        outb(KBD_DATA, cfg);
    controller(0xAE);                       /* keyboard on */
    if (to_keyboard(0xFF) && wait_read(500))/* reset: it says 0xAA when it has passed */
        inb(KBD_DATA);
    if (to_keyboard(0xF0))                  /* scan code set 2, which the controller translates */
        to_keyboard(0x02);
    to_keyboard(0xF4);                      /* send keys */
    flush();
}

void kbd_init(void)
{
    build_tables();
    controller_init();
    irq_install(1, keyboard_irq);
    kbd_update_leds();
}

int kbd_shift(void)
{
    return lshift || rshift;
}
#else
/* host simulator: input comes from host/sim.c */
static int shift_held;
int kbd_shift(void) { return shift_held; }
void sim_set_shift(int on) { shift_held = on; }
int kbd_paused(void) { return 0; }
int kbd_turbo(void) { return 0; }
void sim_kbd_init(void) { build_tables(); }
void sim_set_consol(int bits) { consol_keys = bits; }
void sim_set_stick(int bits, int trig) { stick_bits = bits; fire = trig; }
void sim_request_reset(int how) { reset_request = how; }

/* the script's {F12} and the menu's keys that have no Atari key code */
void sim_request_menu(void) { menu_request = 1; }
void sim_menu_key(int mk) { menu_push(mk); }
int  sim_menu_open(void) { return menu_open; }

void kbd_menu_open(int on)
{
    menu_head = menu_tail = 0;
    menu_open = on;
    stick_bits = pad_bits = stick2_bits = 0;
}

void kbd_set_stick2(int on) { stick2_on = on; stick2_bits = 0; }
#endif
