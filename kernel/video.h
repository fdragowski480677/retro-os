/* video.h - VGA mode 13h (320x200, 256 colours) used as an Atari-style
 * 40x24 text screen. Rows 0-3 and 196-199 are the border. */
#ifndef VIDEO_H
#define VIDEO_H
#include <stdint.h>

#define SCREEN_W   320
#define SCREEN_H   200
#define TEXT_COLS  40
#define TEXT_ROWS  24
#define PF_TOP     4            /* first pixel row of the 320x192 playfield */

/* VGA DAC entries 0..127 hold the whole Atari palette (for future graphics
 * modes). Entries 128..130 act like the Atari's GTIA colour registers: the
 * screen pixels hold these numbers, so changing a colour is just a DAC
 * write - no redraw - exactly like poking a colour register. */
#define CR_BG      128          /* COLPF2: text background                    */
#define CR_FG      129          /* text: hue of COLPF2 + luminance of COLPF1  */
#define CR_BORDER  130          /* COLBK:  border                             */

extern const uint8_t font8x8[128 * 8];        /* generated: build/gen/font.c    */
extern const uint8_t atari_palette[128][3];   /* generated: build/gen/palette.c */

void video_init(void);
void video_set_colors(uint8_t color1, uint8_t color2, uint8_t color4);
void video_draw_char(int col, int row, uint8_t internal_code, int inverse);
void video_clear_border(void);

#endif
