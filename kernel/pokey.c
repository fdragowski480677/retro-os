/* pokey.c - POKEY (see pokey.h). */
#include "pokey.h"
#include "cpu6502.h"
#include "machine.h"
#include "sio.h"
#include "pokeypoly.h"
#include "pokeysnd.h"
#include "pokeytim.h"
#include "sound.h"
#include "io.h"
#include "lib.h"

uint8_t pokey_irqst = 0xFF, pokey_irqen, pokey_kbcode = 0xFF;
static struct pokeytim tim;
static struct poly poly;
static uint8_t audctl, skctl;
static uint8_t sk_err = 0xE0;           /* SKSTAT bits 5-7: 0 = error */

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
        sound_poke(SND_HOLD, (uint8_t)hold);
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
    if (tim.mark != level && (skctl & 8))
        sound_poke(SND_MARK, (uint8_t)level);   /* two-tone mode hears it */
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
    ptim_listen(&tim, listen, mach_clock);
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

/* ---- keyboard ---------------------------------------------------------------
 *
 * One of the 64 keys is looked at per pulse of the 15 kHz clock. A key is
 * down when it was seen in two scans running, with no other key down, and
 * up again when it was missing in two. CONTROL, SHIFT and BREAK are looked
 * at together with keys $00, $10 and $30. While nothing is pressed nothing
 * can happen, so the scan sleeps and only the counter is worked out. */

#define LINE       114
#define KEY_DELAY  5                    /* from the clock pulse to the interrupt */
#define FRAME      (312 * LINE)

enum { K_UP, K_PRESSED, K_DOWN, K_RELEASED };

static struct {                         /* the switches POKEY sees */
    int8_t code;                        /* -1 = no key */
    uint8_t shift, ctrl;
    uint16_t brk;                       /* BREAK: lines until it is released */
} keys;

static struct {
    uint8_t state, compare;
    uint8_t shift, ctrl, brk;           /* latched */
    uint32_t zero;                      /* a pulse that looked at key 0 */
    uint8_t on, awake;
} scan;

/* What happens to the PC's keys waits in a queue until the scan has seen
 * what happened before: nothing gets lost, however fast somebody types. */
#define QUEUE  32
#define NO_KEY 0x100                    /* a state is like KBCODE, or NO_KEY + SHIFT, CONTROL */

static volatile struct {                /* the PC's interrupt writes here */
    uint16_t state[QUEUE], newest;
    uint8_t in, out;
    uint8_t brk;
} pc = { .newest = NO_KEY };

static uint16_t last_key;               /* the key pressed last */
static uint32_t key_since;              /* when it was pressed (or the scan began), or released */

static void key_event(void);

static void scan_wake(void)
{
    if (!scan.on || scan.awake)
        return;
    scan.awake = 1;
    uint32_t p = ptim_pulse15(&tim, mach_clock + 1 - KEY_DELAY);
    mach_schedule(EV_KEYSCAN, p + KEY_DELAY, key_event);
}

static void scan_enable(int on)
{
    if (on && !scan.on) {
        scan.on = 1;
        scan.zero = ptim_pulse15(&tim, mach_clock + 1);
        if (keys.code >= 0)
            key_since = mach_clock;     /* a held key has to be found again */
        scan_wake();
    } else if (!on && scan.on) {
        scan.on = scan.awake = 0;
        scan.state = K_UP;
        mach_cancel(EV_KEYSCAN);
    }
}

static int key_is_down(int c)
{
    if (keys.code < 0)
        return 0;
    /* CONTROL, SHIFT and a key in one of their rows: three corners of a
     * rectangle in the matrix, so the fourth looks pressed too */
    if (keys.shift && keys.ctrl && !(keys.code & 0x28) && c == (keys.code ^ 0x10))
        return 1;
    return c == keys.code;
}

static void key_found(int c)
{
    if (!(pokey_irqst & IRQ_KEY))
        sk_err &= (uint8_t)~0x40;       /* overrun */
    pokey_kbcode = (uint8_t)(c | scan.shift << 6 | scan.ctrl << 7);
    raise(IRQ_KEY);
}

