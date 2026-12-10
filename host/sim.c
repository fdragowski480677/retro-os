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
 *   {F12}      open the menu (or close it); {PGUP} {PGDN} {HOME} {END} are menu keys
 *              (in the menu {UP} {DOWN} {LEFT} {RIGHT} {RET} {ESC} and letters work too)
 *   {COLD OPTION}  switch off and on with OPTION held (BASIC stays off)
 *   {COLD START}   ... with START held (boots the tape in the recorder; with BASIC
 *                  in, BASIC starts after it, so a boot tape wants {COLD START+OPTION})
 *   {SHIFT-x}      the letter x typed with SHIFT held (SHIFT+letter in the disk menu)
 *   {WAIT n}   let n frames (1/50 s) pass, e.g. while a program runs
 *   {SNAP}     extra screenshot: shot-1.png, shot-2.png, ...
 *   {STICK n}  joystick 0 as STICK(0) reads it: 15 centre, 14 up, 13 down,
 *              11 left, 7 right (combinations allowed)
 *   {TRIG n}   fire button: 1 pressed, 0 released
 *
 * $RETRO_WAV names a .wav file to record the sound to.
 * $RETRO_PACK_SAVE=1 lets files saved on D1: (the pack) be written back into
 * the $RETRO_PACK file, as the kernel writes them to the boot disk.
 * $RETRO_CAS=file puts a .CAS tape in the cassette recorder; {COLD START} boots it.
 * $RETRO_D1 ... $RETRO_D4 put a disk image (ATR or XFD file) in a drive, or
 * "blank", "blank:ed", "blank:dd", "blank:512" an empty one; the image is
 * kept in memory, and $RETRO_Dn_SAVE=file writes it (as an ATR or XFD) when
 * the simulator ends.
 * $RETRO_PACK names a disk pack (tools/mkpack.py) for D1:. The machine runs
 * for ever and the script goes on frame by frame: a key is typed when the
 * last one has been taken. The simulator stops one frame after the script
 * ends and BASIC (or the program) waits for a key, or right after a final
 * {WAIT n}, which lets a program run before the last screenshot.
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "arch.h"
#include "atari.h"
#include "basic.h"
#include "keyboard.h"
#include "machine.h"
#include "menu.h"
#include "memmap.h"
#include "blk.h"
#include "pack.h"
#include "sio.h"
#include "tape.h"
#include "pokeysnd.h"
#include "sound.h"
#include "audio.h"
#include "antic.h"
#include "video.h"

#define W 800
#define H 600
uint8_t sim_framebuffer[W * H];

void sim_kbd_init(void);
void sim_set_consol(int bits);
void sim_set_stick(int bits, int trig);
void sim_request_reset(int how);
void sim_request_menu(void);
void sim_menu_key(int mk);
int  sim_menu_open(void);
void sim_set_shift(int on);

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

/* what audio.c does on a PC: the menu's volume and mute, applied to the recording */
static int sim_volume = 10, sim_paused;
const char *audio_name(void) { return "SIMULATED CARD"; }
void audio_set_volume(int level) { sim_volume = level < 0 ? 0 : level > 10 ? 10 : level; }
int  audio_get_volume(void) { return sim_volume; }
void audio_set_paused(int on) { sim_paused = on; }

static void wav_frame(void)
{
    uint8_t buf[POKEYSND_RATE / 50];
    if (!wav)
        return;
    if (sim_paused) {
        memset(buf, 128, sizeof buf);
    } else {
        sound_pull(buf, sizeof buf);
        int gain = sim_volume * sim_volume * 256 / 100;
        for (unsigned i = 0; i < sizeof buf; i++)
            buf[i] = (uint8_t)(128 + ((buf[i] - 128) * gain >> 8));
    }
    wav_bytes += (uint32_t)fwrite(buf, 1, sizeof buf, wav);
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

/* Follow the display list and print every ANTIC mode 2 line (text) on it. */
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
    char row[41];
    if (menu_text(0, row)) {                /* the F12 menu is open: its text, not the machine's */
        for (int r = 0; menu_text(r, row); r++)
            fprintf(f, "%s\n", row);
    } else
        write_text_machine(f);
    fclose(f);
}

static char out_base[512];
static int snap_count;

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
    write_png(path);
    printf("sim: wrote %s\n", path);
}

/* ---- the scripted keyboard ---------------------------------------------- */

