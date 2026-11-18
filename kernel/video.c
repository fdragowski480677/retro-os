#include "video.h"
#include "io.h"

#ifdef HOST_SIM
extern uint8_t sim_framebuffer[SCREEN_W * SCREEN_H];
static uint8_t *const fb = sim_framebuffer;
#else
static uint8_t *const fb = (uint8_t *)0xA0000;   /* mode 13h framebuffer */
#endif

/* The VGA DAC: write an index to port 0x3C8, then R, G, B (6 bits each)
 * to port 0x3C9. */
static void dac_set(uint8_t index, const uint8_t rgb[3])
{
    outb(0x3C8, index);
    outb(0x3C9, rgb[0] >> 2);
    outb(0x3C9, rgb[1] >> 2);
    outb(0x3C9, rgb[2] >> 2);
}

/* Atari colour byte HHHHLLL0 -> palette entry hue*8 + lum/2. */
static void dac_set_atari(uint8_t index, uint8_t atari_color)
{
    dac_set(index, atari_palette[atari_color >> 1]);
}

void video_init(void)
{
    for (int i = 0; i < 128; i++)
        dac_set(i, atari_palette[i]);
    for (int i = 0; i < SCREEN_W * SCREEN_H; i++)
        fb[i] = CR_BG;
    video_clear_border();
}

/* Like GTIA in ANTIC mode 2 (GRAPHICS 0): the text takes its hue from the
 * background and only its luminance from COLOR1. */
void video_set_colors(uint8_t color1, uint8_t color2, uint8_t color4)
{
    uint32_t flags = irq_save();
    dac_set_atari(CR_BG, color2);
    dac_set_atari(CR_FG, (uint8_t)((color2 & 0xF0) | (color1 & 0x0E)));
    dac_set_atari(CR_BORDER, color4);
    irq_restore(flags);
}

void video_clear_border(void)
{
    for (int i = 0; i < PF_TOP * SCREEN_W; i++)
        fb[i] = CR_BORDER;
    for (int i = (PF_TOP + TEXT_ROWS * 8) * SCREEN_W; i < SCREEN_W * SCREEN_H; i++)
        fb[i] = CR_BORDER;
}

/* Draw one character cell. Bit 7 of the code means inverse video, just
 * like on the Atari; `inverse` flips it again (used for the cursor). */
void video_draw_char(int col, int row, uint8_t code, int inverse)
{
    const uint8_t *glyph = &font8x8[(code & 0x7F) * 8];
    uint8_t *p = fb + (PF_TOP + row * 8) * SCREEN_W + col * 8;
    uint8_t flip = ((code & 0x80) ? 0xFF : 0) ^ (inverse ? 0xFF : 0);

    for (int y = 0; y < 8; y++, p += SCREEN_W) {
        uint8_t bits = glyph[y] ^ flip;
        for (int x = 0; x < 8; x++)
            p[x] = (bits & (0x80 >> x)) ? CR_FG : CR_BG;
    }
}