static void scan_key(int c)
{
    int down = key_is_down(c), same = c == scan.compare || !(skctl & 1);
    if (c == 0x00)
        scan.ctrl = keys.ctrl;
    if (c == 0x10)
        scan.shift = keys.shift;
    if (c == 0x30) {
        if (keys.brk && !scan.brk)
            raise(IRQ_BREAK);
        scan.brk = keys.brk != 0;
    }
    switch (scan.state) {
    case K_UP:
        if (down) {
            scan.compare = (uint8_t)c;
            scan.state = K_PRESSED;
        }
        break;
    case K_PRESSED:
        if (same && down) {
            scan.state = K_DOWN;
            key_found(c);
        } else if (same || down)
            scan.state = K_UP;
        break;
    case K_DOWN:
        if (same && !down)
            scan.state = K_RELEASED;
        break;
    case K_RELEASED:
        if (same)
            scan.state = down ? K_DOWN : K_UP;
        break;
    }
}

static void set_keys(uint16_t state)
{
    int code = state & NO_KEY ? -1 : state & 0x3F;
    if (code != keys.code) {
        key_since = mach_clock;
        if (code >= 0)
            last_key = state;
    }
    keys.code = (int8_t)code;
    keys.shift = state >> 6 & 1;
    keys.ctrl = state >> 7 & 1;
}

/* Is it time for the next state in the queue? A key is held for two frames
 * (less if more keys are waiting), because some programs look only once per
 * frame. The same key has to stay up until the OS is done with debouncing. */
static void next_state(void)
{
    if (pc.in == pc.out || scan.shift != keys.shift || scan.ctrl != keys.ctrl)
        return;
    uint16_t next = pc.state[pc.out % QUEUE];   /* only now: the PC may just add it */
    uint32_t age = mach_clock - key_since;
    if (keys.code < 0) {
        if (scan.state != K_UP || (next == last_key && age < 4 * FRAME))
            return;
    } else if (age < 2 * FRAME) {
        if (scan.state != K_DOWN || scan.compare != keys.code)
            return;                     /* not found yet */
        if ((next & NO_KEY) && !pokey_key_pending())
            return;
    }
    set_keys(next);
    pc.out++;
}

static void key_event(void)
{
    uint32_t n = (mach_clock - KEY_DELAY - scan.zero) / LINE;
    scan.zero += n / 64 * 64 * LINE;
    next_state();
    scan_key((int)(n % 64));
    if (keys.brk)
        keys.brk--;
    if (keys.code >= 0 || keys.brk || scan.brk || scan.state != K_UP || pc.in != pc.out
        || scan.shift != keys.shift || scan.ctrl != keys.ctrl)
        mach_schedule(EV_KEYSCAN, scan.zero + (n % 64 + 1) * LINE + KEY_DELAY, key_event);
    else
        scan.awake = 0;
}

static void push(uint16_t state)
{
    uint32_t flags = irq_save();
    if (state != pc.newest) {
        if ((uint8_t)(pc.in - pc.out) < QUEUE)      /* otherwise it replaces the newest */
            pc.in++;
        pc.state[(uint8_t)(pc.in - 1) % QUEUE] = state;
        pc.newest = state;
    }
    irq_restore(flags);
}

void pokey_key_set(int code6_or_minus1, int shift, int ctrl)
{
    int key = code6_or_minus1 < 0 ? NO_KEY : code6_or_minus1 & 0x3F;
    push((uint16_t)(key | (shift ? 0x40 : 0) | (ctrl ? 0x80 : 0)));
}

void pokey_key(int code)
{
    push((uint16_t)(code & 0xFF));
    push(NO_KEY);
}

void pokey_break(void)
{
    pc.brk = 1;
}

int pokey_key_pending(void)
{
    int n = pc.brk;
    for (uint8_t i = pc.out; i != pc.in; i++)
        n += !(pc.state[i % QUEUE] & NO_KEY);
    return n;
}

static void read_pc_keys(void)
{
    uint32_t flags = irq_save();
    if (pc.brk)
        keys.brk = 2 * 64;
    pc.brk = 0;
    if (!scan.on) {                     /* nobody looks, so it does get lost */
        set_keys(pc.newest);
        pc.out = pc.in;
        keys.brk = 0;
    } else if (pc.in != pc.out || keys.brk)
        scan_wake();
    irq_restore(flags);
}

