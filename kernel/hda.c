/* hda.c - Intel High Definition Audio output (see hda.h).
 *
 * The controller talks to the codecs (the chips with the DACs and the
 * jacks) through two rings in memory: we put 32-bit verbs into the CORB,
 * and the answers appear in the RIRB. A codec is a tree of "widgets", each
 * with a node number: converters (DACs), mixers, selectors, and pins (the
 * jacks and speakers). To get sound out, we find an output pin, follow its
 * connections back to a DAC, switch everything on the way on and unmute it.
 * Then a stream descriptor plays a ring of samples from memory into the DAC.
 */
#include "hda.h"
#include "audio.h"
#include "io.h"
#include "lib.h"
#include "pci.h"

/* controller registers */
#define GCAP      0x00
#define GCTL      0x08
#define STATESTS  0x0E
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP    0x48
#define CORBRP    0x4A
#define CORBCTL   0x4C
#define CORBSIZE  0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP    0x58
#define RINTCNT   0x5A
#define RIRBCTL   0x5C
#define RIRBSTS   0x5D
#define RIRBSIZE  0x5E
/* a stream descriptor: */
#define SD_CTL    0x00          /* bit 0 reset, bit 1 run, bits 20-23 stream tag (24 bit!) */
#define SD_LPIB   0x04          /* position in the buffer, in bytes */
#define SD_CBL    0x08          /* buffer length */
#define SD_LVI    0x0C          /* last valid index of the list */
#define SD_FMT    0x12
#define SD_BDLPL  0x18
#define SD_BDLPU  0x1C

#define STREAM_TAG 1
#define RING_FRAMES 4096
#define ENTRIES 4

struct bdl_entry {
    uint32_t addr_lo, addr_hi, length, flags;
};

static uint8_t corb_mem[1024] __attribute__((aligned(128)));    /* 256 verbs */
static uint8_t rirb_mem[2048] __attribute__((aligned(128)));    /* 256 answers of 8 bytes */
static struct bdl_entry bdl[ENTRIES] __attribute__((aligned(128)));
static int16_t ring_buf[RING_FRAMES * 2] __attribute__((aligned(128)));
static struct audio_ring ring = { ring_buf, RING_FRAMES, 0, 2048, 44100 };

static uintptr_t regs, stream;
static int cad, corb_n, rirb_n, rirb_rp, afg, present;

static uint32_t r32(uint32_t r) { return mmio_r32(regs + r); }

/* ---- verbs --------------------------------------------------------------- */

/* Send a verb to the codec and wait for its answer; -1 if none comes. */
static int64_t verb(uint32_t v)
{
    volatile uint32_t *corb = (volatile uint32_t *)corb_mem;
    volatile uint32_t *rirb = (volatile uint32_t *)rirb_mem;
    uint16_t wp = (uint16_t)((mmio_r16(regs + CORBWP) + 1) % corb_n);
    corb[wp] = (uint32_t)cad << 28 | v;
    mmio_w16(regs + CORBWP, wp);
    for (uint32_t i = 0; i < 100000; i++) {
        if ((mmio_r16(regs + RIRBWP) & 0xFF) != rirb_rp) {
            rirb_rp = (rirb_rp + 1) % rirb_n;
            uint32_t answer = rirb[rirb_rp * 2], ex = rirb[rirb_rp * 2 + 1];
            /* The controller stops taking verbs after RINTCNT answers, until
             * the "response interrupt" flag is cleared: so clear it. */
            mmio_w8(regs + RIRBSTS, 0x05);
            if (ex & 0x10)                      /* unsolicited: not our answer */
                continue;
            return answer;
        }
        io_wait();
    }
    return -1;
}

/* the answer to a 12-bit verb, 0 if there is none */
static uint32_t get(int nid, uint32_t v12, uint32_t payload)
{
    int64_t r = verb((uint32_t)nid << 20 | v12 << 8 | (payload & 0xFF));
    return r < 0 ? 0 : (uint32_t)r;
}

