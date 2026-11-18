/* display.h - ANTIC + GTIA: turn screen memory into a picture.
 *
 * Screen memory lives in the Atari memory (vmem) exactly where the Atari
 * OS puts it, so POKEing into it changes the picture and PEEK reads it.
 */
#ifndef DISPLAY_H
#define DISPLAY_H
#include <stdint.h>

/* GRAPHICS mode (0-15). split = 4-line text window at the bottom,
 * clear = zero screen memory. Allocates memory below RAMTOP like the OS
 * and sets SAVMSC, TXTMSC, MEMTOP, SDLSTL, DINDEX, BOTSCR. Returns 0 or
 * Atari error 147 (not enough memory - GRAPHICS 0 is reopened). */
int  display_open(int mode, int split, int clear);

void display_redraw(void);
void display_write(uint16_t addr);    /* a byte of Atari memory changed */
void display_colors(void);            /* colour shadow registers changed */
void display_config(void);            /* CHBAS / CHACT / SDMCTL changed */
void display_service(void);           /* do deferred redraws */

int  display_mode(void);
int  display_split(void);
int  display_width(void);             /* positions across for S: */
int  display_height(void);            /* rows for S: (full screen) */
int  display_is_text(void);           /* GR.0, 1, 2, 12, 13 */
uint16_t display_savmsc(void);
int  display_bytes_per_line(void);
int  display_bpp(void);               /* bits per pixel, 8 for text modes */

#endif
