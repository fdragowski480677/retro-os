/* machine.c - the 65XE hardware around the 6502: memory banking (PORTB),
 * cartridges (with bank switching), POKEY (sound, keyboard, timers,
 * IRQs), PIA (joysticks) and the PAL frame: 312 scan lines of 114 CPU
 * cycles, 50 frames a second.
 *
 * RAM is vmem[], the same 64 KiB BASIC uses; it is saved before a program
 * runs and put back when it exits, so the BASIC program survives. */
#include "machine.h"
#include "antic.h"
#include "cpu6502.h"
#include "xos.h"
#include "atari.h"
#include "arch.h"
#include "io.h"
#include "keyboard.h"
#include "kjmp.h"
#include "memmap.h"
#include "sound.h"
#include "video.h"
#include "lib.h"

int machine_active;

uint8_t pokey_irqst = 0xFF, pokey_irqen, pokey_kbcode = 0xFF;
static uint8_t pokey_audf[4], pokey_audctl, pokey_skctl;
static uint8_t pia_portb = 0xFF, pia_pactl, pia_pbctl;
static int timer_count[3];                  /* timers 1, 2 and 4, in cycles */
static int trig_latch;                      /* GRACTL bit 2: fire button latched */

static int running, exit_reason, wsync, frame_abort, cur_line;
static long budget;
static uint8_t saved_ram[65536];
static kjmp_buf idle_escape;

/* ---- cartridges ------------------------------------------------------------ */

enum { CK_NONE, CK_STD, CK_XEGS, CK_MEGA, CK_WILLIAMS, CK_MAX128 };
static struct {
    int kind, banks, bank, off, switchable;
    const uint8_t *data;
    uint32_t len;
    uint16_t start;
} cart;

/* CAR header types: 1/2 standard 8K/16K; 12-14, 23-25 XEGS; 33-38 XEGS with
 * a switch-off bit; 26-32 MegaCart; 8/22 Williams; 41 Atarimax 128K */
static int car_kind(int type, uint32_t len, int *banksize)
{
    *banksize = 8192;
    switch (type) {
    case 1:  return len == 8192 ? CK_STD : CK_NONE;
    case 2:  return len == 16384 ? CK_STD : CK_NONE;
    case 12: case 13: case 14: case 23: case 24: case 25:
    case 33: case 34: case 35: case 36: case 37: case 38:
        return CK_XEGS;
    case 26: case 27: case 28: case 29: case 30: case 31: case 32:
        *banksize = 16384;
        return CK_MEGA;
    case 8: case 22:
        return CK_WILLIAMS;
    case 41:
        return CK_MAX128;
    default:
        return CK_NONE;
    }
}

int machine_cart_type(int type, uint32_t len)
{
    int bs, k = car_kind(type, len, &bs);
    return k != CK_NONE && len >= (uint32_t)bs && len % (uint32_t)bs == 0;
}

void machine_insert_cart(const uint8_t *data, uint32_t len, int type)
{
    int bs;
    memset(&cart, 0, sizeof cart);
    cart.kind = car_kind(type, len, &bs);
    if (cart.kind == CK_NONE)
        return;
    cart.data = data;
    cart.len = len;
    cart.banks = (int)(len / (uint32_t)bs);
    cart.switchable = type >= 33 && type <= 38;
    switch (cart.kind) {
    case CK_STD:  cart.start = (uint16_t)(0xC000 - len); break;
    case CK_XEGS:
    case CK_MEGA: cart.start = 0x8000; break;
    default:      cart.start = 0xA000; break;
    }
}

uint16_t machine_cart_start(void)
{
    return cart.kind ? cart.start : 0xC000;
}