/* ---- paddles ----------------------------------------------------------------
 *
 * POTGO lets the paddles charge their capacitors, and a counter run. When a
 * capacitor has reached the threshold its POT register keeps the count. The
 * counter moves with the 15 kHz clock, or with every cycle (SKCTL bit 2),
 * and gives up at 228. A register read while it counts returns the AND of
 * the old and the new count. All is worked out when somebody looks. */

#define POT_NEVER 228
#define POT_DELAY 2                     /* from the clock pulse to the count */

static struct {
    int value[8];                       /* where the paddles are */
    uint32_t full[8];                   /* when the capacitor reaches the threshold */
    uint8_t pot[8], busy, never;        /* busy: ALLPOT */
    uint8_t running, charged;           /* charged: they are filling since `start` */
    uint32_t start;
    uint32_t count, t;                  /* the count in cycle t */
} pots = { .value = { POT_NEVER, POT_NEVER, POT_NEVER, POT_NEVER,
                      POT_NEVER, POT_NEVER, POT_NEVER, POT_NEVER } };

static int pot_fast(void) { return skctl & 4; }

/* increments in the cycles after t0, up to t1 */
static uint32_t pot_steps(uint32_t t0, uint32_t t1)
{
    if (pot_fast())
        return (int32_t)(t1 - t0) > 0 ? t1 - t0 : 0;
    if (!(skctl & 3))
        return 0;
    uint32_t first = ptim_pulse15(&tim, t0 + 1 - POT_DELAY) + POT_DELAY;
    return (int32_t)(t1 - first) >= 0 ? (t1 - first) / LINE + 1 : 0;
}

static uint32_t pot_count(uint32_t t)
{
    return pots.count + pot_steps(pots.t, t);
}

static void pot_sync(void)
{
    if (!pots.running)
        return;
    /* the counter notices one cycle late that it has reached 228 */
    uint32_t now = mach_clock, n = pot_count(now - 2);
    int over = n >= POT_NEVER && (int32_t)(now - 2 - pots.t) >= 0;
    for (int i = 0; i < 8; i++) {
        uint32_t f = pots.full[i];
        if (!(pots.busy >> i & 1))
            continue;
        uint32_t c = !(pots.never >> i & 1) && (int32_t)(now - f) >= 0 ? pot_count(f) : POT_NEVER + 1;
        if (c <= POT_NEVER) {
            pots.pot[i] = (uint8_t)c;
            pots.busy &= (uint8_t)~(1 << i);
        } else if (over)
            pots.pot[i] = pot_fast() ? POT_NEVER + 1 : POT_NEVER;
    }
    if (over) {
        pots.busy = pots.running = 0;
        pots.charged = pot_fast() != 0;     /* otherwise emptied again */
    }
}

/* the capacitors are empty and begin to fill */
static void pot_charge(uint32_t first, int first_count)
{
    pots.never = 0;
    for (int i = 0; i < 8; i++) {
        if (pots.value[i] >= POT_NEVER)
            pots.never |= (uint8_t)(1 << i);
        /* half a line after the count has got there */
        pots.full[i] = first + (uint32_t)((pots.value[i] - first_count) * LINE + LINE / 2);
        if ((int32_t)(pots.full[i] - mach_clock) <= 0)
            pots.full[i] = mach_clock + 1;
    }
    pots.charged = 1;
    pots.start = mach_clock;
}

static void potgo(void)
{
    uint32_t now = mach_clock;
    pot_sync();
    if (!pots.charged && !pot_fast() && (skctl & 3))
        pot_charge(ptim_pulse15(&tim, now + 2 - POT_DELAY) + POT_DELAY, 1);
    else if (!pots.charged)
        pot_charge(now, 0);
    pots.busy = 0;
    for (int i = 0; i < 8; i++)
        if ((pots.never >> i & 1) || (int32_t)(now - pots.full[i]) < 0) {
            pots.busy |= (uint8_t)(1 << i);
            pots.pot[i] = 0;
        }
    pots.running = 1;
    pots.count = 0;
    pots.t = now + 1;
}

