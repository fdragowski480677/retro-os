/*
 * sim.c - run RETRO OS (the OS layer and Atari BASIC) as a Linux program
 * and save what the screen shows, without QEMU.
 *
 * The kernel sources are compiled unchanged with -DHOST_SIM; this file
 * supplies the hardware: an 800x600 framebuffer, the VGA palette ports (so
 * screenshots have the real colours), a clock, and a keyboard that types
 * a script. Next to every .png a .txt with the text screen is written.
 *
 *   build/sim '? FRE(0){RET}' shot.png
 *   build/sim @script.txt shot.png
 *
 * Script: characters are typed as Atari keys (a newline = RETURN), plus
 *   {RET} {UP} {DOWN} {LEFT} {RIGHT} {CLR} {BS} {DEL} {INS} {DELLINE}
 *   {INSLINE} {TAB} {ESC} {INV} {CAPS} {CTRL-x}       keys
 *   {BREAK} {RESET} {COLD} {START} {SELECT} {OPTION} {HELP}
 *   {WAIT n}   let n frames (1/50 s) pass, e.g. while a program runs
 *   {SNAP}     extra screenshot: shot-1.png, shot-2.png, ...
 *   {STICK n}  joystick 0 as STICK(0) reads it: 15 centre, 14 up, 13 down,
 *              11 left, 7 right (combinations allowed)
 *   {TRIG n}   fire button: 1 pressed, 0 released
 *
 * $RETRO_WAV names a .wav file to record the sound to.
 * $RETRO_PACK names a disk pack (tools/mkpack.py) for D1:. While a 6502
 * program runs, the script goes on frame by frame; it should end with a
 * {WAIT n} to let the program run before the final screenshot.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "arch.h"
#include "atari.h"
#include "basic.h"
#include "cio.h"
#include "display.h"
#include "keyboard.h"
#include "machine.h"
#include "memmap.h"
#include "pack.h"
#include "pokeysnd.h"
#include "sound.h"
#include "antic.h"
#include "video.h"

#define W 800
#define H 600
uint8_t sim_framebuffer[W * H];

void sim_kbd_init(void);
void sim_set_consol(int bits);
void sim_set_stick(int bits, int trig);
void sim_request_reset(int how);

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
static unsigned long statements;

uint32_t timer_ticks(void) { return fake_ms; }
uint32_t timer_us(void) { return fake_ms * 1000u; }
void kbd_update_leds(void) {}

/* ---- sound: 1/50 s of samples per frame, into $RETRO_WAV ----------------- */

static FILE *wav;
static uint32_t wav_bytes;

static void wav_header(void)
{
    uint8_t h[44] = "RIFF....WAVEfmt ";
    const uint32_t fields[][3] = {          /* offset, value, bytes */
        { 4, 36 + wav_bytes, 4 }, { 16, 16, 4 }, { 20, 1, 2 }, { 22, 1, 2 },
        { 24, POKEYSND_RATE, 4 }, { 28, POKEYSND_RATE, 4 }, { 32, 1, 2 },
        { 34, 8, 2 }, { 40, wav_bytes, 4 },
    };
    memcpy(h + 36, "data", 4);
    for (size_t i = 0; i < sizeof fields / sizeof fields[0]; i++)
        for (uint32_t b = 0; b < fields[i][2]; b++)
            h[fields[i][0] + b] = (uint8_t)(fields[i][1] >> (8 * b));
    rewind(wav);
    fwrite(h, 1, sizeof h, wav);
}

static void wav_close(void)
{
    wav_header();
    fclose(wav);
}

static void wav_open(void)
{
    const char *path = getenv("RETRO_WAV");
    if (!path)
        return;
    wav = fopen(path, "wb");
    if (!wav) {
        perror(path);
        exit(1);
    }
    wav_header();
    sound_use_pcm();
    atexit(wav_close);
}

static void wav_frame(void)
{
    uint8_t buf[POKEYSND_RATE / 50];
    if (!wav)
        return;
    sound_pull(buf, sizeof buf);
    wav_bytes += (uint32_t)fwrite(buf, 1, sizeof buf, wav);
}

static void frame(void)                     /* one vertical blank */
{
    fake_ms += 20;
    wav_frame();
    memmap_vbi();
    memmap_service();
}

/* ---- screenshots ---------------------------------------------------------- */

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

