/* keyboard.h - the Atari keyboard, console keys and joystick on a PC.
 *
 * Like the Atari, the interrupt only stores an Atari key code in CH (764);
 * the K: device turns it into ATASCII using the key table, SHFLOK (CAPS)
 * and INVFLG. PC keys are mapped by the character they produce, so
 * Shift+2 gives '@' even though the Atari has '@' on Shift+8.
 *
 *   F2 START  F3 SELECT  F4 OPTION  F5 RESET (Shift+F5: power off/on)
 *   F6 HELP   F7 or Pause: BREAK    F1 or `: the Atari (inverse video) key
 *   arrows: cursor keys and joystick 0, Right Ctrl / Left Alt: fire
 *   numeric keypad: joystick 0 (8 4 6 2 and the diagonals 7 9 1 3), keypad
 *     0 and keypad Enter: fire
 *   Scroll Lock: joystick 1 on W A S D, Left Shift fires (its LED is on)
 *   F9 pause (again to go on), F10 faster while held, F12 the menu
 */
#ifndef KEYBOARD_H
#define KEYBOARD_H
#include <stdint.h>

void kbd_init(void);
void kbd_update_leds(void);
int  kbd_consol(void);           /* CONSOL value: 7 = no console key down */
int  kbd_stick(void);            /* joystick 0 nibble: 15 = centre */
int  kbd_trigger(void);          /* 1 = fire button down */
int  kbd_key_down(void);
int  kbd_code_for_char(uint8_t atascii);   /* Atari key code that types it, -1 if none */
void kbd_press(int code);        /* store a key code in CH like the IRQ does */
int  kbd_take_reset(void);       /* 0 none, 1 RESET, 2 power cycle */
int  kbd_shift(void);            /* a SHIFT key is held (SKSTAT) */
void kbd_break(void);            /* the BREAK key was pressed */
const uint8_t *kbd_keydef(void); /* the 192-byte key table (plain, SHIFT, CONTROL) */
int  kbd_take_menu(void);        /* F12 was pressed since the last call */
int  kbd_reset_pending(void);    /* RESET was asked for and not yet taken */

/* ---- keys for the menu (menu.c) ----
 * While the menu is open the keys go to kbd_menu_key() and the machine sees
 * none of them (what is held when it opens or closes counts as released).
 * Printable keys are their ASCII code, letters in lower case. */
enum { MK_NONE = 0, MK_UP = 256, MK_DOWN, MK_LEFT, MK_RIGHT, MK_PGUP, MK_PGDN,
       MK_HOME, MK_END, MK_ENTER, MK_ESC, MK_BACK, MK_TAB,
       MK_CLOSE };                  /* F12: close the whole menu */
void kbd_menu_open(int on);
int  kbd_menu_is_open(void);
int  kbd_menu_key(void);         /* the next key, or MK_NONE */

/* joystick settings */
void kbd_set_stick2(int on);     /* joystick 1 on W A S D (Scroll Lock) */
int  kbd_stick2_enabled(void);
void kbd_set_swap(int on);       /* the two joysticks change ports */
int  kbd_swapped(void);
int  kbd_paused(void);           /* F9 stopped the machine */
int  kbd_turbo(void);            /* F10 is held: don't wait for the next frame */

/* K: device. Returns 0, 128 (BREAK) or 136 (Ctrl+3, end of file). With no
 * key it returns K_WOULD_BLOCK instead of waiting, and the OS puts the PC
 * back on the handler's trap: the machine's interrupts keep running and the
 * handler is asked again. This is the only way of waiting for a key. */
#define K_WOULD_BLOCK (-1)
int  k_get(uint8_t *atascii);
int  kbd_blocked(void);          /* the last k_get() found no key (the simulator's idea of "idle") */

#endif
