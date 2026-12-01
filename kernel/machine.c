/* machine.c - the 65XE hardware around the 6502: memory banking (PORTB),
 * the bus that connects the chips, time, and the PAL frame: 312 scan lines of 114 CPU
 * cycles, 50 frames a second.
 *
 * RAM is vmem[], the same 64 KiB BASIC uses; it is saved before a program
 * runs and put back when it exits, so the BASIC program survives. */
#include "machine.h"
#include "antic.h"
#include "cart.h"
#include "cpu6502.h"
#include "pia.h"
#include "pokey.h"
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

static int trig_latch;                      /* GRACTL bit 2: fire button latched */

static int running, exit_reason, wsync, frame_abort, cur_line;
static long budget;
static uint8_t saved_ram[65536];
static kjmp_buf idle_escape;

/* ---- memory ----------------------------------------------------------------- */

static int os_rom_on(void)
{
    return pia_portb() & 1;
}

/* what ANTIC's DMA sees: memory without hardware side effects */
uint8_t antic_mem(uint16_t a)
{
    uint8_t v;
    if (a >= 0xC000 && os_rom_on() && (a < 0xD000 || a >= 0xD800))
        return xos_rom[a - 0xC000];
    if (a >= 0xD000 && a < 0xD800)
        return 0xFF;
    if (a >= 0x5000 && a < 0x5800 && (pia_portb() & 0x81) == 0x01)
        return xos_rom[a - 0x5000 + 0x1000];    /* self-test ROM window */
    if (cart_read(a, &v))
        return v;
    return vmem[a];
}

/* ---- time ----------------------------------------------------------------- */

uint32_t mach_clock;
static struct { uint32_t when; void (*fn)(void); } event[EV_COUNT];

void mach_schedule(int ev, uint32_t when, void (*fn)(void))
{
    event[ev].when = when;
    event[ev].fn = fn;
}

void mach_cancel(int ev)
{
    event[ev].fn = 0;
}

static void run_events(void)
{
    for (int i = 0; i < EV_COUNT; i++)
        while (event[i].fn && (int32_t)(mach_clock - event[i].when) >= 0) {
            void (*fn)(void) = event[i].fn;
            event[i].fn = 0;
            fn();
        }
}

int machine_line(void)    { return cur_line; }
int machine_cycle_x(void) { return 0; }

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
            if (r == 19) return cart_present() ? 1 : 0;             /* TRIG3 */
            if (r == 20) return 0x01;                               /* PAL */
            if (r == 31) return (uint8_t)(kbd_consol() & ~(gtia.consol_out & 7) & 7);
            return 0x0F;
        }
        case 0xD2: return pokey_read(a & 15);
        case 0xD3: return pia_read(a & 3);
        case 0xD4: return antic_read(a & 15, cur_line);
        case 0xD5: return cart_control(a, 0, 0);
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
        case 0xD3: pia_write(a & 3, v); break;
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
    if (cart_write(a, v))
        return;
    vmem[a] = v;
}

static int cpu_cycles;

uint8_t cpu_read(uint16_t a)          { cpu_cycles++; return bus_read(a); }
void cpu_write(uint16_t a, uint8_t v) { cpu_cycles++; bus_write(a, v); }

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
    pokey_reset();
    pia_reset();
    trig_latch = 0;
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
    pokey_frame();
    if (break_pending) {
        break_pending = 0;
        if (with_cpu)
            pokey_break();
        else
            xos_break_event();
    }
    int k = take_key();
    if (k < 0)
        return;
    pokey_key(k);
    if (!with_cpu)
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
                cpu_nmi();
        }
        int stolen = antic_line_start(line, &dli);
        if (with_cpu) {
            if (dli)
                cpu_nmi();
            budget += LINE_CYCLES - stolen;
            wsync = 0;
            while (budget > 0 && running) {
                cpu_cycles = 0;
                cpu_step();
                budget -= cpu_cycles;
                if (wsync) {
                    budget = 0;
                    break;
                }
            }
            mach_clock += LINE_CYCLES;
            run_events();
            sound_line();
            if (frame_abort)                /* C code ran whole frames meanwhile */
                return;
        }
        if (!with_cpu) {
            mach_clock += LINE_CYCLES;
            sound_line();
        }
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
    cart_remove();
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
    cart_remove();
    memcpy(vmem, saved_ram, sizeof vmem);
    video_machine_end();
    return exit_reason;
}
