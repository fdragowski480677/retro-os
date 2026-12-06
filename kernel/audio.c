/* audio.c - which sound card plays (see audio.h). */
#include "audio.h"
#include "sb.h"

static const char *name;
static void (*tick)(void);

void audio_init(void)
{
    if (sb_init()) {
        name = "SOUND BLASTER";
        tick = sb_tick;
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
