/* selftest.c - a Self Test in the style of the XL/XE one.
 *
 * SELECT moves between the tests, START runs one, RESET goes back to
 * BASIC. The tests are simple re-creations: the memory test fills in a
 * block per 4 KiB, the audio-visual test plays a scale, the keyboard test
 * lights up the keys you press. */
#include "selftest.h"
#include "atari.h"
#include "arch.h"
#include "editor.h"
#include "keyboard.h"
#include "machine.h"
#include "memmap.h"
#include "lib.h"

static const char *const items[4] = {
    "MEMORY TEST", "AUDIO-VISUAL TEST", "KEYBOARD TEST", "ALL TESTS",
};

static uint8_t to_internal(uint8_t c)
{
    return c < 32 ? c + 64 : c < 96 ? c - 32 : c;
}

static void text(int row, int col, const char *s, int inverse)
{
    uint16_t a = (uint16_t)(peekw(SAVMSC) + row * 40 + col);
    for (; *s; s++, a++) {
        vmem[a] = (uint8_t)(to_internal((uint8_t)*s) | (inverse ? 0x80 : 0));
    }
}

static void bar(int row, int inverse)
{
    char line[37];
    memset(line, ' ', 36);
    line[36] = 0;
    text(row, 2, line, inverse);
}

static void screen(const char *title)
{
    vmem[CRSINH] = 1;                       /* no cursor in the Self Test */
    e_open();
    vmem[COLOR2] = 0x02;
    vmem[COLOR1] = 0x0C;
    vmem[COLOR4] = 0x92;
    text(1, (40 - (int)strlen(title)) / 2, title, 0);
}

/* Wait for START, SELECT or OPTION; returns its CONSOL bit (1, 2 or 4). */
static int wait_console(void)
{
    for (;;) {
        int down = 7 & ~kbd_consol();
        if (down) {
            while (kbd_consol() != 7)
                machine_idle();
            return down;
        }
        machine_idle();
    }
}

static void tone(int pitch, int ms)
{
    bus_write(AUDF1, (uint8_t)pitch);
    bus_write(AUDF1 + 1, pitch ? 0xA8 : 0);
    delay_ms((uint32_t)ms);
}

static void memory_test(void)
{
    screen("MEMORY TEST");
    text(4, 4, "RAM", 0);
    text(10, 4, "ROM", 0);
    for (int i = 0; i < 16; i++)                /* 16 x 4 KiB = 64 KiB */
        text(6 + i / 8 * 2, 4 + (i % 8) * 4, "...", 0);
    for (int i = 0; i < 16; i++) {
        text(6 + i / 8 * 2, 4 + (i % 8) * 4, "   ", 1);
        tone(60, 60);
        tone(0, 40);
    }
    for (int i = 0; i < 3; i++) {
        text(12, 4 + i * 4, "   ", 1);
        delay_ms(150);
    }
    delay_ms(800);
}

static void audio_visual_test(void)
{
    static const uint8_t scale[] = { 121, 108, 96, 91, 81, 72, 64, 60 };
    static const char *const names[] = { "C", "D", "E", "F", "G", "A", "B", "C" };
    screen("AUDIO-VISUAL TEST");
    for (int i = 0; i < 8; i++) {
        text(8, 6 + i * 4, names[i], 1);
        tone(scale[i], 300);
    }
    tone(0, 300);
}

static void keyboard_test(void)
{
    static const char *const rows[4] = {
        "1 2 3 4 5 6 7 8 9 0 < >",
        "Q W E R T Y U I O P - =",
        "A S D F G H J K L ; + *",
        "Z X C V B N M , . /",
    };
    screen("KEYBOARD TEST");
    for (int r = 0; r < 4; r++)
        text(5 + 2 * r, 6, rows[r], 0);
    text(15, 6, "START OR SELECT TO END", 0);
    vmem[CH] = 0xFF;
    for (;;) {
        if (kbd_consol() != 7) {
            wait_console();
            return;
        }
        if (vmem[CH] != 0xFF) {
            uint8_t c;
            if (k_get(&c) == 0) {
                if (c >= 'a' && c <= 'z')
                    c -= 32;
                for (int r = 0; r < 4; r++) {
                    const char *p = strchr(rows[r], c & 0x7F);
                    if (p && c != ' ') {
                        char s[2] = { (char)(c & 0x7F), 0 };
                        text(5 + 2 * r, 6 + (int)(p - rows[r]), s, 1);
                    }
                }
            }
        }
        machine_idle();
    }
}

void selftest_run(void)
{
    int sel = 0;
    bus_write(AUDCTL, 0);
    for (;;) {
        screen("SELF TEST");
        for (int i = 0; i < 4; i++) {
            bar(5 + i * 3, i == sel);
            text(5 + i * 3, 4, items[i], i == sel);
        }
        text(20, 10, "SELECT, THEN START", 0);
        int key = wait_console();
        if (key & 2) {
            sel = (sel + 1) % 4;
            continue;
        }
        if (!(key & 1))
            continue;
        if (sel == 0 || sel == 3) memory_test();
        if (sel == 1 || sel == 3) audio_visual_test();
        if (sel == 2 || sel == 3) keyboard_test();
    }
}
