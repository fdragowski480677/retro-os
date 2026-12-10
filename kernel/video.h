/* video.h - the physical screen.
 *
 * GTIA hands over a finished picture, one line at a time: 384 x 240 Atari
 * pixels (colour clocks 32-223, lines 8-247) in all 256 Atari colours; the
 * pixels are Atari colour bytes and the palette is set to match. With VESA
 * 800x600 each Atari pixel becomes 2x2 screen pixels and the border colour
 * fills the rest of the screen, like the overscan area of a TV. With plain
 * VGA 320x200 the middle of the picture is shown.
 */
#ifndef VIDEO_H
#define VIDEO_H
#include <stdint.h>

#define MACH_PIC_W 384
#define MACH_PIC_H 240

extern const uint8_t atari_palette256[256][3];  /* generated: build/gen/palette.c */

void video_init(void);
void video_machine_line(int y, const uint8_t *px);         /* MACH_PIC_W pixels */
void video_machine_border(uint8_t color);                  /* outside the picture */
/* The part of the picture the screen shows, in picture pixels (all of it
 * unless the screen is smaller), and a copy of what it shows now (lines not
 * drawn yet are black), for the menu to draw over. */
void video_machine_visible(int *x, int *y, int *w, int *h);
void video_machine_save(uint8_t dst[MACH_PIC_H][MACH_PIC_W]);

/* Fatal: white text on red, straight into the frame buffer; never returns.
 * video_low_memory() is entry.S's, before memory is cleared. */
void video_panic(const char *text) __attribute__((noreturn));
void video_low_memory(void) __attribute__((noreturn));

#endif
