/* screen.h - the S: device: graphics through the OS, like on the Atari.
 * BASIC's GRAPHICS, PLOT, DRAWTO, LOCATE, XIO 18 and PRINT #6 all end up
 * here. The graphics cursor is ROWCRS/COLCRS, the last point OLDROW/OLDCOL. */
#ifndef SCREEN_H
#define SCREEN_H
#include <stdint.h>

int s_open(uint8_t aux1, uint8_t aux2);   /* aux2 = mode, aux1 $10 = text window, $20 = no clear */
int s_put(uint8_t c);
int s_get(uint8_t *c);
int s_draw(int fill);                     /* XIO 17 (DRAWTO) / XIO 18 (fill) */

#endif
