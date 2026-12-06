/* sb.c - Sound Blaster output (see sb.h).
 *
 * The ISA DMA controller plays a ring of samples for ever; the 1000 Hz
 * timer looks at how far it has got and writes new samples ahead of it.
 * The card's own interrupt stays masked. A Sound Blaster 16 with a 16-bit
 * DMA channel plays 16-bit stereo at 44100 Hz; older cards 8-bit mono at
 * 22050 Hz. */
#include "sb.h"
#include "audio.h"
#include "io.h"
#include "pokeysnd.h"
#include "sound.h"
#include "lib.h"

#define RING 4096u              /* bytes, a power of two */
#define LEAD 1024u              /* samples written ahead: 46 ms */

/* aligned to its size, so it cannot cross a 64 KiB DMA page; in low memory,
 * because ISA DMA only reaches the first 16 MiB */
static uint8_t ring[RING] __attribute__((aligned(4096), section(".bss.low")));
static uint16_t base;
static int dma = 1, present;
static uint32_t wr;

/* the 16-bit way: stereo frames, in a ring that does not cross a 128 KiB
 * boundary (the 16-bit DMA page) because it is aligned to its size */
#define RING16_FRAMES 8192
static int16_t ring16[RING16_FRAMES * 2] __attribute__((aligned(32768), section(".bss.low")));
static struct audio_ring aring = { ring16, RING16_FRAMES, 0, 2048, 44100 };
static int hdma;                        /* the 16-bit DMA channel (5-7), or 0 */

static int dsp_reset(uint16_t port)
{
    outb(port + 6, 1);
    for (int i = 0; i < 20; i++) io_wait();
    outb(port + 6, 0);
    for (int i = 0; i < 500; i++) {
        if ((inb(port + 0xE) & 0x80) && inb(port + 0xA) == 0xAA)
            return 1;
        io_wait();
    }
    return 0;
}

static void dsp_write(uint8_t v)
{
    for (int i = 0; i < 10000 && (inb(base + 0xC) & 0x80); i++)
        io_wait();
    outb(base + 0xC, v);
}

static uint8_t dsp_read(void)
{
    for (int i = 0; i < 10000 && !(inb(base + 0xE) & 0x80); i++)
        io_wait();
    return inb(base + 0xA);
}

static uint32_t dma_left(void)
{
    outb(0x0C, 0);                              /* low byte first */
    uint32_t lo = inb((uint16_t)(dma * 2 + 1));
    return lo | (uint32_t)inb((uint16_t)(dma * 2 + 1)) << 8;
}

static uint32_t dma_pos(void)
{
    uint32_t a = dma_left(), b;
    for (int i = 0; i < 4; i++) {               /* the two bytes are read apart */
        b = dma_left();
        if (a - b < 64)
            break;
        a = b;
    }
    return (RING - 1 - (a & 0xFFFF)) & (RING - 1);
}

/* 16-bit stereo playback on DMA channel hdma (5, 6 or 7: the second DMA
 * controller counts words, and its ports are 0xC0 + 4 * channel) */
static int start16(void)
{
    static const uint8_t page_port[8] = { 0, 0, 0, 0, 0, 0x8B, 0x89, 0x8A };
    int n = hdma & 3;
    uint32_t addr = (uint32_t)(uintptr_t)ring16, words = RING16_FRAMES * 2;
    memset(ring16, 0, sizeof ring16);
    outb(0xD4, (uint8_t)(4 | n));               /* mask the channel */
    outb(0xD8, 0);                              /* low byte first */
    outb(0xD6, (uint8_t)(0x58 | n));            /* single, auto-init, memory -> card */
    outb((uint16_t)(0xC0 + 4 * n), (addr >> 1) & 0xFF);
    outb((uint16_t)(0xC0 + 4 * n), (addr >> 9) & 0xFF);
    outb(page_port[hdma], (addr >> 16) & 0xFF);
    outb((uint16_t)(0xC2 + 4 * n), (words - 1) & 0xFF);
    outb((uint16_t)(0xC2 + 4 * n), (words - 1) >> 8);
    outb(0xD4, (uint8_t)n);

    dsp_write(0xD1);                            /* speaker on */
    dsp_write(0x41);                            /* output rate */
    dsp_write(44100 >> 8);
    dsp_write(44100 & 0xFF);
    dsp_write(0xB6);                            /* 16-bit, output, auto-init, FIFO */
    dsp_write(0x30);                            /* signed, stereo */
    dsp_write((words / 2 - 1) & 0xFF);          /* a block is half the ring */
    dsp_write((words / 2 - 1) >> 8);
    aring.wr = aring.lead;
    present = 1;
    return 1;
}

