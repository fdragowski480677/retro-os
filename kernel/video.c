#include "video.h"
#include "io.h"
#include "bootinfo.h"

#ifndef HOST_SIM
extern const uint8_t font8x8[128 * 8];      /* generated: build/gen/font.c */
#endif

#ifdef HOST_SIM
#define SIM_W 800
#define SIM_H 600
extern uint8_t sim_framebuffer[SIM_W * SIM_H];
#else
extern const struct bootinfo bootinfo;      /* linker.ld puts it at BOOTINFO_ADDR */
#endif

static uint8_t *fb;
static int pitch, width, height, scale, ox, oy;

static void dac_set(uint8_t index, const uint8_t rgb[3])
{
    outb(0x3C8, index);
    outb(0x3C9, rgb[0] >> 2);
    outb(0x3C9, rgb[1] >> 2);
    outb(0x3C9, rgb[2] >> 2);
}

void video_init(void)
{
#ifdef HOST_SIM
    fb = sim_framebuffer;
    pitch = width = SIM_W;
    height = SIM_H;
#else
    if (bootinfo.fb_addr) {
        fb = (uint8_t *)bootinfo.fb_addr;
        pitch = bootinfo.fb_pitch;
        width = bootinfo.fb_width;
        height = bootinfo.fb_height;
    } else {
        fb = (uint8_t *)0xA0000;
        pitch = width = 320;
        height = 200;
    }
#endif
    scale = (width >= 2 * PF_W && height >= 2 * PF_H) ? 2 : 1;
    ox = (width - PF_W * scale) / 2;
    oy = (height - PF_H * scale) / 2;
    for (int i = 0; i < 128; i++)
        dac_set((uint8_t)i, atari_palette[i]);
}

void video_set_reg(uint8_t index, uint8_t atari_color)
{
    uint32_t flags = irq_save();
    dac_set(index, atari_palette[atari_color >> 1]);
    irq_restore(flags);
}

typedef uint32_t __attribute__((may_alias, aligned(1))) four_pixels;

static void fill_screen_rect(int x, int y, int w, int h, uint8_t c)
{
    uint32_t four = c * 0x01010101u;
    for (int r = 0; r < h; r++) {
        uint8_t *p = fb + (y + r) * pitch + x;
        int i = 0;
        for (; i + 4 <= w; i += 4)
            *(four_pixels *)(p + i) = four;
        for (; i < w; i++)
            p[i] = c;
    }
}

void video_fill_border(void)
{
    int pw = PF_W * scale, ph = PF_H * scale;
    fill_screen_rect(0, 0, width, oy, CR_BK);
    fill_screen_rect(0, oy + ph, width, height - oy - ph, CR_BK);
    fill_screen_rect(0, oy, ox, ph, CR_BK);
    fill_screen_rect(ox + pw, oy, width - ox - pw, ph, CR_BK);
}

void video_span(int x, int y, const uint8_t *px, int n)
{
    if (y < 0 || y >= PF_H || x < 0 || x + n > PF_W)
        return;
    uint8_t *row = fb + (oy + y * scale) * pitch + ox + x * scale;
    if (scale == 1) {
        for (int i = 0; i < n; i++)
            row[i] = px[i];
        return;
    }
    for (int i = 0; i < n; i++)
        row[2 * i] = row[2 * i + 1] = px[i];
    uint8_t *next = row + pitch;
    for (int i = 0; i < 2 * n; i++)
        next[i] = row[i];
}

void video_fill(int x, int y, int w, int h, uint8_t c)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > PF_W) w = PF_W - x;
    if (y + h > PF_H) h = PF_H - y;
    if (w <= 0 || h <= 0)
        return;
    fill_screen_rect(ox + x * scale, oy + y * scale, w * scale, h * scale, c);
}

/* ---- the 6502 machine's picture ------------------------------------------ */

static int m_scale, m_ox, m_oy, m_w, m_h, m_cx, m_cy, m_border = -1;

/* What the screen shows, in Atari pixels: only what changed is drawn again,
 * because the screen is much slower than memory. */
static uint8_t shown[MACH_PIC_H][MACH_PIC_W] __attribute__((aligned(4)));
static uint8_t shown_valid[MACH_PIC_H];

void video_machine_begin(void)
{
    uint32_t flags = irq_save();
    for (int i = 0; i < 256; i++)
        dac_set((uint8_t)i, atari_palette256[i]);
    irq_restore(flags);
    m_scale = (width >= 2 * MACH_PIC_W && height >= 2 * MACH_PIC_H) ? 2 : 1;
    int vw = width / m_scale, vh = height / m_scale;
    m_w = vw < MACH_PIC_W ? vw : MACH_PIC_W;
    m_h = vh < MACH_PIC_H ? vh : MACH_PIC_H;
    m_cx = (MACH_PIC_W - m_w) / 2;
    m_cy = (MACH_PIC_H - m_h) / 2;
    m_ox = (width - m_w * m_scale) / 2;
    m_oy = (height - m_h * m_scale) / 2;
    fill_screen_rect(0, 0, width, height, 0);
    m_border = 0;
    for (int y = 0; y < MACH_PIC_H; y++)
        shown_valid[y] = 0;
}

