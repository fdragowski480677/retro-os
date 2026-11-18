/* keyboard.h - PS/2 keyboard ("K:" device), delivers ATASCII codes. */
#ifndef KEYBOARD_H
#define KEYBOARD_H

void kbd_init(void);
int  kbd_getkey(void);        /* waits (CPU halted) until a key is pressed */
void kbd_update_leds(void);   /* CAPS LOCK LED follows SHFLOK (702)       */

#endif
