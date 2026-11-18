/*
 * sim.c - run the kernel's screen editor and shell on your PC, without
 * QEMU, and save what the screen looks like as a PNG.
 *
 * The real kernel sources (video.c, editor.c, shell.c, memmap.c, ...) are
 * compiled unchanged with -DHOST_SIM; this file provides the few things
 * they need from the hardware: a framebuffer, the VGA DAC ports (so the
 * screenshot has the real colours), a fake clock, and a keyboard that
 * "types" a script.
 *
 *   build/sim 'SETCOLOR 2,0,0{RET}? 2+2{RET}' shot.png
 *   build/sim @script.txt shot.png
 *
 * Script tokens: {RET} {UP} {DOWN} {LEFT} {RIGHT} {CLR} {BS} {TAB} {ESC}
 * {DEL} {INS} {DELLINE} {INSLINE} {INV} (toggle inverse) {SNAP} (extra
 * screenshot: shot-1.png, shot-2.png, ...). A newline also means RETURN.
 * Next to every .png a .txt with the screen contents is written.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "arch.h"
#include "editor.h"
#include "keyboard.h"
#include "memmap.h"
#include "shell.h"
#include "video.h"

uint8_t sim_framebuffer[SCREEN_W * SCREEN_H];

/* ---- fake hardware ------------------------------------------------------ */

static uint8_t dac[256][3];
static int dac_index, dac_component;

void outb(uint16_t port, uint8_t value)
{
    if (port == 0x3C8) {
        dac_index = value;
        dac_component = 0;
    } else if (port == 0x3C9) {
        dac[dac_index][dac_component] = value & 63;
        if (++dac_component == 3) {
            dac_component = 0;
            dac_index = (dac_index + 1) & 255;
        }
    }
}

uint8_t inb(uint16_t port)
{
    (void)port;
    return 0;
}

static uint32_t fake_ms;
uint32_t timer_ticks(void) { return fake_ms; }
void timer_init(void) {}
void kbd_init(void) {}
void kbd_update_leds(void) {}

void system_reboot(void)
{
    printf("sim: COLD (reboot) requested\n");
    exit(0);
}

/* ---- PNG writer (uncompressed "stored" deflate, no zlib needed) -------- */

static uint32_t crc_table[256];

static uint32_t crc32_update(uint32_t crc, const uint8_t *buf, size_t len)
{
    if (!crc_table[1])
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++)
                c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[n] = c;
        }
    crc = ~crc;
    while (len--)
        crc = crc_table[(crc ^ *buf++) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v;
}

static void write_chunk(FILE *f, const char *type, const uint8_t *data, uint32_t len)
{
    uint8_t hdr[8];
    put_be32(hdr, len);
    memcpy(hdr + 4, type, 4);
    uint32_t crc = crc32_update(0, hdr + 4, 4);
    crc = crc32_update(crc, data, len);
    fwrite(hdr, 1, 8, f);
    if (len)
        fwrite(data, 1, len, f);
    put_be32(hdr, crc);
    fwrite(hdr, 1, 4, f);
}

static void write_png(const char *path, int scale)
{
    const int w = SCREEN_W * scale, h = SCREEN_H * scale;
    const size_t row = 1 + (size_t)w * 3, raw_len = row * h;
    uint8_t *raw = malloc(raw_len);
    for (int y = 0; y < h; y++) {
        uint8_t *r = raw + y * row;
        *r++ = 0;                                   /* filter: none */
        for (int x = 0; x < w; x++) {
            const uint8_t *c = dac[sim_framebuffer[(y / scale) * SCREEN_W + x / scale]];
            for (int i = 0; i < 3; i++)
                *r++ = (uint8_t)(c[i] << 2 | c[i] >> 4);   /* 6-bit -> 8-bit */
        }
    }

    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t *z = malloc(z_len), *q = z;
    *q++ = 0x78; *q++ = 0x01;                       /* zlib header */
    uint32_t a = 1, b = 0;                          /* adler32 */
    for (size_t off = 0; off < raw_len; off += 65535) {
        uint16_t n = (uint16_t)(raw_len - off < 65535 ? raw_len - off : 65535);
        *q++ = off + n >= raw_len;                  /* BFINAL, BTYPE=00 */
        *q++ = n & 0xFF; *q++ = n >> 8;
        *q++ = ~n & 0xFF; *q++ = (~n >> 8) & 0xFF;
        memcpy(q, raw + off, n);
        q += n;
        for (size_t i = 0; i < n; i++) {
            a = (a + raw[off + i]) % 65521;
            b = (b + a) % 65521;
        }
    }
    put_be32(q, b << 16 | a);

    uint8_t ihdr[13];
    put_be32(ihdr, w);
    put_be32(ihdr + 4, h);
    ihdr[8] = 8; ihdr[9] = 2; ihdr[10] = ihdr[11] = ihdr[12] = 0;

    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fwrite("\x89PNG\r\n\x1a\n", 1, 8, f);
    write_chunk(f, "IHDR", ihdr, 13);
    write_chunk(f, "IDAT", z, (uint32_t)z_len);
    write_chunk(f, "IEND", NULL, 0);
    fclose(f);
    free(raw);
    free(z);
    printf("sim: wrote %s\n", path);
}