static void set12(int nid, uint32_t v12, uint32_t payload)
{
    verb((uint32_t)nid << 20 | v12 << 8 | (payload & 0xFF));
}

static void set16(int nid, uint32_t v4, uint32_t payload)
{
    verb((uint32_t)nid << 20 | v4 << 16 | (payload & 0xFFFF));
}

/* ---- the codec ------------------------------------------------------------ */

#define PARAM_NODES  0x04
#define PARAM_TYPE   0x05
#define PARAM_WCAPS  0x09
#define PARAM_RATES  0x0A
#define PARAM_PINCAP 0x0C
#define PARAM_IN_AMP 0x0D
#define PARAM_CONN   0x0E
#define PARAM_OUT_AMP 0x12

enum { W_OUT, W_IN, W_MIXER, W_SELECTOR, W_PIN };

static uint32_t wcaps(int nid) { return get(nid, 0xF00, PARAM_WCAPS); }

/* amplifier capabilities: the widget's own, or the function group's */
static uint32_t amp_caps(int nid, uint32_t caps, int param)
{
    return get(caps & 8 ? nid : afg, 0xF00, param);
}

static void unmute_out(int nid, uint32_t caps)
{
    if (caps & 4)
        set16(nid, 0x3, 0xB000 | (amp_caps(nid, caps, PARAM_OUT_AMP) & 0x7F));
}

static void unmute_in(int nid, uint32_t caps, int index)
{
    if (caps & 2)
        set16(nid, 0x3, 0x7000 | (uint32_t)index << 8 | (amp_caps(nid, caps, PARAM_IN_AMP) & 0x7F));
}

/* the nodes a widget can take its signal from */
static int connections(int nid, uint16_t *out, int max)
{
    uint32_t len = get(nid, 0xF00, PARAM_CONN);
    int n = (int)(len & 0x7F), wide = (len & 0x80) != 0, per = wide ? 2 : 4, k = 0;
    for (int i = 0; i < n && k < max; i += per) {
        uint32_t r = get(nid, 0xF02, (uint32_t)i);
        for (int j = 0; j < per && i + j < n && k < max; j++) {
            uint32_t e = wide ? (r >> (16 * j)) & 0xFFFF : (r >> (8 * j)) & 0xFF;
            uint32_t range = wide ? 0x8000 : 0x80;
            if ((e & range) && k > 0) {         /* "up to": a run of nodes */
                for (uint32_t m = out[k - 1] + 1u; m <= (e & (range - 1)) && k < max; m++)
                    out[k++] = (uint16_t)m;
            } else
                out[k++] = (uint16_t)(e & (range - 1));
        }
    }
    return k;
}

static int dacs[4], ndacs;

static void note_dac(int nid)
{
    for (int i = 0; i < ndacs; i++)
        if (dacs[i] == nid)
            return;
    if (ndacs < 4)
        dacs[ndacs++] = nid;
}

/* Is there a way from node nid back to a DAC? If so, switch it on: select
 * the right input, unmute the amplifiers, power it. */
static int find_path(int nid, int depth)
{
    uint16_t list[32];
    int n = connections(nid, list, 32);
    for (int idx = 0; idx < n; idx++) {
        int child = list[idx];
        uint32_t cc = wcaps(child);
        int type = (int)(cc >> 20 & 0xF);
        if (type == W_OUT || ((type == W_MIXER || type == W_SELECTOR) && depth < 4 && find_path(child, depth + 1))) {
            uint32_t mine = wcaps(nid);
            if (n > 1 && ((int)(mine >> 20 & 0xF) != W_MIXER))
                set12(nid, 0x701, (uint32_t)idx);   /* connection select */
            unmute_in(nid, mine, idx);
            unmute_out(nid, mine);
            set12(nid, 0x705, 0);                   /* power: D0 */
            if (type == W_OUT) {
                unmute_out(child, cc);
                note_dac(child);
            }
            return 1;
        }
    }
    return 0;
}