static void write_png(const char *path)
{
    const size_t row = 1 + (size_t)W * 3, raw_len = row * H;
    uint8_t *raw = malloc(raw_len);
    for (int y = 0; y < H; y++) {
        uint8_t *r = raw + y * row;
        *r++ = 0;
        for (int x = 0; x < W; x++) {
            const uint8_t *c = dac[sim_framebuffer[y * W + x]];
            for (int i = 0; i < 3; i++)
                *r++ = (uint8_t)(c[i] << 2 | c[i] >> 4);
        }
    }
    size_t blocks = (raw_len + 65534) / 65535, z_len = 2 + raw_len + blocks * 5 + 4;
    uint8_t *z = malloc(z_len), *q = z;
    *q++ = 0x78;
    *q++ = 0x01;
    uint32_t a = 1, b = 0;
    for (size_t off = 0; off < raw_len; off += 65535) {
        uint16_t n = (uint16_t)(raw_len - off < 65535 ? raw_len - off : 65535);
        *q++ = off + n >= raw_len;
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
    put_be32(ihdr, W);
    put_be32(ihdr + 4, H);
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
}

static char ascii_of(uint8_t code)
{
    code &= 0x7F;
    int ch = code < 64 ? code + 32 : code < 96 ? code - 64 : code;
    return (ch >= 32 && ch < 123 && ch != 96) ? (char)ch : '?';
}

/* While a 6502 program runs: follow its display list and print every
 * ANTIC mode 2 line (text) found on it. */
static void write_text_machine(FILE *f)
{
    uint16_t dl = peekw(0x0230), msc = 0;
    int lines = 0, rows = 0;
    for (int n = 0; n < 300 && lines < 240; n++) {
        uint8_t ir = antic_mem(dl++);
        int mode = ir & 15;
        if (mode == 0) { lines += ((ir >> 4) & 7) + 1; continue; }
        if (mode == 1) {
            uint16_t to = (uint16_t)(antic_mem(dl) | antic_mem((uint16_t)(dl + 1)) << 8);
            if (ir & 0x40)
                break;
            dl = to;
            continue;
        }
        if (ir & 0x40) {
            msc = (uint16_t)(antic_mem(dl) | antic_mem((uint16_t)(dl + 1)) << 8);
            dl += 2;
        }
        static const int bytes[16] = { 0, 0, 40, 40, 40, 40, 20, 20, 10, 10, 20, 20, 20, 40, 40, 40 };
        static const int height[16] = { 0, 0, 8, 10, 8, 16, 8, 16, 8, 4, 4, 2, 1, 2, 1, 1 };
        if (mode == 2 || mode == 3) {
            char line[41];
            int len = 0;
            for (int c = 0; c < 40; c++) {
                line[c] = ascii_of(antic_mem((uint16_t)(msc + c)));
                if (line[c] != ' ')
                    len = c + 1;
            }
            line[len] = 0;
            fprintf(f, "%s\n", line);
            rows++;
        }
        msc = (uint16_t)(msc + bytes[mode]);
        lines += height[mode];
    }
    if (!rows)
        fprintf(f, "(no text lines on the display list)\n");
}

/* The text screen as plain ASCII (inverse video dropped, graphics '?'). */
static void write_text(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) {
        perror(path);
        exit(1);
    }
    if (machine_active) {
        write_text_machine(f);
        fclose(f);
        return;
    }
    uint16_t base = peekw(display_split() ? (vmem[SWPFLG] ? SAVMSC : TXTMSC) : SAVMSC);
    int rows = display_mode() == 0 ? 24 : display_split() ? 4 : 0;
    if (!rows)
        fprintf(f, "(GRAPHICS %d, no text window)\n", display_mode());
    for (int r = 0; r < rows; r++) {
        char line[41];
        int n = 0;
        for (int c = 0; c < 40; c++) {
            uint8_t code = vmem[(uint16_t)(base + r * 40 + c)] & 0x7F;
            int ch = code < 64 ? code + 32 : code < 96 ? code - 64 : code;
            line[c] = (ch >= 32 && ch < 123 && ch != 96) ? (char)ch : '?';
            if (line[c] != ' ')
                n = c + 1;
        }
        line[n] = 0;
        fprintf(f, "%s\n", line);
    }
    fclose(f);
}

static char out_base[512];
static int snap_count;

static void snapshot(void)
{
    char path[600];
    memmap_service();
    if (snap_count == 0)
        snprintf(path, sizeof path, "%s", out_base);
    else
        snprintf(path, sizeof path, "%s-%d", out_base, snap_count);
    snap_count++;
    size_t n = strlen(path);
    snprintf(path + n, sizeof path - n, ".txt");
    write_text(path);
    snprintf(path + n, sizeof path - n, ".png");
    write_png(path);
    printf("sim: wrote %s\n", path);
}

/* ---- the scripted keyboard ---------------------------------------------- */

static const char *script;
static int wait_frames, consol_frames;
static int stick = 15, trig;

static const struct { const char *name; int code; } keys[] = {
    { "RET", 12 }, { "UP", 14 | 0x80 }, { "DOWN", 15 | 0x80 },
    { "LEFT", 6 | 0x80 }, { "RIGHT", 7 | 0x80 }, { "CLR", 54 | 0x40 },
    { "BS", 52 }, { "DEL", 52 | 0x80 }, { "INS", 55 | 0x80 },
    { "DELLINE", 52 | 0x40 }, { "INSLINE", 55 | 0x40 }, { "TAB", 44 },
    { "ESC", 28 }, { "INV", 39 }, { "CAPS", 60 },
};