/* ---- scripted keyboard -------------------------------------------------- */

static const char *script;
static char out_base[512];
static int snap_count;

/* The screen as plain text (inverse video dropped, graphics shown as '?'),
 * handy for automated tests - see host/test.sh. */
static void write_text(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(1);
    }
    for (int r = 0; r < 24; r++) {
        char line[41];
        int n = 0;
        for (int c = 0; c < 40; c++) {
            uint8_t code = vmem[SCREEN_ADDR + r * 40 + c] & 0x7F;   /* internal code */
            int a = code < 64 ? code + 32 : code < 96 ? code - 64 : code;
            line[c] = (a >= 32 && a < 123 && a != 96) ? (char)a : '?';
            if (line[c] != ' ')
                n = c + 1;
        }
        line[n] = 0;
        fprintf(f, "%s\n", line);
    }
    fclose(f);
}

static void snapshot(void)
{
    char path[600];
    if (snap_count == 0)
        snprintf(path, sizeof path, "%s", out_base);
    else
        snprintf(path, sizeof path, "%s-%d", out_base, snap_count);
    snap_count++;
    size_t n = strlen(path);
    snprintf(path + n, sizeof path - n, ".txt");
    write_text(path);
    snprintf(path + n, sizeof path - n, ".png");
    write_png(path, 2);
}

static const struct { const char *name; int key; } tokens[] = {
    { "RET", A_EOL }, { "UP", A_UP }, { "DOWN", A_DOWN }, { "LEFT", A_LEFT },
    { "RIGHT", A_RIGHT }, { "CLR", A_CLEAR }, { "BS", A_BACKSPACE },
    { "TAB", A_TAB }, { "ESC", A_ESC }, { "DEL", A_DEL_CHAR },
    { "INS", A_INS_CHAR }, { "DELLINE", A_DEL_LINE }, { "INSLINE", A_INS_LINE },
    { "INV", -2 }, { "SNAP", -3 },
};

int kbd_getkey(void)
{
    for (;;) {
        fake_ms += 20;
        memmap_vbi();
        if (!*script) {                 /* script done: final screenshot */
            snapshot();
            exit(0);
        }
        int key = (uint8_t)*script++;
        if (key == '\n') {
            key = A_EOL;
        } else if (key == '{') {
            const char *end = strchr(script, '}');
            key = -1;
            for (size_t i = 0; end && i < sizeof tokens / sizeof tokens[0]; i++)
                if ((size_t)(end - script) == strlen(tokens[i].name)
                    && !strncmp(script, tokens[i].name, end - script))
                    key = tokens[i].key;
            if (key == -1) {
                fprintf(stderr, "sim: unknown token near '{%.10s'\n", script);
                exit(1);
            }
            script = end + 1;
            if (key == -2) { vmem[INVFLG] ^= 0x80; continue; }
            if (key == -3) { snapshot(); continue; }
            return key;
        } else if (key < A_ESC || (key >= 32 && key < A_CLEAR)) {
            key |= vmem[INVFLG] & 0x80; /* same rule as keyboard.c */
        }
        memmap_key_pressed();
        return key;
    }
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = calloc(1, (size_t)n + 1);
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) {
        perror(path);
        exit(1);
    }
    fclose(f);
    return buf;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: %s 'KEYS{RET}...' | @script.txt  out.png\n", argv[0]);
        return 1;
    }
    script = argv[1][0] == '@' ? read_file(argv[1] + 1) : argv[1];
    snprintf(out_base, sizeof out_base, "%s", argv[2]);
    size_t n = strlen(out_base);
    if (n > 4 && !strcmp(out_base + n - 4, ".png"))
        out_base[n - 4] = 0;

    /* same start-up order as kmain() */
    memmap_init();
    video_init();
    memmap_apply_colors();
    e_init();
    shell_run();
}