static int setup_codec(void)
{
    uint32_t root = get(0, 0xF00, PARAM_NODES);
    for (int fg = (int)(root >> 16 & 0xFF); fg < (int)(root >> 16 & 0xFF) + (int)(root & 0xFF); fg++)
        if ((get(fg, 0xF00, PARAM_TYPE) & 0xFF) == 1) {
            afg = fg;
            break;
        }
    if (!afg)
        return 0;
    set12(afg, 0x705, 0);                       /* power: D0 */
    uint32_t w = get(afg, 0xF00, PARAM_NODES);
    int first = (int)(w >> 16 & 0xFF), count = (int)(w & 0xFF);
    /* Output pins: speakers, headphones and line outs that are connected */
    for (int pass = 0; pass < 2; pass++)
        for (int nid = first; nid < first + count; nid++) {
            uint32_t caps = wcaps(nid);
            if ((int)(caps >> 20 & 0xF) != W_PIN)
                continue;
            uint32_t cfg = get(nid, 0xF1C, 0);
            int conn = (int)(cfg >> 30), dev = (int)(cfg >> 20 & 0xF);
            if (conn == 1 || dev > 2 || !(get(nid, 0xF00, PARAM_PINCAP) & 0x10))
                continue;
            /* pass 0: line outs and speakers; pass 1: headphones */
            if ((pass == 0) == (dev == 2))
                continue;
            if (!find_path(nid, 0))
                continue;
            set12(nid, 0x707, 0x40 | (dev == 2 ? 0x80 : 0));    /* output enable */
            if (get(nid, 0xF00, PARAM_PINCAP) & (1u << 16))
                set12(nid, 0x70C, 2);                           /* power the speaker amplifier */
            unmute_out(nid, caps);
        }
    return ndacs > 0;
}

/* sample rates the first converter takes: bit 5 = 44.1 kHz, bit 6 = 48 kHz */
static uint32_t dac_rates(void)
{
    uint32_t caps = wcaps(dacs[0]);
    return get(caps & 1 ? dacs[0] : afg, 0xF00, PARAM_RATES);
}

/* ---- the controller ---------------------------------------------------------- */

static int reset_controller(void)
{
    mmio_w32(regs + GCTL, 0);
    if (!AUDIO_WAIT(!(r32(GCTL) & 1), 100))
        return 0;
    for (int i = 0; i < 100; i++)
        io_wait();
    mmio_w32(regs + GCTL, 1);
    if (!AUDIO_WAIT(r32(GCTL) & 1, 100))
        return 0;
    /* the codecs announce themselves within a few milliseconds */
    return AUDIO_WAIT(mmio_r16(regs + STATESTS) & 0x7FFF, 100);
}

static int setup_rings(void)
{
    mmio_w8(regs + CORBCTL, 0);
    mmio_w8(regs + RIRBCTL, 0);
    /* bits 4-6 say which sizes exist (2, 16, 256 entries), bits 0-1 choose */
    uint8_t cs = mmio_r8(regs + CORBSIZE), rs = mmio_r8(regs + RIRBSIZE);
    corb_n = cs & 0x40 ? 256 : cs & 0x20 ? 16 : 2;
    rirb_n = rs & 0x40 ? 256 : rs & 0x20 ? 16 : 2;
    mmio_w8(regs + CORBSIZE, (uint8_t)((cs & 0xFC) | (corb_n == 256 ? 2 : corb_n == 16 ? 1 : 0)));
    mmio_w8(regs + RIRBSIZE, (uint8_t)((rs & 0xFC) | (rirb_n == 256 ? 2 : rirb_n == 16 ? 1 : 0)));
    memset(corb_mem, 0, sizeof corb_mem);
    memset(rirb_mem, 0, sizeof rirb_mem);
    mmio_w32(regs + CORBLBASE, (uint32_t)(uintptr_t)corb_mem);
    mmio_w32(regs + CORBUBASE, 0);
    mmio_w32(regs + RIRBLBASE, (uint32_t)(uintptr_t)rirb_mem);
    mmio_w32(regs + RIRBUBASE, 0);
    mmio_w16(regs + CORBRP, 0x8000);            /* reset the read pointer ... */
    AUDIO_WAIT(mmio_r16(regs + CORBRP) & 0x8000, 10);
    mmio_w16(regs + CORBRP, 0);                 /* ... and let it go */
    AUDIO_WAIT(!(mmio_r16(regs + CORBRP) & 0x8000), 10);
    mmio_w16(regs + CORBWP, 0);
    mmio_w16(regs + RIRBWP, 0x8000);
    mmio_w16(regs + RINTCNT, 1);                /* a flag after every answer; no interrupts */
    mmio_w8(regs + RIRBSTS, 0x05);
    rirb_rp = 0;
    mmio_w8(regs + RIRBCTL, 3);                 /* DMA on, and the flag that counts answers */
    mmio_w8(regs + CORBCTL, 2);
    return AUDIO_WAIT(mmio_r8(regs + CORBCTL) & 2, 10);
}

