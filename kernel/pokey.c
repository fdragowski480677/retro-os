/* pokey.c - POKEY (see pokey.h). */
#include "pokey.h"
#include "cpu6502.h"
#include "keyboard.h"
#include "machine.h"
#include "memmap.h"
#include "sound.h"
#include "lib.h"

uint8_t pokey_irqst = 0xFF, pokey_irqen, pokey_kbcode = 0xFF;
static uint8_t audf[4], audctl, skctl;
static int vkey_frames;                 /* a delivered key counts as held */

static void irq_update(void)
{
    cpu_irq(IRQ_POKEY, (~pokey_irqst & pokey_irqen) != 0);
}

static void raise(uint8_t bit)
{
    if (pokey_irqen & bit) {
        pokey_irqst &= (uint8_t)~bit;
        irq_update();
    }
}

/* ---- timers --------------------------------------------------------------- */

static int timer_period(int t)          /* t = 0, 1, 2 for timers 1, 2, 4 */
{
    int base = (audctl & 1) ? 114 : 28;
    switch (t) {
    case 0:
        return (audctl & 0x40) ? audf[0] + 4 : (audf[0] + 1) * base;
    case 1:
        if (audctl & 0x10) {
            int n = audf[1] << 8 | audf[0];
            return (audctl & 0x40) ? n + 7 : (n + 1) * base;
        }
        return (audf[1] + 1) * base;
    default:
        if (audctl & 0x08) {
            int n = audf[3] << 8 | audf[2];
            return (audctl & 0x20) ? n + 7 : (n + 1) * base;
        }
        return (audf[3] + 1) * base;
    }
}

static void timer1(void), timer2(void), timer4(void);
static void (*const timer_fn[3])(void) = { timer1, timer2, timer4 };

static void timer_restart(int t)
{
    mach_schedule(EV_TIMER1 + t, mach_clock + (uint32_t)timer_period(t), timer_fn[t]);
}

static void timer1(void) { raise(1); timer_restart(0); }
static void timer2(void) { raise(2); timer_restart(1); }
static void timer4(void) { raise(4); timer_restart(2); }

/* ---- registers ------------------------------------------------------------ */

void pokey_reset(void)
{
    memset(audf, 0, sizeof audf);
    audctl = 0;
    pokey_irqen = 0;
    pokey_irqst = 0xFF;
    skctl = 3;
    vkey_frames = 0;
    irq_update();
    for (int r = 0; r < 9; r++)
        sound_poke(r, 0);
    for (int t = 0; t < 3; t++)
        timer_restart(t);
}

uint8_t pokey_random(void) { return atari_random(); }

void pokey_write(int r, uint8_t v)
{
    switch (r) {
    case 0: case 2: case 4: case 6:
        audf[r >> 1] = v;
        sound_poke(r, v);
        break;
    case 1: case 3: case 5: case 7:
        sound_poke(r, v);
        break;
    case 8:
        audctl = v;
        sound_poke(8, v);
        break;
    case 9:                                 /* STIMER */
        for (int t = 0; t < 3; t++)
            timer_restart(t);
        break;
    case 0xE:                               /* IRQEN: disabled sources read 1 */
        pokey_irqen = v;
        pokey_irqst |= (uint8_t)~v;
        irq_update();
        break;
    case 0xF:
        skctl = v;
        break;
    }
}

uint8_t pokey_read(int r)
{
    switch (r) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
        return 228;                         /* paddles at rest */
    case 8:   return 0;
    case 9:   return pokey_kbcode;
    case 0xA: return (skctl & 3) ? pokey_random() : 0xFF;
    case 0xE: return pokey_irqst;
    case 0xF: {
        uint8_t s = 0xFF;
        if (kbd_key_down() || vkey_frames) s &= (uint8_t)~0x04;
        if (kbd_shift())                   s &= (uint8_t)~0x08;
        return s;
    }
    default:  return 0xFF;
    }
}

/* ---- keyboard --------------------------------------------------------------- */

void pokey_key(int code)
{
    pokey_kbcode = (uint8_t)code;
    vkey_frames = 3;
    raise(0x40);
}

void pokey_break(void) { raise(0x80); }

void pokey_frame(void)
{
    if (vkey_frames)
        vkey_frames--;
}

void pokey_serial_in(uint8_t byte, unsigned cycles_per_bit)
{
    (void)byte;
    (void)cycles_per_bit;
}
