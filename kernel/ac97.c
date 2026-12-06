/* ac97.c - AC'97 audio output (see ac97.h).
 *
 * The controller (the "bus master", registers at NABMBAR) reads a list of
 * up to 32 buffers (the buffer descriptor list) and plays them one after
 * the other; the codec (the mixer, registers at NAMBAR) sets volume and
 * rate. We make the 32 buffers one ring and keep the "last valid index"
 * just behind the one being played, so the controller never reaches the end.
 */
#include "ac97.h"
#include "audio.h"
#include "io.h"
#include "lib.h"
#include "pci.h"

/* mixer registers (NAMBAR) */
#define NAM_RESET     0x00
#define NAM_MASTER    0x02
#define NAM_PCM_OUT   0x18
#define NAM_EXT_ID    0x28
#define NAM_EXT_CTL   0x2A
#define NAM_DAC_RATE  0x2C

/* bus master registers (NABMBAR): PCM out is the box at 0x10 */
#define BM_BDBAR   0x10         /* list address */
#define BM_CIV     0x14         /* index being played */
#define BM_LVI     0x15         /* last valid index */
#define BM_SR      0x16         /* status */
#define BM_PICB    0x18         /* samples left in the buffer being played */
#define BM_CR      0x1B         /* control: bit 0 run, bit 1 reset */
#define BM_GLOB    0x2C         /* global control */
#define BM_GSTS    0x30         /* global status: bit 8 = codec ready */

#define ENTRIES 32
#define FRAMES_PER_ENTRY 256
#define RING_FRAMES (ENTRIES * FRAMES_PER_ENTRY)

struct bd {
    uint32_t addr;
    uint16_t samples;           /* 16-bit samples: two for every stereo frame */
    uint16_t flags;             /* bit 15 interrupt, bit 14 silence on underrun */
} __attribute__((packed));

static struct bd list[ENTRIES] __attribute__((aligned(8)));
static int16_t ring_buf[RING_FRAMES * 2] __attribute__((aligned(4096)));
static struct audio_ring ring = { ring_buf, RING_FRAMES, 0, 2048, 44100 };
static uint16_t nam, nabm;
static int present;

static uint32_t position(void)
{
    uint32_t civ, picb;
    do {                                /* the controller moves on between reads */
        civ = inb(nabm + BM_CIV);
        picb = inw(nabm + BM_PICB);
    } while (civ != inb(nabm + BM_CIV));
    picb = picb > FRAMES_PER_ENTRY * 2 ? FRAMES_PER_ENTRY * 2 : picb;
    return (civ & (ENTRIES - 1)) * FRAMES_PER_ENTRY + (FRAMES_PER_ENTRY * 2 - picb) / 2;
}

static void run(void)
{
    outw(nabm + BM_SR, 0x1C);           /* clear the status bits */
    outb(nabm + BM_LVI, (uint8_t)((inb(nabm + BM_CIV) + ENTRIES - 1) & (ENTRIES - 1)));
    outb(nabm + BM_CR, 1);
}

int ac97_init(void)
{
    struct pci_dev d;
    int io1, io2;
    if (!pci_find(0x04, 0x01, 0, &d))
        return 0;
    nam = (uint16_t)pci_bar(&d, 0, &io1);
    nabm = (uint16_t)pci_bar(&d, 1, &io2);
    if (!io1 || !io2 || !nam || !nabm)
        return 0;
    pci_enable(&d);

    outl(nabm + BM_GLOB, 2);            /* cold reset over: the codec starts */
    if (!AUDIO_WAIT(inl(nabm + BM_GSTS) & 0x100, 500))
        return 0;
    outw(nam + NAM_RESET, 1);
    for (int i = 0; i < 1000; i++)
        io_wait();
    outw(nam + NAM_MASTER, 0x0000);     /* full volume, not muted */
    outw(nam + NAM_PCM_OUT, 0x0808);

    ring.rate = 48000;                  /* what every codec can do */
    if (inw(nam + NAM_EXT_ID) & 1) {    /* variable rate */
        outw(nam + NAM_EXT_CTL, (uint16_t)(inw(nam + NAM_EXT_CTL) | 1));
        outw(nam + NAM_DAC_RATE, 44100);
        if (inw(nam + NAM_DAC_RATE) == 44100)
            ring.rate = 44100;
    }

    outb(nabm + BM_CR, 2);              /* reset the PCM out box */
    if (!AUDIO_WAIT(!(inb(nabm + BM_CR) & 2), 100))
        return 0;
    memset(ring_buf, 0, sizeof ring_buf);
    for (int i = 0; i < ENTRIES; i++) {
        list[i].addr = (uint32_t)(uintptr_t)&ring_buf[i * FRAMES_PER_ENTRY * 2];
        list[i].samples = FRAMES_PER_ENTRY * 2;
        list[i].flags = 0x4000;
    }
    outl(nabm + BM_BDBAR, (uint32_t)(uintptr_t)list);
    ring.wr = ring.lead;
    audio_feed(&ring, 0);
    run();
    present = 1;
    return 1;
}

void ac97_tick(void)
{
    if (!present)
        return;
    if (inw(nabm + BM_SR) & 1)          /* halted: we were too slow */
        run();
    else
        outb(nabm + BM_LVI, (uint8_t)((inb(nabm + BM_CIV) + ENTRIES - 1) & (ENTRIES - 1)));
    audio_feed(&ring, position());
}