static void start_stream(uint32_t fmt)
{
    /* the converters listen to stream 1, channel 0 */
    for (int i = 0; i < ndacs; i++) {
        set12(dacs[i], 0x705, 0);
        set16(dacs[i], 0x2, fmt);
        set12(dacs[i], 0x706, STREAM_TAG << 4);
    }
    mmio_w32(stream + SD_CTL, 1);               /* reset the stream ... */
    AUDIO_WAIT(mmio_r32(stream + SD_CTL) & 1, 10);
    mmio_w32(stream + SD_CTL, 0);
    AUDIO_WAIT(!(mmio_r32(stream + SD_CTL) & 1), 10);
    uint32_t bytes = RING_FRAMES * 4;
    for (int i = 0; i < ENTRIES; i++) {
        bdl[i].addr_lo = (uint32_t)(uintptr_t)ring_buf + (uint32_t)i * bytes / ENTRIES;
        bdl[i].addr_hi = 0;
        bdl[i].length = bytes / ENTRIES;
        bdl[i].flags = 0;
    }
    mmio_w32(stream + SD_BDLPL, (uint32_t)(uintptr_t)bdl);
    mmio_w32(stream + SD_BDLPU, 0);
    mmio_w32(stream + SD_CBL, bytes);
    mmio_w16(stream + SD_LVI, ENTRIES - 1);
    mmio_w16(stream + SD_FMT, (uint16_t)fmt);
    memset(ring_buf, 0, sizeof ring_buf);
    ring.wr = ring.lead;
    mmio_w32(stream + SD_CTL, STREAM_TAG << 20 | 2);    /* run */
}

int hda_init(void)
{
    struct pci_dev d;
    int io;
    if (!pci_find(0x04, 0x03, 0, &d))
        return 0;
    regs = pci_bar(&d, 0, &io);
    if (io || !regs)
        return 0;
    pci_enable(&d);
    if (!reset_controller())
        return 0;
    uint16_t found = mmio_r16(regs + STATESTS);
    for (cad = 0; cad < 15 && !(found & (1 << cad)); cad++)
        ;
    uint16_t gcap = mmio_r16(regs + GCAP);
    int iss = gcap >> 8 & 0xF, oss = gcap >> 12 & 0xF;
    if (!oss || !setup_rings())
        return 0;
    stream = regs + 0x80 + 0x20 * (uintptr_t)iss;
    if (!setup_codec())
        return 0;

    uint32_t rates = dac_rates(), fmt;
    if (rates & 0x20) {
        fmt = 0x4011;                   /* 44.1 kHz base, 16 bits, 2 channels */
        ring.rate = 44100;
    } else if (rates & 0x40) {
        fmt = 0x0011;                   /* 48 kHz */
        ring.rate = 48000;
    } else
        return 0;
    start_stream(fmt);
    audio_feed(&ring, 0);
    present = 1;
    return 1;
}

void hda_tick(void)
{
    if (!present)
        return;
    audio_feed(&ring, (mmio_r32(stream + SD_LPIB) / 4) & (RING_FRAMES - 1));
}
