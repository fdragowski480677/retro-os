/* sndtest.c - checks the POKEY sound synthesis (kernel/pokeysnd.c). */
#include <stdio.h>
#include <stdlib.h>
#include "pokeysnd.h"

static uint8_t buf[POKEYSND_RATE];
static int checks, failed;

static void expect(const char *what, int ok)
{
    checks++;
    if (!ok) { failed++; printf("FAIL: %s\n", what); }
}

static void set(int audctl, int ch, int f, int c)
{
    pokeysnd_write(8, (uint8_t)audctl);
    pokeysnd_write(ch * 2, (uint8_t)f);
    pokeysnd_write(ch * 2 + 1, (uint8_t)c);
}

static void render(void)                /* settle, then one second */
{
    pokeysnd_render(buf, 8000);
    pokeysnd_render(buf, POKEYSND_RATE);
}

static int hz(void)                     /* rising crossings, with hysteresis */
{
    int n = 0, up = 0;
    for (int i = 0; i < POKEYSND_RATE; i++) {
        if (!up && buf[i] > 136) { up = 1; n++; }
        if (up && buf[i] < 120) up = 0;
    }
    return n;
}

static int swing(void)
{
    int lo = 255, hi = 0;
    for (int i = 0; i < POKEYSND_RATE; i++) {
        if (buf[i] < lo) lo = buf[i];
        if (buf[i] > hi) hi = buf[i];
    }
    return hi - lo;
}

static int repeats(int lag)             /* % of samples equal one lag later */
{
    int same = 0;
    for (int i = 0; i + lag < POKEYSND_RATE; i++)
        same += abs(buf[i] - buf[i + lag]) < 8;
    return same * 100 / (POKEYSND_RATE - lag);
}

static void tone(const char *what, int ctl, int ch, int f, int want)
{
    pokeysnd_reset();
    set(ctl, ch, f, 0xAF);
    render();
    if (abs(hz() - want) > 2)
        printf("  %s: %d Hz, expected %d\n", what, hz(), want);
    expect(what, abs(hz() - want) <= 2);
}

int main(void)
{
    pokeysnd_reset();
    render();
    expect("silence after reset", swing() == 0);
    for (int ch = 0; ch < 4; ch++)
        tone("64 kHz pure tone", 0, ch, 121, 260);      /* middle C */
    tone("15 kHz clock", 1, 0, 25, 299);
    tone("1.79 MHz channel 1", 0x40, 0, 255, 3424);
    tone("1.79 MHz channel 3", 0x20, 2, 255, 3424);

    pokeysnd_reset();                                   /* 16 bit: $0FFF */
    set(0x10, 0, 0xFF, 0); set(0x10, 1, 0x0F, 0xAF);
    render();
    expect("channels 1+2 joined", abs(hz() - 8) <= 1);
    pokeysnd_reset();
    set(0x78, 2, 0xFF, 0); set(0x78, 3, 0x0F, 0xAF);
    render();
    expect("channels 3+4 joined, 1.79 MHz", abs(hz() - 216) <= 2);

    pokeysnd_reset();
    set(0, 0, 100, 0xA4); render();
    int quiet = swing();
    set(0, 0, 100, 0xAC); render();
    expect("volume scales", swing() > quiet * 2 && quiet > 8);
    set(0, 0, 100, 0xA0); render();
    expect("volume 0 is silent", swing() == 0);

    pokeysnd_reset();
    set(0, 0, 100, 0x8F); render();
    expect("17-bit noise makes sound", swing() > 30);
    expect("17-bit noise is not periodic", repeats(POKEYSND_RATE / 10) < 90);
    int wide = hz();
    expect("noise has many pitches", wide > 100);
    pokeysnd_reset();
    set(0, 0, 100, 0xCF); render();
    expect("4-bit poly sounds", swing() > 30);
    /* 101 * 28 * 15 cycles is one repetition: 527.4 samples, so 2 = 1055 */
    expect("4-bit poly repeats", repeats(1055) > 90);
    pokeysnd_reset();
    set(0, 0, 100, 0x2F); render();
    int gated = hz();
    expect("5-bit poly gates the tone", gated > 20 && gated < 300);

    pokeysnd_reset();
    set(0, 0, 0, 0x10); render();
    pokeysnd_write(1, 0x1F);
    pokeysnd_render(buf, 20);
    expect("volume only steps the level", buf[5] > 150);

    /* same pitch on 1 and 3: the filter latch follows channel 1, so the
     * XOR differs from the plain tone */
    pokeysnd_reset();
    set(4, 0, 30, 0xAF); set(4, 2, 200, 0xA0); render();
    int filtered = hz();
    pokeysnd_write(5, 0x00);            /* channel 3 gated by the 5-bit poly: */
    render();                           /* its clock still drives the filter */
    expect("high-pass filter passes a high tone", filtered > 900);
    expect("filter clock ignores channel 3's distortion", abs(hz() - filtered) < 30);

    /* a low tone, filtered by a fast channel 3, all but disappears */
    pokeysnd_reset();
    set(4, 0, 250, 0xAF); set(4, 2, 2, 0xA0); render();
    long energy = 0;
    for (int i = 0; i < POKEYSND_RATE; i++) energy += abs(buf[i] - 128);
    expect("high-pass filter removes a low tone", energy / POKEYSND_RATE < 6);

    pokeysnd_reset();
    pokeysnd_render(buf, 8000);
    pokeysnd_beep(800, 100);
    pokeysnd_render(buf, POKEYSND_RATE);
    expect("the bell is 100 ms of 800 Hz", abs(hz() - 80) <= 4);

    printf("sndtest: %d checks, %d failed\n", checks, failed);
    return failed != 0;
}
