/* audio.c - which sound card plays, and what they have in common (see
 * audio.h). */
#include "audio.h"
#include "io.h"
#include "sound.h"
#include "hda.h"
#include "ac97.h"
#include "sb.h"

/* ---- samples ---------------------------------------------------------------- */

/* Mono samples at 44100 Hz, 16 bits: what sound.c will make. Until it does,
 * this makes them from its 8-bit, 22050 Hz output. */
__attribute__((weak)) void sound_pull16(int16_t *out, int n)
{
    uint8_t b[128];
    while (n > 0) {
        int k = n < 256 ? n : 256;
        sound_pull(b, (k + 1) / 2);
        for (int i = 0; i < k; i++)
            out[i] = (int16_t)((b[i / 2] - 128) << 8);
        out += k;
        n -= k;
    }
}

/* n stereo frames at rate Hz. 44100: every sample twice. Another rate
 * (48000): the nearest two samples mixed by their distance, which is
 * clean enough for a machine whose sound comes from square waves. */
static void make_frames(int16_t *out, int n, uint32_t rate)
{
    static int16_t chunk[128], prev, next;
    static int left;                    /* samples left in the chunk */
    static uint32_t phase;              /* 16.16: where between prev and next */
    if (rate == 44100) {
        while (n > 0) {
            int k = n < 128 ? n : 128;
            sound_pull16(chunk, k);
            for (int i = 0; i < k; i++)
                out[2 * i] = out[2 * i + 1] = chunk[i];
            out += 2 * k;
            n -= k;
        }
        return;
    }
    uint32_t step = (uint32_t)((uint64_t)44100 * 65536 / rate);
    for (int i = 0; i < n; i++) {
        while (phase >= 65536) {
            phase -= 65536;
            prev = next;
            if (!left) {
                sound_pull16(chunk, 128);
                left = 128;
            }
            next = chunk[128 - left--];
        }
        int16_t v = (int16_t)(prev + (((int32_t)next - prev) * (int32_t)phase >> 16));
        out[2 * i] = out[2 * i + 1] = v;
        phase += step;
    }
}

void audio_feed(struct audio_ring *r, uint32_t pos)
{
    uint32_t mask = r->frames - 1;
    uint32_t ahead = (r->wr - pos) & mask;
    if (ahead > r->frames / 2) {        /* the card overtook us */
        r->wr = pos;
        ahead = 0;
    }
    uint32_t n = ahead < r->lead ? r->lead - ahead : 0;
    while (n) {
        uint32_t run = r->frames - r->wr < n ? r->frames - r->wr : n;
        make_frames(r->buf + 2 * r->wr, (int)run, r->rate);
        r->wr = (r->wr + run) & mask;
        n -= run;
    }
}

/* ---- the drivers --------------------------------------------------------------- */

static const struct {
    const char *name;
    int (*init)(void);
    void (*tick)(void);
} drivers[] = {
    { "INTEL HD AUDIO", hda_init, hda_tick },
    { "AC'97", ac97_init, ac97_tick },
    { "SOUND BLASTER", sb_init, sb_tick },
};

static const char *name;
static void (*tick)(void);

void audio_init(void)
{
    for (unsigned i = 0; i < sizeof drivers / sizeof drivers[0]; i++)
        if (drivers[i].init()) {
            name = drivers[i].name;
            tick = drivers[i].tick;
            sound_use_pcm();
            return;
        }
}

void audio_tick(void)
{
    if (tick)
        tick();
}

const char *audio_name(void)
{
    return name;
}
