/* pokey.c - POKEY (see pokey.h). */
#include "pokey.h"
#include "cpu6502.h"
#include "keyboard.h"
#include "machine.h"
#include "pokeypoly.h"
#include "pokeytim.h"
#include "sound.h"
#include "lib.h"

uint8_t pokey_irqst = 0xFF, pokey_irqen, pokey_kbcode = 0xFF;
static struct pokeytim tim;
static struct poly poly;
static uint8_t audctl, skctl;
static int vkey_frames;                 /* a delivered key counts as held */

/* ---- interrupts ----------------------------------------------------------- */

enum { IRQ_T1 = 0x01, IRQ_T2 = 0x02, IRQ_T4 = 0x04, IRQ_SEROC = 0x08,
       IRQ_SEROR = 0x10, IRQ_SERIN = 0x20, IRQ_KEY = 0x40, IRQ_BREAK = 0x80 };

static void irq_update(void)
{
    cpu_irq(IRQ_POKEY, (~pokey_irqst & pokey_irqen) != 0);
}

static void raise(uint8_t bit)          /* a disabled interrupt is lost */
{
    if (pokey_irqen & bit) {
        pokey_irqst &= (uint8_t)~bit;
        irq_update();
    }
}

/* ---- timers --------------------------------------------------------------- */

static uint32_t tick_at[4];             /* when the last underflow takes effect */
static uint8_t tick_due;

static void timer_tick(int i, uint32_t c, uint32_t n)
{
    (void)n;
    tick_at[i] = c + 3;
    tick_due |= (uint8_t)(1 << i);
}

/* catch up with the clock */
static void sync(void)
{
    static const uint8_t irq[4] = { IRQ_T1, IRQ_T2, 0, IRQ_T4 };
    ptim_run(&tim, mach_clock);
    for (int i = 0; tick_due && i < 4; i++)
        if ((tick_due >> i & 1) && (int32_t)(mach_clock - tick_at[i]) >= 0) {
            tick_due &= (uint8_t)~(1 << i);
            raise(irq[i]);
        }
}

/* Have timer_event() called when something is due next. A timer that
 * cannot change anything sleeps; sync() makes up for it later. */
static void timer_event(void);

static void schedule(void)
{
    static const int ev[4] = { EV_TIMER1, EV_TIMER2, -1, EV_TIMER4 };
    uint8_t want = pokey_irqen & pokey_irqst;       /* enabled, not pending */
    uint8_t listen = (uint8_t)((want & 3) | (want & IRQ_T4) << 1);
    if ((skctl & 8) && (listen & 3))
        listen |= 3;                    /* two-tone: they restart each other */
    tim.listen = listen;
    for (int i = 0; i < 4; i++) {
        uint32_t when;
        if (ev[i] < 0)
            continue;
        if (!(listen >> i & 1))
            mach_cancel(ev[i]);
        else if (tick_due >> i & 1)
            mach_schedule(ev[i], tick_at[i], timer_event);
        else if (ptim_next(&tim, i, &when))
            mach_schedule(ev[i], when, timer_event);
        else
            mach_cancel(ev[i]);
    }
}

static void timer_event(void)
{
    sync();
    schedule();
}

static void timer_write(int r, uint8_t v)
{
    sync();
    ptim_write(&tim, r, v, mach_clock);
    schedule();
}

/* ---- random numbers ------------------------------------------------------- */

static void poly_sync(void)
{
    poly_run(&poly, mach_clock, !(skctl & 3), audctl & 0x80);
}

uint8_t pokey_random(void)
{
    poly_sync();
    return (uint8_t)(poly.v >> 8);
}

/* ---- registers ------------------------------------------------------------ */

void pokey_reset(void)
{
    tim.tick = timer_tick;
    tick_due = 0;
    ptim_reset(&tim, mach_clock);
    tim.mark = 1;                       /* the serial output rests at 1 */
    pokey_irqen = 0;
    pokey_irqst = (uint8_t)~IRQ_SEROC;
    irq_update();
    for (int r = 0; r < 9; r++)
        sound_poke(r, 0);
    vkey_frames = 0;
    audctl = 0;
    skctl = 3;
    poly.v = POLY_INIT;
    poly.t = mach_clock;
    timer_write(15, skctl);
}

void pokey_write(int r, uint8_t v)
{
    switch (r) {
    case 0: case 2: case 4: case 6:
        sound_poke(r, v);
        timer_write(r, v);
        break;
    case 8:
        poly_sync();
        audctl = v;
        sound_poke(r, v);
        timer_write(r, v);
        break;
    case 1: case 3: case 5: case 7:
        sound_poke(r, v);
        break;
    case 9:                                 /* STIMER */
        timer_write(r, v);
        break;
    case 0xE:                               /* IRQEN: disabled sources read 1 */
        sync();
        pokey_irqen = v;
        pokey_irqst |= (uint8_t)~(v | IRQ_SEROC);
        irq_update();
        schedule();
        break;
    case 0xF:
        sync();
        poly_sync();
        skctl = v;
        timer_write(r, v);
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
    case 0xA: return pokey_random();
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
    raise(IRQ_KEY);
}

void pokey_break(void) { raise(IRQ_BREAK); }

void pokey_frame(void)
{
    if (vkey_frames)
        vkey_frames--;
    timer_event();
    if (mach_clock - poly.t > 1u << 30)
        poly_sync();                    /* before the clock has gone round */
}

void pokey_serial_in(uint8_t byte, unsigned cycles_per_bit)
{
    (void)byte;
    (void)cycles_per_bit;
}
