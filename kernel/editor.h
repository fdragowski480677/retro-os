/* editor.h - the E: device: the Atari full-screen editor.
 *
 * Move the cursor anywhere and press RETURN: the whole logical line under
 * the cursor (up to 3 screen rows, 120 characters) is what gets read.
 * Output understands the ATASCII control codes, so PRINT CHR$(125) clears
 * the screen. In split-screen graphics modes the editor uses the text
 * window, like the OS. */
#ifndef EDITOR_H
#define EDITOR_H
#include <stdint.h>

#define A_EOL 0x9B

void e_open(void);                         /* GRAPHICS 0, clear, cursor home */
void e_reset_state(void);                  /* after the screen was reopened */
int  e_put(uint8_t c);                     /* 0 or an Atari error */
int  e_get_record(uint8_t *buf, int max, int *len);   /* 0, 128, 136 */
int  e_get_byte(uint8_t *c);
void e_put_char_gr0(uint8_t c);            /* S: in GRAPHICS 0 */
void e_show_cursor(void);

#endif
