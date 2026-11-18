/* keyboard.c - PS/2 keyboard driver.
 *
 * The keyboard controller raises IRQ 1 for every key press AND release and
 * we read a "scan code" (set 1) from port 0x60. We translate scan codes to
 * ATASCII ourselves, the Atari way: Ctrl+letter gives graphics characters,
 * CAPS is on at power-up, F1 toggles inverse video (the Atari key). */
#include "keyboard.h"
#include "idt.h"
#include "io.h"
#include "memmap.h"
#include "editor.h"

#define KBD_DATA    0x60
#define KBD_STATUS  0x64

/* Scan code set 1, index = scan code, for codes 0x00..0x39. */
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

static volatile uint8_t queue[32];
static volatile unsigned q_head, q_tail;
static int shift, ctrl, extended, pause_skip;

static void push_key(uint8_t c)
{
    unsigned next = (q_head + 1) % sizeof queue;
    if (next != q_tail) {               /* drop keys if the buffer is full */
        queue[q_head] = c;
        q_head = next;
    }
}

static void wait_input_empty(void)
{
    for (int i = 0; i < 100000 && (inb(KBD_STATUS) & 2); i++)
        ;
}

void kbd_update_leds(void)
{
    uint32_t flags = irq_save();
    wait_input_empty();
    outb(KBD_DATA, 0xED);               /* "set LEDs" command */
    wait_input_empty();
    outb(KBD_DATA, vmem[SHFLOK] == 64 ? 4 : 0);   /* bit 2 = CAPS LOCK */
    irq_restore(flags);
}

/* Keys that work the same with or without the 0xE0 prefix (arrows etc.
 * on the numeric keypad arrive without it). Returns -1 if not one. */
static int edit_key(uint8_t sc)
{
    switch (sc) {
    case 0x48: return A_UP;
    case 0x50: return A_DOWN;
    case 0x4B: return A_LEFT;
    case 0x4D: return A_RIGHT;
    case 0x47: return A_CLEAR;                       /* Home  = CLEAR  */
    case 0x52: return shift ? A_INS_LINE : A_INS_CHAR; /* Insert */
    case 0x53: return shift ? A_DEL_LINE : A_DEL_CHAR; /* Delete */
    default:   return -1;
    }
}

static int translate(uint8_t sc)
{
    int c = edit_key(sc);
    if (c >= 0)
        return c;
    if (extended)
        return sc == 0x1C ? A_EOL : sc == 0x35 ? '/' : -1;

    if (sc == 0x3A) {                   /* CAPS LOCK */
        vmem[SHFLOK] = vmem[SHFLOK] == 64 ? 0 : 64;
        kbd_update_leds();
        return -1;
    }
    if (sc == 0x3B) {                   /* F1 = inverse video toggle */
        vmem[INVFLG] ^= 0x80;
        return -1;
    }
    if (sc >= sizeof normal_map - 1)
        return -1;

    c = (uint8_t)normal_map[sc];
    switch (c) {
    case 0:    return -1;
    case 0x1b: return A_ESC;
    case '\n': return A_EOL;
    case '\t': return A_TAB;
    case '\b': return shift ? A_DEL_LINE : ctrl ? A_DEL_CHAR : A_BACKSPACE;
    }

    if (c >= 'a' && c <= 'z') {
        if (ctrl)
            c = c - 'a' + 1;            /* Ctrl+A..Z: graphics characters */
        else if (shift || vmem[SHFLOK] == 64)
            c = c - 'a' + 'A';
    } else if (ctrl) {
        c = c == ',' ? 0 : c == '.' ? 96 : c == ';' ? 123 : -1;  /* heart, diamond, spade */
    } else if (shift) {
        c = (uint8_t)shift_map[sc];
    }
    if (c < 0 || c == '`' || c == '{' || c == '}' || c == '~')
        return -1;                      /* not in ATASCII */

    if (c < A_ESC || (c >= 32 && c < A_CLEAR))
        c |= vmem[INVFLG] & 0x80;       /* inverse video applies to characters only */
    return c;
}

static void keyboard_irq(struct regs *r)
{
    (void)r;
    uint8_t sc = inb(KBD_DATA);

    if (sc == 0xFA || sc == 0xFE || sc == 0x00 || sc == 0xFF)
        return;                         /* ACK / resend / error bytes */
    if (pause_skip) {                   /* Pause sends E1 1D 45 E1 9D C5 */
        pause_skip--;
        return;
    }
    if (sc == 0xE1) { pause_skip = 5; return; }
    if (sc == 0xE0) { extended = 1; return; }

    int released = sc & 0x80;
    sc &= 0x7F;

    if (sc == 0x1D) {                   /* left or right Ctrl */
        ctrl = !released;
    } else if ((sc == 0x2A || sc == 0x36) && !extended) {
        shift = !released;              /* E0 2A is a fake shift - ignore it */
    } else if (!released) {
        int c = translate(sc);
        if (c >= 0)
            push_key((uint8_t)c);
    }
    extended = 0;
}

void kbd_init(void)
{
    while (inb(KBD_STATUS) & 1)         /* throw away anything pending */
        inb(KBD_DATA);
    irq_install(1, keyboard_irq);
    kbd_update_leds();
}

int kbd_getkey(void)
{
    for (;;) {
        cpu_cli();
        if (q_head != q_tail) {
            uint8_t c = queue[q_tail];
            q_tail = (q_tail + 1) % sizeof queue;
            cpu_sti();
            memmap_key_pressed();
            return c;
        }
        cpu_sti_hlt();                  /* sleep until the next interrupt */
        memmap_idle();
    }
}
