/* pokey.c - POKEY (see pokey.h). */
#include "pokey.h"
#include "cpu6502.h"
#include "keyboard.h"
#include "machine.h"
#include "sio.h"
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

/* ---- serial port: the wires -------------------------------------------------
 *
 * Sending: every second tick of a timer is a rising edge of the output
 * clock, and the shift register moves on: start bit, 8 data bits, stop bit.
 * It is loaded from SEROUT only then, so SEROUT can wait for a whole bit.
 *
 * Receiving: at every falling edge of the input clock the input line is
 * looked at. In asynchronous mode timers 3 and 4 are held in reset while
 * POKEY waits for a start bit, which makes them start with it, and the
 * line is looked at in the middle of each bit.
 *
 * All of this happens two cycles after the timer's interrupt. */

static struct {
    uint8_t serout, full;       /* SEROUT, and "a byte waits in it" */
    uint8_t byte, cells;        /* being sent; bit cells to go, 0 = idle */
    uint8_t spoilt;             /* a break was forced meanwhile */
    uint8_t phase;              /* divide-by-two */
    uint32_t start;
} out;

static struct {
    uint8_t serin, shift, bits; /* bits to go, 0 = waiting for a start bit */
    uint8_t phase;
    uint8_t held;               /* timers 3 and 4 wait for a start bit */
} in;

static uint8_t sk_err = 0xE0;   /* SKSTAT bits 5-7: 0 = error */

/* The input line: what a device is sending (a frame of 10 bits, sent from
 * `start` on), otherwise `level`. */
static struct {
    uint16_t frame;
    uint8_t active, level;
    unsigned bit;               /* cycles per bit */
    uint32_t start;
} line;

static int line_level(void)
{
    if (line.active) {
        uint32_t k = (mach_clock - line.start) / line.bit;
        if (k < 10)
            return line.frame >> k & 1;
        line.active = 0;
    }
    return line.level;
}

/* which timer clocks the output, the input? (-1 = an external clock) */
static int out_timer(void)
{
    static const int8_t t[8] = { -1, -1, 3, 3, 3, 3, 1, 1 };
    return t[skctl >> 4 & 7];
}

static int in_timer(void)
{
    static const int8_t t[8] = { -1, 3, 3, 3, -1, 3, 3, 3 };
    return t[skctl >> 4 & 7];
}

static void line_event(void), out_event(void), in_event(void);

/* asynchronous mode: hold timers 3 and 4, or let them go? */
static void update_hold(void)
{
    int hold = (skctl & 0x10) && !in.bits && line_level();
    if (hold != in.held) {
        ptim_hold(&tim, hold, mach_clock);
        in.held = (uint8_t)hold;
    }
    if (!hold)
        return;
    in.phase = 1;                       /* the next tick is a falling edge */
    if (line.active) {                  /* joined in mid-byte: wait for a 0 */
        uint32_t k = (mach_clock - line.start) / line.bit;
        while (++k < 10)
            if (!(line.frame >> k & 1)) {
                mach_schedule(EV_POKEY, line.start + k * line.bit, line_event);
                break;
            }
    }
}

static void set_output(int level)       /* the bit being sent */
{
    tim.mark = (uint8_t)level;
}

/* a rising edge of the output clock */
static void out_clock(void)
{
    if (!(skctl & 3))
        return;
    if (out.cells > 1) {
        out.cells--;
        set_output(out.cells == 1 ? 1 : out.byte >> (9 - out.cells) & 1);
        return;
    }
    if (out.cells) {                    /* the stop bit has been sent */
        out.cells = 0;
        if (!out.spoilt)
            sio_byte_out(out.byte, (mach_clock - out.start + 5) / 10);
    }
    if (out.full) {
        out.full = 0;
        out.byte = out.serout;
        out.cells = 10;
        out.spoilt = skctl >> 7;
        out.start = mach_clock;
        set_output(0);
        pokey_irqst |= IRQ_SEROC;
        raise(IRQ_SEROR);
    } else
        pokey_irqst &= (uint8_t)~IRQ_SEROC;
    irq_update();
}

/* a falling edge of the input clock */
static void in_clock(void)
{
    int level = line_level();
    if (!(skctl & 3))
        return;
    if (!in.bits) {
        if (!level)                     /* a start bit */
            in.bits = 9;
    } else if (--in.bits) {
        in.shift = (uint8_t)(in.shift >> 1 | level << 7);
    } else {                            /* the stop bit */
        in.serin = in.shift;
        if (!level)
            sk_err &= (uint8_t)~0x80;   /* framing error */
        if (!(pokey_irqst & IRQ_SERIN))
            sk_err &= (uint8_t)~0x20;   /* overrun */
        raise(IRQ_SERIN);
    }
    update_hold();
}

/* timer i ticked (n times, the last time in cycle t) */
static void serial_tick(int i, uint32_t t, uint32_t n)
{
    if (i == out_timer()) {
        out.phase ^= n & 1;
        if (out.phase) {
            if ((int32_t)(t + 2 - mach_clock) > 0)
                mach_schedule(EV_SEROUT, t + 2, out_event);
            else
                out_clock();
        }
    }
    if (i == in_timer()) {
        in.phase ^= n & 1;
        if (!in.phase) {
            if ((int32_t)(t + 2 - mach_clock) > 0)
                mach_schedule(EV_SERIN, t + 2, in_event);
            else
                in_clock();
        }
    }
}

