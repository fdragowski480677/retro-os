/* antic.h - ANTIC (display list processor) and GTIA (colours, players and
 * missiles, priorities, collisions) for the 6502 machine, one scan line
 * at a time.
 *
 * The picture is 384 x 240 hi-res pixels: colour clocks 32-223 across
 * (a wide playfield) and scan lines 8-247 down. A normal playfield is the
 * 320 pixels in the middle, like on a TV. */
#ifndef ANTIC_H
#define ANTIC_H
#include <stdint.h>

#define SCR_W       384
#define SCR_H       240
#define FIRST_LINE  8
#define VBL_LINE    248
#define PAL_LINES   312
#define LINE_CYCLES 114

struct antic {
    uint8_t dmactl, chactl, hscrol, vscrol, pmbase, chbase, nmien, nmist;
    uint16_t dlist;
};

struct gtia {
    uint8_t hposp[4], hposm[4], sizep[4], sizem, grafp[4], grafm;
    uint8_t colpm[4], colpf[4], colbk, prior, vdelay, gractl, consol_out;
    uint8_t mpf[4], ppf[4], mpl[4], ppl[4];        /* collisions */
};

extern struct antic antic;
extern struct gtia gtia;

uint8_t antic_mem(uint16_t addr);       /* machine.c: what ANTIC's DMA sees */

void antic_reset(void);
void antic_write(int reg, uint8_t v);   /* reg 0-15 */
uint8_t antic_read(int reg, int line);
void gtia_write(int reg, uint8_t v);    /* reg 0-31 */
uint8_t gtia_read(int reg);             /* collision registers 0-15 */

/* Start of a scan line: run the display list. Returns the CPU cycles ANTIC
 * steals on this line; *dli = 1 if a display list interrupt is due. */
int  antic_line_start(int line, int *dli);
/* End of a scan line: draw it. out[] gets Atari colours (0-255). */
void antic_line_draw(int line, uint8_t out[SCR_W]);

#endif
