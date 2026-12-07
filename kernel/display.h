/* display.h - the GRAPHICS modes: display list and screen memory, set up
 * the way the Atari OS does it. ANTIC and GTIA draw them (see the machine);
 * screen memory is in the Atari RAM where the OS puts it. */
#ifndef DISPLAY_H
#define DISPLAY_H
#include <stdint.h>

/* GRAPHICS mode (0-15). split = 4-line text window at the bottom,
 * clear = zero screen memory. Allocates memory below RAMTOP like the OS
 * and sets SAVMSC, TXTMSC, MEMTOP, SDLSTL, DINDEX, BOTSCR. Returns 0 or
 * Atari error 147 (not enough memory - GRAPHICS 0 is reopened). */
int  display_open(int mode, int split, int clear);

int  display_mode(void);
int  display_split(void);
int  display_width(void);             /* positions across for S: */
int  display_height(void);            /* rows for S: (full screen) */
int  display_is_text(void);           /* GR.0, 1, 2, 12, 13 */
uint16_t display_savmsc(void);
int  display_bytes_per_line(void);
int  display_bpp(void);               /* bits per pixel, 8 for text modes */

#endif