/* ---- timers --------------------------------------------------------------- */

static struct {
    uint32_t at, n;                     /* when the last underflow takes effect */
} tick[4];
static uint8_t tick_due;

static void timer_tick(int i, uint32_t c, uint32_t n)
{
    tick[i].n = (tick_due >> i & 1 ? tick[i].n : 0) + n;
    tick[i].at = c + 3;
    tick_due |= (uint8_t)(1 << i);
}

/* catch up with the clock */
static void sync(void)
{
    static const uint8_t irq[4] = { IRQ_T1, IRQ_T2, 0, IRQ_T4 };
    ptim_run(&tim, mach_clock);
    for (int i = 0; tick_due && i < 4; i++)
        if ((tick_due >> i & 1) && (int32_t)(mach_clock - tick[i].at) >= 0) {
            tick_due &= (uint8_t)~(1 << i);
            raise(irq[i]);
            serial_tick(i, tick[i].at, tick[i].n);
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
    if ((out.cells || out.full) && out_timer() >= 0)
        listen |= (uint8_t)(1 << out_timer());
    if ((in.bits || line.active || !line.level) && in_timer() >= 0)
        listen |= (uint8_t)(1 << in_timer());
    tim.listen = listen;
    for (int i = 0; i < 4; i++) {
        uint32_t when;
        if (ev[i] < 0)
            continue;
        if (!(listen >> i & 1))
            mach_cancel(ev[i]);
        else if (tick_due >> i & 1)
            mach_schedule(ev[i], tick[i].at, timer_event);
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

/* ---- serial port: the outside ---------------------------------------------- */

static void out_event(void)  { sync(); out_clock(); schedule(); }
static void in_event(void)   { sync(); in_clock(); schedule(); }
static void line_event(void) { sync(); update_hold(); schedule(); }

void pokey_serial_in(uint8_t byte, unsigned cycles_per_bit)
{
    sync();
    line.active = 1;
    line.level = 1;
    line.frame = (uint16_t)(byte << 1 | 0x200);
    line.bit = cycles_per_bit ? cycles_per_bit : 1;
    line.start = mach_clock;
    update_hold();
    schedule();
}

void pokey_serial_line(int level)
{
    if (!line.active && line.level == (level != 0))
        return;
    sync();
    line.active = 0;
    line.level = level != 0;
    update_hold();
    schedule();
}

int pokey_serial_out(void)
{
    return skctl & 0x80 ? 0 : tim.mark;
}

unsigned pokey_serial_out_time(void)
{
    return out_timer() < 0 ? 0 : 2 * ptim_period(&tim, out_timer());
}

unsigned pokey_serial_in_time(void)
{
    return in_timer() < 0 ? 0 : 2 * ptim_period(&tim, in_timer());
}

static void skctl_write(uint8_t v)
{
    sync();
    poly_sync();
    skctl = v;
    if (!(v & 0x70)) {                  /* external clock: both dividers reset */
        out.phase = in.phase = 0;
        mach_cancel(EV_SEROUT);
        mach_cancel(EV_SERIN);
        for (int i = 0; i < 4; i++)
            tick[i].n = 1;              /* what may still be on its way */
    }
    if (!(v & 3)) {                     /* initialization mode */
        out.cells = out.full = in.bits = 0;
        pokey_irqst &= (uint8_t)~IRQ_SEROC;
        irq_update();
    }
    if (v & 0x80)
        out.spoilt = 1;
    ptim_write(&tim, 15, v, mach_clock);
    update_hold();
    schedule();
}

/* ---- registers ------------------------------------------------------------ */

/* The chip has no reset line: this is the state it has after power-on and
 * the OS's first writes. */
void pokey_reset(void)
{
    static const int ev[] = { EV_TIMER1, EV_TIMER2, EV_TIMER4, EV_SEROUT, EV_SERIN, EV_POKEY };
    for (unsigned i = 0; i < sizeof ev / sizeof ev[0]; i++)
        mach_cancel(ev[i]);
    tim.tick = timer_tick;
    tick_due = 0;
    ptim_reset(&tim, mach_clock);
    set_output(1);
    memset(&out, 0, sizeof out);
    memset(&in, 0, sizeof in);
    memset(&line, 0, sizeof line);
    line.level = 1;
    sk_err = 0xE0;
    pokey_irqen = 0;
    pokey_irqst = (uint8_t)~IRQ_SEROC;
    irq_update();
    for (int r = 0; r < 9; r++)
        sound_poke(r, 0);
    vkey_frames = 0;
    audctl = 0;
    poly.v = POLY_INIT;
    poly.t = mach_clock;
    skctl_write(3);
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
    case 0xA:                               /* SKRES */
        sk_err = 0xE0;
        break;
    case 0xD:                               /* SEROUT */
        out.serout = v;
        if (skctl & 3) {
            sync();
            out.full = 1;
            schedule();
        }
        break;
    case 0xE:                               /* IRQEN: disabled sources read 1 */
        sync();
        pokey_irqen = v;
        pokey_irqst |= (uint8_t)~(v | IRQ_SEROC);
        irq_update();
        schedule();
        break;
    case 0xF:
        skctl_write(v);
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
    case 0xD: return in.serin;
    case 0xE: return pokey_irqst;
    case 0xF: {
        uint8_t s = (uint8_t)(sk_err | 0x0D | line_level() << 4 | (in.bits ? 0 : 2));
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
