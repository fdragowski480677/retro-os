/* gtia.h - GTIA: colours, players and missiles, priorities, collisions,
 * triggers and the console keys.
 *
 * GTIA has its own position on the line, the colour clock (cc): 228 of
 * them, two per machine cycle, the numbers that HPOS registers use. What it
 * needs to know of the playfield is in antic.h (struct playfield).
 *
 * The picture is 384 x 240 hi-res pixels: colour clocks 32-223 across and
 * scan lines 8-247 down. A normal playfield is the 320 pixels in the
 * middle, like on a TV. */
#ifndef GTIA_H
#define GTIA_H
#include <stdint.h>

#define SCR_W       384
#define SCR_H       240
#define FIRST_LINE  8
#define LINE_CC     228

void gtia_reset(void);
uint8_t gtia_read(int reg);             /* reg 0-31 */
void gtia_write(int reg, uint8_t v);

/* what ANTIC tells GTIA */
void gtia_dma(int what, uint8_t v);     /* 0-3: a player's byte, 4: the missiles' */
void gtia_playfield(int what, int v);   /* DMACTL or HSCROL written */
enum { PF_WIDTH = 32, PF_DELAY };
void gtia_line_end(void);               /* the beam is at the end of a line */

extern uint8_t gtia_gractl;
extern uint8_t gtia_border;             /* COLBK, for what is outside the picture */

/* the console speaker moved to level 0 or 1 (CONSOL bit 3) */
void sound_console(int level);

#endif
