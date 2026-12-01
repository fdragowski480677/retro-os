/* antic.h - ANTIC: the display list, all DMA, the vertical and display
 * list interrupts, WSYNC, and the position of the beam.
 *
 * machine.c calls antic_cycle() in every cycle in which ANTIC has
 * something to do (antic_next says when that is). It returns 1 if ANTIC
 * takes the bus, and then the CPU has to wait. */
#ifndef ANTIC_H
#define ANTIC_H
#include <stdint.h>

#define LINE_CYCLES 114
#define VBL_LINE    248

extern uint32_t antic_next;             /* mach_clock of its next busy cycle */
extern uint32_t antic_line_clock;       /* ... of cycle 0 of this scan line */
extern int antic_line;                  /* scan line, 0-311 (0-261 for NTSC) */
extern int antic_rdy_low;               /* WSYNC holds the CPU's reads back */
extern int antic_frames;                /* counts frames: up by one at line 248 */

void antic_reset(void);
int  antic_cycle(void);
void antic_write(int reg, uint8_t v);   /* reg 0-15 */
uint8_t antic_read(int reg);

uint8_t antic_mem(uint16_t addr);       /* machine.c: what ANTIC's DMA sees */

/* The playfield of the scan line the beam is on, for GTIA: one code per
 * colour clock, from 8 clocks before the line starts. In the hi-res modes
 * (2, 3, F) a code is two pixels, one bit each; in the others it is 0 for
 * the background, 1-3 for PF0-PF2, 7 for PF3. */
extern struct playfield {
    uint8_t visible;                    /* lines 8-247 */
    uint8_t unblanked;                  /* a blank line that ANTIC fails to blank */
    uint8_t hires;
    uint8_t scrolled;                   /* HSCROL bit 0 delays the picture */
    uint8_t code[8 + 228 + 36] __attribute__((aligned(4)));
} playfield;

#endif
