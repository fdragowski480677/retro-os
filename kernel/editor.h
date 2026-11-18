/* editor.h - the "E:" device: a full-screen editor in the Atari style.
 *
 * You can move the cursor anywhere on the screen and press RETURN on any
 * line - that line is what gets read. Output understands ATASCII control
 * codes, so PRINT CHR$(125) clears the screen just like on the Atari. */
#ifndef EDITOR_H
#define EDITOR_H
#include <stdint.h>

/* ATASCII control codes */
#define A_ESC        27
#define A_UP         28
#define A_DOWN       29
#define A_LEFT       30
#define A_RIGHT      31
#define A_CLEAR      125
#define A_BACKSPACE  126
#define A_TAB        127
#define A_EOL        155     /* end of line - the Atari's RETURN */
#define A_DEL_LINE   156
#define A_INS_LINE   157
#define A_BELL       253
#define A_DEL_CHAR   254
#define A_INS_CHAR   255

void e_init(void);
void e_putc(uint8_t c);           /* ATASCII, control codes are executed  */
void e_putglyph(uint8_t c);       /* ATASCII, always drawn as a character */
void e_puts(const char *s);       /* ASCII string, '\n' = EOL             */
int  e_getline(uint8_t *buf, int max);  /* wait for RETURN, return length */
int  e_column(void);              /* cursor column relative to margin     */
int  e_at_home(void);             /* cursor at top-left of a clean screen */

void e_redraw_all(void);
void e_redraw_cell(int offset);
void e_cursor_update(void);

#endif