int sb_init(void)
{
    static const uint16_t ports[] = { 0x220, 0x240, 0x260, 0x280 };
    static const uint8_t page_port[4] = { 0x87, 0x83, 0x81, 0x82 };
    for (int i = 0; i < 4 && !base; i++)
        if (dsp_reset(ports[i]))
            base = ports[i];
    if (!base)
        return 0;
    dsp_write(0xE1);                            /* DSP version */
    int major = dsp_read();
    dsp_read();
    if (major < 2)                              /* no auto-init DMA */
        return 0;
    if (major >= 4) {                           /* SB16: which DMA channels? */
        outb(base + 4, 0x81);
        uint8_t m = inb(base + 5);
        dma = (m & 1) ? 0 : (m & 8) ? 3 : 1;
        hdma = (m & 0x20) ? 5 : (m & 0x40) ? 6 : (m & 0x80) ? 7 : 0;
    }
    if (hdma)
        return start16();
    pokeysnd_reset();
    memset(ring, 128, sizeof ring);

    uint32_t addr = (uint32_t)(uintptr_t)ring;
    outb(0x0A, (uint8_t)(4 | dma));             /* mask the channel */
    outb(0x0C, 0);
    outb(0x0B, (uint8_t)(0x58 | dma));          /* single, auto-init, memory -> card */
    outb((uint16_t)(dma * 2), addr & 0xFF);
    outb((uint16_t)(dma * 2), (addr >> 8) & 0xFF);
    outb(page_port[dma], (addr >> 16) & 0xFF);
    outb((uint16_t)(dma * 2 + 1), (RING - 1) & 0xFF);
    outb((uint16_t)(dma * 2 + 1), (RING - 1) >> 8);
    outb(0x0A, (uint8_t)dma);

    dsp_write(0xD1);                            /* speaker on */
    if (major >= 4) {
        dsp_write(0x41);
        dsp_write(POKEYSND_RATE >> 8);
        dsp_write(POKEYSND_RATE & 0xFF);
    } else {
        dsp_write(0x40);                        /* time constant */
        dsp_write((uint8_t)(256 - 1000000 / POKEYSND_RATE));
    }
    dsp_write(0x48);                            /* block size */
    dsp_write((RING / 2 - 1) & 0xFF);
    dsp_write((RING / 2 - 1) >> 8);
    dsp_write(0x1C);                            /* 8-bit auto-init playback */
    wr = LEAD;
    present = 1;
    return 1;
}

/* where the 16-bit DMA has got to, in frames */
static uint32_t dma16_pos(void)
{
    int n = hdma & 3;
    uint16_t port = (uint16_t)(0xC2 + 4 * n);
    uint32_t words = RING16_FRAMES * 2, a, b = 0;
    outb(0xD8, 0);
    a = inb(port);
    a |= (uint32_t)inb(port) << 8;
    for (int i = 0; i < 4; i++) {               /* the two bytes are read apart */
        outb(0xD8, 0);
        b = inb(port);
        b |= (uint32_t)inb(port) << 8;
        if (a - b < 64 || b - a < 64)
            break;
        a = b;
    }
    return ((words - 1 - (b & 0xFFFF)) & (words - 1)) / 2;
}

void sb_tick(void)
{
    if (!present)
        return;
    if (hdma) {
        inb(base + 0xF);                        /* acknowledge the 16-bit interrupt */
        audio_feed(&aring, dma16_pos());
        return;
    }
    inb(base + 0xE);                            /* acknowledge the card's interrupt */
    uint32_t pos = dma_pos(), ahead = (wr - pos) & (RING - 1);
    if (ahead > RING / 2) {                     /* the card overtook us */
        wr = pos;
        ahead = 0;
    }
    uint32_t n = ahead < LEAD ? LEAD - ahead : 0;
    while (n) {
        uint32_t run = RING - wr < n ? RING - wr : n;
        sound_pull(ring + wr, (int)run);
        wr = (wr + run) & (RING - 1);
        n -= run;
    }
}