static uint8_t pot_read(int i)
{
    pot_sync();
    if (!(pots.busy >> i & 1))
        return pots.pot[i];
    uint32_t n = pot_count(mach_clock), before = pot_count(mach_clock - 1);
    return (uint8_t)(n & before);
}

void pokey_set_pot(int n, int value)
{
    if (n >= 0 && n < 8 && value >= 0)
        pots.value[n] = value;
}

/* SKCTL changes: count up to here with the old clock */
static void pot_mode(uint8_t v)
{
    pot_sync();
    if (pots.running && (int32_t)(mach_clock - pots.t) > 0) {
        pots.count = pot_count(mach_clock);
        pots.t = mach_clock;
    }
    if (!pots.running) {                /* only the slow mode empties the capacitors */
        if (!(v & 4))
            pots.charged = 0;
        else if (!pots.charged)
            pot_charge(mach_clock, 0);
    }
}

/* ---- once per frame --------------------------------------------------------- */

void pokey_frame(void)
{
    read_pc_keys();
    timer_event();
    if (mach_clock - poly.t > 1u << 30)
        poly_sync();                    /* before the clock has gone round */
    if (mach_clock - scan.zero > 1u << 30 && mach_clock - scan.zero < 1u << 31)
        scan.zero += (1u << 30) / (64 * LINE) * (64 * LINE);
    if (pots.charged && mach_clock - pots.start > 1u << 30)
        for (int i = 0; i < 8; i++)
            pots.full[i] = mach_clock;      /* they have been full for a long time */
}

/* ---- registers ------------------------------------------------------------ */

static void skctl_write(uint8_t v)
{
    sync();
    poly_sync();
    pot_mode(v);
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
    sound_poke(SND_SKCTL, v);
    if (v & 8)
        sound_poke(SND_MARK, tim.mark);
    ptim_write(&tim, 15, v, mach_clock);
    scan_enable(v & 2);
    update_hold();
    schedule();
}

/* The chip has no reset line: this is the state it has after power-on and
 * the OS's first writes. */
void pokey_reset(void)
{
    static const int ev[] = { EV_TIMER1, EV_TIMER2, EV_TIMER4, EV_SEROUT, EV_SERIN, EV_POKEY, EV_KEYSCAN };
    uint32_t flags;
    for (unsigned i = 0; i < sizeof ev / sizeof ev[0]; i++)
        mach_cancel(ev[i]);
    tim.tick = timer_tick;
    tick_due = 0;
    ptim_reset(&tim, mach_clock);
    tim.mark = 1;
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
    memset(&keys, 0, sizeof keys);
    memset(&scan, 0, sizeof scan);
    keys.code = -1;
    last_key = 0xFFFF;                  /* none */
    flags = irq_save();
    pc.out = pc.in;                     /* what is held has no effect until it changes */
    pc.brk = 0;
    irq_restore(flags);
    pots.running = pots.busy = pots.charged = 0;
    for (int i = 0; i < 8; i++)
        pots.pot[i] = POT_NEVER;
    skctl = audctl = 0;
    poly.v = POLY_INIT;
    poly.t = mach_clock;
    sound_poke(SND_SKCTL, 0);           /* the sound starts from the same state */
    sound_poke(SND_HOLD, 0);
    sound_poke(SND_MARK, 1);
    skctl_write(3);
    pokey_write(9, 0);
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
        sound_poke(SND_STIMER, 0);
        timer_write(r, v);
        break;
    case 0xA:                               /* SKRES */
        sk_err = 0xE0;
        break;
    case 0xB:
        potgo();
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
        return pot_read(r);
    case 8:
        pot_sync();
        return pots.busy;
    case 9:   return pokey_kbcode;
    case 0xA: return pokey_random();
    case 0xD: return in.serin;
    case 0xE: return pokey_irqst;
    case 0xF:                               /* SKSTAT: 0 = yes */
        return (uint8_t)(sk_err | line_level() << 4 | !scan.shift << 3
                         | (scan.state < K_DOWN) << 2 | !in.bits << 1 | 1);
    default:  return 0xFF;
    }
}