static const char *script;
static int wait_frames, consol_frames, shift_frames, last_was_wait;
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

/* Handle the next script item. A key is typed only if may_type. */
static void next_event(int may_type)
{
    const char *start = script;
    last_was_wait = 0;
    if (!*script)
        return;
    int c = (uint8_t)*script++;
    if (c != '{') {
        if (!may_type) {
            script = start;
            return;
        }
        int code = c == '\n' ? 12 : kbd_code_for_char((uint8_t)c);
        if (code >= 0)
            kbd_press(code);
        return;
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
    int is_key = !strncmp(tok, "CTRL-", 5) || !strncmp(tok, "SHIFT-", 6);
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(tok, keys[i].name))
            is_key = 1;
    if (is_key && !may_type) {
        script = start;
        return;
    }
    for (size_t i = 0; i < sizeof keys / sizeof keys[0]; i++)
        if (!strcmp(tok, keys[i].name)) {
            kbd_press(keys[i].code);
            return;
        }
    if (!strncmp(tok, "CTRL-", 5) && tok[5]) {
        int code = kbd_code_for_char((uint8_t)(tok[5] | 0x20));
        if (code < 0)
            code = kbd_code_for_char((uint8_t)tok[5]);
        kbd_press((code & 0x3F) | 0x80);
        return;
    }
    if (!strncmp(tok, "WAIT ", 5)) { wait_frames = atoi(tok + 5); last_was_wait = 1; return; }
    if (!strcmp(tok, "SNAP"))   { snapshot(); return; }
    if (!strcmp(tok, "BREAK"))  { kbd_break(); return; }
    if (!strcmp(tok, "F12")) {              /* opens the menu, or closes it */
        if (sim_menu_open())
            sim_menu_key(MK_CLOSE);
        else
            sim_request_menu();
        return;
    }
    if (!strcmp(tok, "PGUP") || !strcmp(tok, "PGDN") || !strcmp(tok, "HOME") || !strcmp(tok, "END")) {
        sim_menu_key(tok[0] == 'P' ? (tok[2] == 'U' ? MK_PGUP : MK_PGDN) : tok[0] == 'H' ? MK_HOME : MK_END);
        return;
    }
    if (!strcmp(tok, "RESET") || !strcmp(tok, "COLD")) {
        sim_request_reset(tok[0] == 'R' ? 1 : 2);
        return;
    }
    if (!strcmp(tok, "COLD START") || !strcmp(tok, "COLD START+OPTION")) {   /* START held down: boot from tape */
        sim_set_consol(tok[10] ? 5 : 1);
        consol_frames = 3;
        sim_request_reset(2);
        return;
    }
    if (!strcmp(tok, "COLD OPTION")) {      /* switched on with OPTION held down */
        sim_set_consol(4);
        consol_frames = 3;
        sim_request_reset(2);
        return;
    }
    if (!strncmp(tok, "SHIFT-", 6) && tok[6]) {   /* a letter typed with SHIFT held */
        sim_set_shift(1);
        shift_frames = 3;
        kbd_press(kbd_code_for_char((uint8_t)(tok[6] | 0x20)));
        return;
    }
    if (!strcmp(tok, "HELP")) {
        kbd_press(17);
        return;
    }
    if (!strncmp(tok, "STICK ", 6)) { stick = atoi(tok + 6) & 15; sim_set_stick(15 & ~stick, trig); return; }
    if (!strncmp(tok, "TRIG ", 5))  { trig = atoi(tok + 5) != 0; sim_set_stick(15 & ~stick, trig); return; }
    if (!strcmp(tok, "START"))  { sim_set_consol(1); consol_frames = 2; return; }
    if (!strcmp(tok, "SELECT")) { sim_set_consol(2); consol_frames = 2; return; }
    if (!strcmp(tok, "OPTION")) { sim_set_consol(4); consol_frames = 2; return; }
    fprintf(stderr, "sim: unknown token {%s}\n", tok);
    exit(1);
}

static int timers_running(void)
{
    if (consol_frames && --consol_frames == 0)
        sim_set_consol(0);
    if (shift_frames && --shift_frames == 0)
        sim_set_shift(0);
    if (wait_frames > 0) {
        wait_frames--;
        return 1;
    }
    return consol_frames > 0;
}

