/* video.h - the physical screen.
 *
 * Everything is drawn in Atari coordinates: the playfield is 320 x 192
 * "hi-res" pixels (one GRAPHICS 8 pixel). With VESA 800x600 each Atari
 * pixel becomes 2x2 screen pixels and the border colour fills the rest of
 * the screen, like the overscan area of a TV. With plain VGA 320x200 the
 * picture is 1:1 with a 4-line border.
 *
 * Pixels are 8-bit palette indices. Indices 0-127 hold the 128 Atari
 * colours; 128-137 act as GTIA colour registers, so changing a colour
 * register is one palette write and no redraw - exactly like the Atari.
 */
#ifndef VIDEO_H
#define VIDEO_H
#include <stdint.h>

#define PF_W 320
#define PF_H 192

#define CR_PF0   128    /* COLPF0 (shadow 708) */
#define CR_PF1   129    /* COLPF1 (709) */
#define CR_PF2   130    /* COLPF2 (710) */
#define CR_PF3   131    /* COLPF3 (711) */
#define CR_BK    132    /* COLBK  (712), also the border */
#define CR_HIFG  133    /* hi-res foreground: hue of COLPF2, luminance of COLPF1 */
#define CR_PM0   134    /* COLPM0-3 (704-707), 134..137 */

extern const uint8_t atari_palette[128][3];   /* generated: build/gen/palette.c */
extern const uint8_t atari_palette256[256][3];

void video_init(void);
void video_set_reg(uint8_t index, uint8_t atari_color);
void video_fill_border(void);                 /* everything outside the playfield */
void video_span(int x, int y, const uint8_t *px, int n);   /* n pixels at (x,y) */
void video_fill(int x, int y, int w, int h, uint8_t c);    /* playfield rectangle */

/* While a 6502 program runs the picture is 384 x 240 Atari pixels (a
 * wide playfield plus overscan) in all 256 Atari colours; pixels are
 * Atari colour bytes. With VGA 320x200 the middle of it is shown. */
#define MACH_PIC_W 384
#define MACH_PIC_H 240
void video_machine_begin(void);
void video_machine_line(int y, const uint8_t *px);         /* MACH_PIC_W pixels */
void video_machine_border(uint8_t color);                  /* outside the picture */
void video_machine_end(void);                              /* back to BASIC's colours */

/* Fatal: white text on red, straight into the frame buffer; never returns.
 * video_low_memory() is entry.S's, before memory is cleared. */
void video_panic(const char *text) __attribute__((noreturn));
void video_low_memory(void) __attribute__((noreturn));

#endif
