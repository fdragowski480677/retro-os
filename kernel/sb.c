/* sb.c - Sound Blaster output (see sb.h).
 *
 * The ISA DMA controller plays a ring of samples for ever; the 1000 Hz
 * timer looks at how far it has got and writes new samples ahead of it.
 * The card's own interrupt stays masked. */
#include "sb.h"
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
    if (major >= 4) {                           /* SB16: which DMA channel? */
        outb(base + 4, 0x81);
        uint8_t m = inb(base + 5);
        dma = (m & 1) ? 0 : (m & 8) ? 3 : 1;
    }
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
    sound_use_pcm();
    present = 1;
    return 1;
}

void sb_tick(void)
{
    if (!present)
        return;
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