void video_machine_line(int y, const uint8_t *px)
{
    int at = y - m_cy;
    if (at < 0 || at >= m_h)
        return;
    const four_pixels *now = (const four_pixels *)(px + m_cx);
    four_pixels *old = (four_pixels *)(shown[y] + m_cx);
    int from = 0, to = m_w / 4;
    if (shown_valid[y]) {
        while (from < to && now[from] == old[from])
            from++;
        while (to > from && now[to - 1] == old[to - 1])
            to--;
    }
    shown_valid[y] = 1;
    uint8_t *row = fb + (m_oy + at * m_scale) * pitch + m_ox + from * 4 * m_scale;
    if (m_scale == 1) {
        for (int i = from; i < to; i++, row += 4)
            *(four_pixels *)row = old[i] = now[i];
        return;
    }
    for (int i = from; i < to; i++, row += 8) {
        uint32_t p = old[i] = now[i];
        uint32_t left = (p & 0xFF) * 0x0101 | (p >> 8 & 0xFF) * 0x01010000;
        uint32_t right = (p >> 16 & 0xFF) * 0x0101 | (p >> 24) * 0x01010000;
        four_pixels *a = (four_pixels *)row, *b = (four_pixels *)(row + pitch);
        a[0] = b[0] = left;
        a[1] = b[1] = right;
    }
}

void video_machine_border(uint8_t c)
{
    if (c == m_border)
        return;
    m_border = c;
    int pw = m_w * m_scale, ph = m_h * m_scale;
    fill_screen_rect(0, 0, width, m_oy, c);
    fill_screen_rect(0, m_oy + ph, width, height - m_oy - ph, c);
    fill_screen_rect(0, m_oy, m_ox, ph, c);
    fill_screen_rect(m_ox + pw, m_oy, width - m_ox - pw, ph, c);
}

void video_machine_end(void)
{
    uint32_t flags = irq_save();
    for (int i = 0; i < 128; i++)
        dac_set((uint8_t)i, atari_palette[i]);
    irq_restore(flags);
    m_border = -1;
}

#ifndef HOST_SIM
/* ---- messages that must get through ----------------------------------------
 * Drawn straight into the frame buffer in two colours of their own, without
 * ANTIC (which may be what broke) and without memory that starts out as
 * zeros (it may not be there yet), from what the boot sector found out. */

struct surface {
    uint8_t *p;
    int pitch, w, h;
};

static struct surface boot_surface(void)
{
    struct surface s = { (uint8_t *)0xA0000, 320, 320, 200 };
    if (bootinfo.fb_addr) {
        s.p = (uint8_t *)bootinfo.fb_addr;
        s.pitch = bootinfo.fb_pitch;
        s.w = bootinfo.fb_width;
        s.h = bootinfo.fb_height;
    }
    return s;
}

static uint8_t internal_code(char c)        /* ASCII -> the font's order */
{
    uint8_t b = (uint8_t)c & 0x7F;
    return b < 32 ? b + 64 : b < 96 ? b - 32 : b;
}

static void __attribute__((noreturn)) stop_with(const char *text)
{
    static const uint8_t red[3] = { 160, 24, 24 }, white[3] = { 255, 255, 255 };
    struct surface s = boot_surface();
    dac_set(254, red);
    dac_set(255, white);
    for (int y = 0; y < s.h; y++)
        for (int x = 0; x < s.w; x++)
            s.p[y * s.pitch + x] = 254;
    int k = s.w >= 640 ? 2 : 1, x0 = 16 * k, x = x0, y = 16 * k;
    for (; *text; text++) {
        if (*text == '\n' || x + 8 * k > s.w) {
            x = x0;
            y += 10 * k;
            if (*text == '\n')
                continue;
        }
        const uint8_t *g = &font8x8[internal_code(*text) * 8];
        for (int r = 0; r < 8 * k && y + r < s.h; r++)
            for (int c = 0; c < 8 * k; c++)
                if (g[r / k] & (0x80 >> (c / k)))
                    s.p[(y + r) * s.pitch + x + c] = 255;
        x += 8 * k;
    }
    for (;;)
        __asm__ volatile ("cli; hlt");
}

static char *put_text(char *at, const char *t)
{
    while (*t)
        *at++ = *t++;
    return at;
}

static char *put_num(char *at, uint32_t v)
{
    char d[10];
    int n = 0;
    do d[n++] = (char)('0' + v % 10); while (v /= 10);
    while (n)
        *at++ = d[--n];
    return at;
}

/* entry.S, when the RAM ends below MIN_RAM_MB: say so and stop */
void video_low_memory(void)
{
    char text[160], *p = text;
    uint32_t mb = bootinfo.ext_64k_16m ? 16 + bootinfo.ext_64k_16m / 16
                                       : 1 + bootinfo.ext_kb_1m_16m / 1024;
    p = put_text(p, "NOT ENOUGH MEMORY\n\nRETRO OS NEEDS ");
    p = put_num(p, MIN_RAM_MB);
    p = put_text(p, " MB OF RAM.\nTHIS COMPUTER HAS ");
    p = put_num(p, mb);
    p = put_text(p, " MB.");
    *p = 0;
    stop_with(text);
}

void video_panic(const char *text)
{
    stop_with(text);
}
#endif