static void finish(void)
{
    snapshot();
    exit(0);
}

/* Handle the next script item. Returns 1 if a key was typed. */
static int next_event(void)
{
    if (!*script)
        finish();
    int c = (uint8_t)*script++;
    if (c == '\n') {
        kbd_press(12);
        return 1;
    }
    if (c != '{') {
        int code = kbd_code_for_char((uint8_t)c);
        if (code >= 0)
            kbd_press(code);
        return 1;
    }
    const char *end = strchr(script, '}');
    if (!end) {
        fprintf(stderr, "sim: missing } in script\n");
        exit(1);
    }
    char tok[32];
    size_t n = (size_t)(end - script) < sizeof tok - 1 ? (size_t)(end - script) : sizeof tok - 1;
    memcpy(tok, script, n);
    tok[n] = 0;
    script = end + 1;
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(tok, keys[i].name)) {
            kbd_press(keys[i].code);
            return 1;
        }
    if (!strncmp(tok, "CTRL-", 5) && tok[5]) {
        int code = kbd_code_for_char((uint8_t)(tok[5] | 0x20));
        if (code < 0)
            code = kbd_code_for_char((uint8_t)tok[5]);
        kbd_press((code & 0x3F) | 0x80);
        return 1;
    }
    if (!strncmp(tok, "WAIT ", 5)) { wait_frames = atoi(tok + 5); return 0; }
    if (!strcmp(tok, "SNAP"))   { snapshot(); return 0; }
    if (!strcmp(tok, "BREAK"))  { kbd_break(); return 0; }
    if (!strcmp(tok, "RESET") || !strcmp(tok, "COLD")) {
        int how = tok[0] == 'R' ? 1 : 2;
        if (machine_active) {               /* the machine handles its RESET key */
            sim_request_reset(how);
            return 0;
        }
        os_reset(how);
    }
    if (!strcmp(tok, "HELP")) {
        if (machine_active)
            kbd_press(17);
        else
            vmem[HELPFG] = 17;
        return 0;
    }
    if (!strncmp(tok, "STICK ", 6)) { stick = atoi(tok + 6) & 15; sim_set_stick(15 & ~stick, trig); return 0; }
    if (!strncmp(tok, "TRIG ", 5))  { trig = atoi(tok + 5) != 0; sim_set_stick(15 & ~stick, trig); return 0; }
    if (!strcmp(tok, "START"))  { sim_set_consol(1); consol_frames = 2; return 0; }
    if (!strcmp(tok, "SELECT")) { sim_set_consol(2); consol_frames = 2; return 0; }
    if (!strcmp(tok, "OPTION")) { sim_set_consol(4); consol_frames = 2; return 0; }
    fprintf(stderr, "sim: unknown token {%s}\n", tok);
    exit(1);
}

static int timers_running(void)
{
    if (consol_frames && --consol_frames == 0)
        sim_set_consol(0);
    if (wait_frames > 0) {
        wait_frames--;
        return 1;
    }
    return consol_frames > 0;
}

/* A 6502 program runs: one frame of the script. */
void sim_machine_frame(void)
{
    static unsigned long frames;
    fake_ms += 20;
    wav_frame();
    if (++frames > 500000UL) {
        fprintf(stderr, "sim: 6502 program still running after 500000 frames\n");
        finish();
    }
    if (timers_running() || machine_key_pending())
        return;
    next_event();
}

/* The OS is waiting (for a key, a console button, a delay...). */
void kbd_idle(void)
{
    if (machine_active) {
        machine_idle();
        return;
    }
    frame();
    if (timers_running())
        return;
    next_event();
}

void delay_ms(uint32_t ms)
{
    for (; ms >= 20; ms -= 20) {
        if (machine_active)
            machine_idle();
        else
            frame();
    }
}

static jmp_buf restart;

void os_reset(int how)
{
    longjmp(restart, how == 1 ? 1 : 2);
}

/* Called before every BASIC statement: time passes (about 1000
 * statements a second, roughly a real 65XE), and keys typed "during" a
 * program arrive as on the real machine. */
void os_check_reset(void)
{
    if (++statements % 20)
        return;
    frame();
    if (statements > 20000000UL) {
        fprintf(stderr, "sim: program still running after 20 million statements\n");
        finish();
    }
    if (timers_running())
        return;
    if (vmem[CH] == 0xFF && vmem[BRKKEY] && *script)
        next_event();                       /* at the end of the script, let it run */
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

    wav_open();
    sim_kbd_init();
    pack_init();
    video_init();
    int how = setjmp(restart);              /* like kmain(): power on / RESET */
    if (how == 1)
        memmap_warm();
    else
        memmap_cold();
    cio_reset();
    if (how == 1)
        basic_warm();
    else
        basic_cold();
}