/* The machine has drawn a frame: one frame of the script. */
void sim_machine_frame(void)
{
    static unsigned long frames;
    static int stuck, end_frames, settled;
    fake_ms += 20;
    wav_frame();
    if (++frames > 500000UL) {
        fprintf(stderr, "sim: still running after 500000 frames\n");
        finish();
    }
    if (timers_running() || machine_key_pending())
        return;
    /* a key waits in CH until the program takes it: don't overwrite it
     * (unless the program never will) */
    if (!*script && (last_was_wait || kbd_blocked() || ++end_frames > 100000)) {
        if (settled++)                      /* nothing more to type, and nothing going on: */
            finish();                       /* one more frame, so the picture is complete */
        return;
    }
    settled = 0;
    stuck = vmem[CH] == 0xFF ? 0 : stuck + 1;
    next_event(!stuck || stuck > 200 || sim_menu_open());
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

/* ---- the disk: the pack file, if it may be written ------------------------------ */

static uint32_t allow_first, allow_count;

int blk_ready(void)
{
    const char *save = getenv("RETRO_PACK_SAVE");
    return save && *save == '1' && getenv("RETRO_PACK");
}

int blk_read(uint32_t lba, void *buf, unsigned sectors)
{
    FILE *f = blk_ready() ? fopen(getenv("RETRO_PACK"), "rb") : 0;
    int ok = f && !fseek(f, (long)lba * 512, SEEK_SET) && fread(buf, 512, sectors, f) == sectors;
    if (f)
        fclose(f);
    return ok;
}

int blk_write(uint32_t lba, const void *buf, unsigned sectors)
{
    if (!blk_ready() || lba < allow_first || lba + sectors > allow_first + allow_count)
        return 0;
    FILE *f = fopen(getenv("RETRO_PACK"), "r+b");
    int ok = f && !fseek(f, (long)lba * 512, SEEK_SET) && fwrite(buf, 512, sectors, f) == sectors;
    if (f)
        fclose(f);
    return ok;
}

void blk_allow(uint32_t first, uint32_t count)
{
    allow_first = first;
    allow_count = count;
}

/* ---- disk drives --------------------------------------------------------- */

static void save_disks(void)
{
    for (int u = 1; u <= 4; u++) {
        char name[32];
        snprintf(name, sizeof name, "RETRO_D%d_SAVE", u);
        const char *path = getenv(name);
        uint32_t len;
        const uint8_t *img = path ? disk_file(u, &len) : 0;
        FILE *f = img ? fopen(path, "wb") : 0;
        if (f) {
            fwrite(img, 1, len, f);
            fclose(f);
        }
    }
}

static void disks_init(void)
{
    for (int u = 1; u <= 4; u++) {
        char name[32];
        snprintf(name, sizeof name, "RETRO_D%d", u);
        const char *spec = getenv(name);
        if (!spec || !*spec)
            continue;
        int ok;
        if (!strncmp(spec, "blank", 5)) {
            int ed = !strcmp(spec + 5, ":ed"), dd = !strcmp(spec + 5, ":dd"), big = !strcmp(spec + 5, ":512");
            ok = disk_mount_blank(u, big ? 512 : dd ? 256 : 128, ed ? 1040 : 720);
        } else {
            FILE *f = fopen(spec, "rb");
            if (!f) {
                perror(spec);
                exit(1);
            }
            fseek(f, 0, SEEK_END);
            long n = ftell(f);
            fseek(f, 0, SEEK_SET);
            uint8_t *buf = malloc((size_t)n + 1);
            if (fread(buf, 1, (size_t)n, f) != (size_t)n)
                n = 0;
            fclose(f);
            ok = disk_mount(u, buf, (uint32_t)n);
        }
        if (!ok) {
            fprintf(stderr, "%s: not a disk image\n", spec);
            exit(1);
        }
    }
    atexit(save_disks);
    const char *cas = getenv("RETRO_CAS");
    if (cas && *cas) {
        FILE *f = fopen(cas, "rb");
        if (!f) {
            perror(cas);
            exit(1);
        }
        fseek(f, 0, SEEK_END);
        long n = ftell(f);
        fseek(f, 0, SEEK_SET);
        uint8_t *buf = malloc((size_t)n + 1);
        if (fread(buf, 1, (size_t)n, f) != (size_t)n || !tape_insert(buf, (uint32_t)n)) {
            fprintf(stderr, "%s: not a .CAS file\n", cas);
            exit(1);
        }
        fclose(f);
    }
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
    disks_init();
    video_init();
    machine_main();
}