static int cart_byte(uint16_t a, uint8_t *v)
{
    if (!cart.kind || cart.off || a < cart.start || a >= 0xC000)
        return 0;
    uint32_t off;
    switch (cart.kind) {
    case CK_STD:
        off = (uint32_t)(a - cart.start);
        break;
    case CK_XEGS:                           /* $8000 switchable, $A000 last bank */
        off = a >= 0xA000 ? (uint32_t)(cart.banks - 1) * 8192 + (a & 0x1FFF)
                          : (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
        break;
    case CK_MEGA:
        off = (uint32_t)(cart.bank % cart.banks) * 16384 + (uint32_t)(a - 0x8000);
        break;
    default:
        off = (uint32_t)(cart.bank % cart.banks) * 8192 + (a & 0x1FFF);
        break;
    }
    *v = cart.data[off];
    return 1;
}

static void cart_control(uint16_t a, uint8_t v, int write)
{
    switch (cart.kind) {
    case CK_XEGS:
        if (write) {
            cart.bank = v & 0x7F;
            if (cart.switchable)
                cart.off = (v & 0x80) != 0;
        }
        break;
    case CK_MEGA:
        if (write) {
            cart.bank = v & 0x7F;
            cart.off = (v & 0x80) != 0;
        }
        break;
    case CK_WILLIAMS:                       /* any access to $D500-$D50F */
        if ((a & 0xF0) == 0) {
            cart.off = (a & 8) != 0;
            if (!cart.off)
                cart.bank = a & 7;
        }
        break;
    case CK_MAX128:
        if ((a & 0xE0) == 0) {
            cart.off = (a & 0x10) != 0;
            if (!cart.off)
                cart.bank = a & 15;
        }
        break;
    }
}

/* ---- memory ----------------------------------------------------------------- */

static int os_rom_on(void)
{
    return pia_portb & 1;
}

/* what ANTIC's DMA sees: memory without hardware side effects */
uint8_t antic_mem(uint16_t a)
{
    uint8_t v;
    if (a >= 0xC000 && os_rom_on() && (a < 0xD000 || a >= 0xD800))
        return xos_rom[a - 0xC000];
    if (a >= 0xD000 && a < 0xD800)
        return 0xFF;
    if (a >= 0x5000 && a < 0x5800 && (pia_portb & 0x81) == 0x01)
        return xos_rom[a - 0x5000 + 0x1000];    /* self-test ROM window */
    if (cart_byte(a, &v))
        return v;
    return vmem[a];
}

/* ---- POKEY ---------------------------------------------------------------- */

static void irq_update(void)
{
    cpu.irq_line = (~pokey_irqst & pokey_irqen) != 0;
}

static void pokey_irq(uint8_t bit)
{
    if (pokey_irqen & bit) {
        pokey_irqst &= (uint8_t)~bit;
        irq_update();
    }
}

static int timer_period(int t)               /* t = 0, 1, 2 for timers 1, 2, 4 */
{
    int base = (pokey_audctl & 1) ? 114 : 28;
    switch (t) {
    case 0:
        return (pokey_audctl & 0x40) ? pokey_audf[0] + 4 : (pokey_audf[0] + 1) * base;
    case 1:
        if (pokey_audctl & 0x10) {
            int n = pokey_audf[1] << 8 | pokey_audf[0];
            return (pokey_audctl & 0x40) ? n + 7 : (n + 1) * base;
        }
        return (pokey_audf[1] + 1) * base;
    default:
        if (pokey_audctl & 0x08) {
            int n = pokey_audf[3] << 8 | pokey_audf[2];
            return (pokey_audctl & 0x20) ? n + 7 : (n + 1) * base;
        }
        return (pokey_audf[3] + 1) * base;
    }
}

static void pokey_timers(int cycles)
{
    static const uint8_t bits[3] = { 1, 2, 4 };
    for (int t = 0; t < 3; t++) {
        timer_count[t] -= cycles;
        if (timer_count[t] <= 0) {
            int p = timer_period(t);
            while (timer_count[t] <= 0)
                timer_count[t] += p;
            pokey_irq(bits[t]);
        }
    }
}

static void pokey_write(int r, uint8_t v)
{
    switch (r) {
    case 0: case 2: case 4: case 6:
        pokey_audf[r >> 1] = v;
        sound_poke(r, v);
        break;
    case 1: case 3: case 5: case 7:
        sound_poke(r, v);
        break;
    case 8:
        pokey_audctl = v;
        sound_poke(8, v);
        break;
    case 9:                                 /* STIMER */
        for (int t = 0; t < 3; t++)
            timer_count[t] = timer_period(t);
        break;
    case 0xE:                               /* IRQEN: disabled sources read 1 */
        pokey_irqen = v;
        pokey_irqst |= (uint8_t)~v;
        irq_update();
        break;
    case 0xF:
        pokey_skctl = v;
        break;
    }
}

static int vkey_frames;                     /* a delivered key counts as held */

static uint8_t pokey_read(int r)
{
    switch (r) {
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7:
        return 228;                         /* paddles at rest */
    case 8:   return 0;
    case 9:   return pokey_kbcode;
    case 0xA: return (pokey_skctl & 3) ? atari_random() : 0xFF;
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

/* ---- the bus -------------------------------------------------------------- */

static uint8_t trig0(void)
{
    if (kbd_trigger())
        trig_latch = 1;
    if (gtia.gractl & 4)
        return trig_latch ? 0 : 1;
    trig_latch = 0;
    return kbd_trigger() ? 0 : 1;
}

uint8_t bus_read(uint16_t a)
{
    if (a >= 0xD000 && a < 0xD800) {
        switch (a >> 8) {
        case 0xD0: {
            int r = a & 31;
            if (r < 16)  return gtia_read(r);
            if (r == 16) return trig0();
            if (r < 19)  return 1;
            if (r == 19) return cart.kind && !cart.off ? 1 : 0;    /* TRIG3 */
            if (r == 20) return 0x01;                               /* PAL */
            if (r == 31) return (uint8_t)(kbd_consol() & ~(gtia.consol_out & 7) & 7);
            return 0x0F;
        }
        case 0xD2: return pokey_read(a & 15);
        case 0xD3:
            switch (a & 3) {
            case 0: return (pia_pactl & 4) ? (uint8_t)(0xF0 | kbd_stick()) : 0;
            case 1: return (pia_pbctl & 4) ? pia_portb : 0;
            case 2: return pia_pactl;
            default: return pia_pbctl;
            }
        case 0xD4: return antic_read(a & 15, cur_line);
        case 0xD5: cart_control(a, 0, 0); return 0xFF;
        default:   return 0xFF;
        }
    }
    return antic_mem(a);
}

void bus_write(uint16_t a, uint8_t v)
{
    if (a >= 0xD000 && a < 0xD800) {
        switch (a >> 8) {
        case 0xD0: gtia_write(a & 31, v); break;
        case 0xD2: pokey_write(a & 15, v); break;
        case 0xD3:
            switch (a & 3) {
            case 1: if (pia_pbctl & 4) pia_portb = v; break;
            case 2: pia_pactl = v; break;
            case 3: pia_pbctl = v; break;
            }
            break;
        case 0xD4:
            if ((a & 15) == 0xA)
                wsync = 1;
            else
                antic_write(a & 15, v);
            break;
        case 0xD5: cart_control(a, v, 1); break;
        }
        return;
    }
    if (a >= 0xC000 && os_rom_on())
        return;
    uint8_t dummy;
    if (cart_byte(a, &dummy))
        return;
    vmem[a] = v;
}

uint8_t cpu_read(uint16_t a)          { return bus_read(a); }
void cpu_write(uint16_t a, uint8_t v) { bus_write(a, v); }

/* $02 nn is an OS trap only when executed from the OS ROM */
void cpu_trap(uint8_t n)
{
    uint16_t at = (uint16_t)(cpu.pc - 2);
    if (!os_rom_on() || at < 0xC000 || (at >= 0xD000 && at < 0xD800)) {
        cpu.jammed = 1;
        cpu.pc = at;
        return;
    }
    xos_trap(n);
}

void machine_hw_reset(void)
{
    antic_reset();
    for (int r = 0; r < 9; r++)
        sound_poke(r, 0);
    memset(pokey_audf, 0, sizeof pokey_audf);
    pokey_audctl = 0;
    pokey_irqen = 0;
    pokey_irqst = 0xFF;
    pokey_skctl = 3;
    pia_pactl = pia_pbctl = 0x3C;
    pia_portb = 0xFF;
    trig_latch = 0;
    cpu.irq_line = 0;
}

/* ---- keyboard: a small queue, so interrupt handlers never touch the
 * emulated chips; keys reach the 6502 one per frame ------------------------- */

static volatile uint8_t keyq[16];
static volatile unsigned keyq_head, keyq_tail;
static volatile int break_pending;

void machine_key(int code)
{
    unsigned next = (keyq_head + 1) % 16;
    if (next != keyq_tail) {
        keyq[keyq_head] = (uint8_t)code;
        keyq_head = next;
    }
}

void machine_break(void)
{
    break_pending = 1;
}

int machine_key_pending(void)
{
    return keyq_head != keyq_tail || break_pending;
}

static int take_key(void)
{
    if (keyq_head == keyq_tail)
        return -1;
    int k = keyq[keyq_tail];
    keyq_tail = (keyq_tail + 1) % 16;
    return k;
}

/* start of a frame: hand one key (or BREAK) to POKEY */
static void deliver_input(int with_cpu)
{
    if (vkey_frames)
        vkey_frames--;
    if (break_pending) {
        break_pending = 0;
        if (with_cpu)
            pokey_irq(0x80);
        else
            xos_break_event();
    }
    int k = take_key();
    if (k < 0)
        return;
    pokey_kbcode = (uint8_t)k;
    vkey_frames = 3;
    if (with_cpu)
        pokey_irq(0x40);
    else
        xos_key_event(k);
}

/* ---- frames --------------------------------------------------------------- */

static uint8_t linebuf[SCR_W];

static void run_frame(int with_cpu)
{
    frame_abort = 0;
    deliver_input(with_cpu);
    for (int line = 0; line < PAL_LINES; line++) {
        int dli;
        cur_line = line;
        if (line == VBL_LINE) {
            antic.nmist = (uint8_t)((antic.nmist & ~0x80) | 0x40);
            if (with_cpu && (antic.nmien & 0x40))
                cpu.nmi_pending = 1;
        }
        int stolen = antic_line_start(line, &dli);
        if (with_cpu) {
            if (dli)
                cpu.nmi_pending = 1;
            budget += LINE_CYCLES - stolen;
            wsync = 0;
            while (budget > 0 && running) {
                budget -= cpu_step();
                if (wsync) {
                    budget = 0;
                    break;
                }
            }
            pokey_timers(LINE_CYCLES);
            sound_line();
            if (frame_abort)                /* C code ran whole frames meanwhile */
                return;
        }
        if (!with_cpu)
            sound_line();
        if (line >= FIRST_LINE && line < FIRST_LINE + SCR_H) {
            antic_line_draw(line, linebuf);
            video_machine_line(line - FIRST_LINE, linebuf);
        }
    }
    video_machine_border(gtia.colbk);
}

#ifdef HOST_SIM
void sim_machine_frame(void);
#endif

static void wait_frame(void)
{
#ifdef HOST_SIM
    sim_machine_frame();
#else
    static uint32_t next;
    uint32_t now = timer_ticks();
    if ((int32_t)(now - next) > 100 || (int32_t)(next - now) > 100)
        next = now;                         /* far off: don't try to catch up */
    next += 20;
    while ((int32_t)(timer_ticks() - next) < 0)
        cpu_sti_hlt();
#endif
}

/* C code of the OS (the screen editor waiting for Ctrl+1, the printer...)
 * waits: keep the clock, the keyboard and the picture going. */
void machine_idle(void)
{
    wait_frame();
    xos_idle_vbi();
    run_frame(0);
    frame_abort = 1;
    int r = kbd_take_reset();
    if (r)
        klongjmp(idle_escape, r);
}

void machine_stop(int reason)
{
    running = 0;
    exit_reason = reason;
}

int machine_run(const char *name, const uint8_t *data, uint32_t len)
{
    int kind = xos_media_kind(name, data, len);
    if (kind < 0)
        return -1;
    memcpy(saved_ram, vmem, sizeof vmem);
    machine_active = 1;
    running = 1;
    exit_reason = MACHINE_EXIT;
    budget = 0;
    keyq_head = keyq_tail = 0;
    break_pending = 0;
    vkey_frames = 0;
    memset(&cart, 0, sizeof cart);
    machine_hw_reset();
    sound_reset();
    video_machine_begin();
    xos_power_on(kind, data, len);

    int r = ksetjmp(idle_escape);
    if (r == 1)
        xos_warm();
    else if (r == 2)
        machine_stop(MACHINE_POWER);
    while (running) {
        run_frame(1);
        if (!running)
            break;
        wait_frame();
        r = kbd_take_reset();
        if (r == 1)
            xos_warm();
        else if (r == 2)
            machine_stop(MACHINE_POWER);
    }

    sound_reset();
    machine_active = 0;
    memset(&cart, 0, sizeof cart);
    memcpy(vmem, saved_ram, sizeof vmem);
    video_machine_end();
    return exit_reason;
}
