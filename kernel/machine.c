/* machine.c - the 65XE hardware around the 6502: memory banking (PORTB),
 * the bus that connects the chips, time and frames, and the services that
 * let C code in the ROM wait or call 6502 code.
 *
 * RAM is vmem[], the same 64 KiB BASIC uses; it is saved before a program
 * runs and put back when it exits, so the BASIC program survives. */
#include "machine.h"
#include "antic.h"
#include "basic.h"
#include "bus.h"
#include "cart.h"
#include "cpu6502.h"
#include "gtia.h"
#include "pack.h"
#include "pia.h"
#include "pokey.h"
#include "sio.h"
#include "xos.h"
#include "atari.h"
#include "arch.h"
#include "io.h"
#include "keyboard.h"
#include "kjmp.h"
#include "memmap.h"
#include "menu.h"
#include "sound.h"
#include "video.h"
#include "lib.h"

static int ntsc;
static uint8_t saved_ram[65536];

void machine_set_ntsc(int on) { ntsc = on; }
int  machine_ntsc(void)       { return ntsc; }


/* ---- memory ----------------------------------------------------------------- */

uint8_t basic_rom[0x2000];
const uint8_t *mach_rd[256];
uint8_t *mach_wr[256];
uint8_t mach_bus;

static int mapped_cart = -1;                /* what the page tables were made for */

/* ROM at address a, as PORTB has it; 0 if there is none */
static const uint8_t *rom_at(uint16_t a)
{
    uint8_t b = pia_portb();
    if (a >= 0xC000)
        return (b & 1) && (a < 0xD000 || a >= 0xD800) ? &xos_rom[a - 0xC000] : 0;
    if (a >= 0xA000)
        return b & 2 ? 0 : &basic_rom[a - 0xA000];
    if (a >= 0x5000 && a < 0x5800 && (b & 0x81) == 0x01)
        return &xos_rom[a - 0x5000 + 0x1000];       /* the self-test window */
    return 0;
}

static void map_pages(int from, int to)
{
    for (int page = from; page < to; page++) {
        uint16_t a = (uint16_t)(page << 8);
        const uint8_t *rom = rom_at(a);
        mach_rd[page] = rom ? rom : &vmem[a];
        mach_wr[page] = rom ? 0 : &vmem[a];
        /* the registers; and a cartridge decides for every access itself */
        if ((page >= 0xD0 && page < 0xD8) || (a >= mapped_cart && page < 0xC0))
            mach_rd[page] = 0, mach_wr[page] = 0;
    }
}

void machine_map(void)
{
    static int last_portb;
    int changed = last_portb ^ pia_portb();
    if (mapped_cart != cart_start()) {
        mapped_cart = cart_start();
        map_pages(0x00, 0x100);
    } else {
        if (changed & 0x81) map_pages(0x50, 0x58);
        if (changed & 0x02) map_pages(0xA0, 0xC0);
        if (changed & 0x01) { map_pages(0xC0, 0xD0); map_pages(0xD8, 0x100); }
    }
    last_portb = pia_portb();
}

/* what ANTIC's DMA sees: memory without hardware side effects */
uint8_t antic_mem(uint16_t a)
{
    uint8_t v;
    if (a >= 0xD000 && a < 0xD800)
        return 0xFF;
    if (cart_read(a, &v))
        return v;
    const uint8_t *rom = rom_at(a);
    return rom ? *rom : vmem[a];
}

/* The CPU's accesses outside plain memory. Nobody answers at $D1xx, $D6xx
 * and $D7xx, and the 65XE has no pull-ups on its data bus: what was there
 * last is read again. */
uint8_t mach_io_read(uint16_t a)
{
    switch (a >> 8) {
    case 0xD0: return gtia_read(a & 31);
    case 0xD2: return pokey_read(a & 15);
    case 0xD3: return pia_read(a & 3);
    case 0xD4: return antic_read(a & 15);
    case 0xD5: {
        uint8_t v = cart_control(a, 0, 0);
        return cart_start() < 0xC000 ? v : mach_bus;
    }
    case 0xD1: case 0xD6: case 0xD7:
        return mach_bus;
    default:
        return antic_mem(a);
    }
}

void mach_io_write(uint16_t a, uint8_t v)
{
    switch (a >> 8) {
    case 0xD0: gtia_write(a & 31, v); break;
    case 0xD2: pokey_write(a & 15, v); break;
    case 0xD3:
        pia_write(a & 3, v);
        machine_map();
        break;
    case 0xD4: antic_write(a & 15, v); break;
    case 0xD5: cart_control(a, v, 1); break;
    case 0xD1: case 0xD6: case 0xD7: break;
    default:
        if (!rom_at(a) && !cart_write(a, v))
            vmem[a] = v;
        break;
    }
}

/* C code's accesses, which take no time */
uint8_t bus_read(uint16_t a)
{
    return a >= 0xD000 && a < 0xD800 ? mach_io_read(a) : antic_mem(a);
}

void bus_write(uint16_t a, uint8_t v)
{
    mach_io_write(a, v);
}

/* $02 nn: an OS trap, in the ROM or in a program's copy of it in RAM, or
 * in BASIC's ROM when that is switched on. Anywhere else it is what it is
 * on every 6502, an instruction that locks the chip up. */
void cpu_trap(uint8_t n)
{
    uint16_t at = (uint16_t)(cpu.pc - 2);
    if (at >= 0xA000 && at < 0xC000 && !(pia_portb() & 2) && cart_start() >= 0xC000 &&
        basic_rom[at - 0xA000] == 0x02 && basic_rom[at - 0xA000 + 1] == n) {
        basic_trap(n);
        return;
    }
    if (at >= 0xC000 && (at < 0xD000 || at >= 0xD800) &&
        xos_rom[at - 0xC000] == 0x02 && xos_rom[at - 0xC000 + 1] == n) {
        xos_trap(n);
        if (mapped_cart != cart_start())
            machine_map();
        return;
    }
    cpu.jammed = 1;
    cpu.pc = at;
}

void machine_hw_reset(void)
{
    pia_reset();
    antic_reset();
    gtia_reset();
    pokey_reset();
    sio_reset();
    mapped_cart = -1;
    machine_map();
}

/* ---- time ------------------------------------------------------------------- */

uint32_t mach_clock, mach_next = 1;
static uint32_t event_next;                 /* when the next event is due */
static struct { uint32_t when; void (*fn)(void); } event[EV_COUNT];

void mach_reschedule(void)
{
    mach_next = (int32_t)(event_next - antic_next) < 0 ? event_next : antic_next;
    if ((int32_t)(mach_next - mach_clock) <= 0)
        mach_next = mach_clock + 1;
}

static void find_event(void)
{
    event_next = mach_clock + 0x10000000;
    for (int i = 0; i < EV_COUNT; i++)
        if (event[i].fn && (int32_t)(event[i].when - event_next) < 0)
            event_next = event[i].when;
}

void mach_schedule(int ev, uint32_t when, void (*fn)(void))
{
    event[ev].when = when;
    event[ev].fn = fn;
    if ((int32_t)(when - event_next) < 0) {
        event_next = when;
        mach_reschedule();
    }
}

void mach_cancel(int ev)
{
    event[ev].fn = 0;
}

static void run_events(void)
{
    for (int i = 0; i < EV_COUNT; i++)
        if (event[i].fn && (int32_t)(mach_clock - event[i].when) >= 0) {
            void (*fn)(void) = event[i].fn;
            event[i].fn = 0;
            fn();
        }
    find_event();
}

int machine_line(void)    { return antic_line; }
int machine_cycle_x(void) { return (int)(mach_clock - antic_line_clock); }

/* The start of a cycle in which something happens; 1 if ANTIC takes the bus. */
static int busy_cycle(void)
{
    int taken = 0;
    if ((int32_t)(mach_clock - event_next) >= 0)
        run_events();
    if (mach_clock == antic_next)
        taken = antic_cycle();
    mach_reschedule();
    return taken;
}

static int next_cycle(void)
{
    return ++mach_clock == mach_next && busy_cycle();
}

/* A read waits while ANTIC has the bus, and while WSYNC holds RDY low. In
 * the second case the CPU repeats the read, and if it is the last cycle of
 * the instruction it goes on looking at its interrupt lines. */
void mach_wait_read(uint16_t a, int last)
{
    int taken = busy_cycle();
    while (taken || antic_rdy_low) {
        if (!taken) {
            if (last && cpu_interrupted())
                cpu.service = 1;
            if (mach_rd[a >> 8])
                mach_bus = mach_rd[a >> 8][a & 0xFF];
            mach_clock = mach_next - 1;     /* nothing changes until then */
        }
        taken = next_cycle();
    }
}

/* A write waits for ANTIC only. */
void mach_wait_write(void)
{
    int taken = busy_cycle();
    while (taken)
        taken = next_cycle();
}

/* ---- keyboard: POKEY has the queue -------------------------------------------- */

void machine_key(int code)     { pokey_key(code); }
void machine_break(void)       { pokey_break(); }
int  machine_key_pending(void) { return pokey_key_pending(); }

/* ---- frames ----------------------------------------------------------------- */

static kjmp_buf top;                        /* the main loop, reached from anywhere */
enum { TOP_RESET = 1, TOP_POWER, TOP_GO_ON };
static int frames_done;
static int inserted;                        /* a program medium is in: BASIC's RAM is saved */

#ifdef HOST_SIM
void sim_machine_frame(void);
#endif

static void wait_frame(void)
{
#ifdef HOST_SIM
    sim_machine_frame();
#else
    static uint32_t next, rem;
    while (kbd_paused())                    /* F9: stand still, until RESET or F9 */
        cpu_sti_hlt();
    if (kbd_turbo()) {                      /* F10: no waiting */
        next = timer_us();
        return;
    }
    /* a frame is 312 (NTSC 262) lines of 114 cycles at 1773447 (1789773)
     * Hz: 20055.9 (16688.2) microseconds; the remainder is carried on */
    uint32_t now = timer_us(), hz = ntsc ? 1789773 : 1773447;
    if ((int32_t)(now - next) > 100000 || (int32_t)(next - now) > 100000)
        next = now;                         /* far off: don't try to catch up */
    uint64_t t = (uint64_t)(ntsc ? 262 * 114 : 312 * 114) * 1000000u + rem;
    next += (uint32_t)(t / hz);
    rem = (uint32_t)(t % hz);
    while ((int32_t)(timer_us() - next) < 0)
        cpu_sti_hlt();
#endif
}

/* The beam has left the picture: show it, wait, look at the keyboard. */
static void frame_end(void)
{
    frames_done = antic_frames;
    video_machine_border(gtia_border);
    wait_frame();
    int r = kbd_take_reset();
    if (r == 1)
        klongjmp(top, TOP_RESET);
    if (r)
        machine_stop(MACHINE_POWER);
    pokey_frame();
    pack_service();                     /* changes to the disk pack are written back */
    menu_frame();                       /* what the menu types for BASIC */
    if (kbd_take_menu())
        menu_run();                     /* F12: the machine stands still meanwhile */
}

static void step(void)
{
    cpu_step();
    if (antic_frames != frames_done)
        frame_end();
}

/* The program is over (it went back to DOS, or Shift+F5). A medium is
 * taken out and BASIC's RAM comes back for a warm start; with none in, a
 * return to DOS is a RESET and Shift+F5 switches the machine off and on. */
void machine_stop(int reason)
{
    if (inserted) {
        inserted = 0;
        cart_remove();                      /* a cartridge is a medium too: it comes out */
        memcpy(vmem, saved_ram, sizeof vmem);
        xos_medium(-1, 0, 0, 1);
        klongjmp(top, TOP_RESET);
    }
    klongjmp(top, reason == MACHINE_POWER ? TOP_POWER : TOP_RESET);
}

void machine_reset(int how)
{
    klongjmp(top, how == 1 ? TOP_RESET : TOP_POWER);
}

/* ---- C code that lets 6502 code run ------------------------------------------ */

/* One of these for every place where C code waits for 6502 code to come
 * back, the innermost first. */
static struct parked {
    uint16_t pc;                            /* where the CPU stands ... */
    uint8_t s;                              /* ... and its stack pointer there */
    struct parked *outer;
    kjmp_buf again;
} *parked;

static int depth;
#define MAX_DEPTH 16

/* Run 6502 code until it returns to where the CPU was parked. If it throws
 * the return address away instead (S is higher than it was), it will never
 * come back, and C code that still has a place on the 6502's stack, or the
 * main loop, takes over. */
static void run_back(uint16_t pc, uint8_t s)
{
    struct parked here;
    here.pc = pc;
    here.s = s;
    here.outer = parked;
    volatile int level = ++depth;
    if (ksetjmp(here.again))
        depth = level;
    parked = &here;
    while (cpu.pc != here.pc || cpu.s != here.s) {
        step();
        if ((int8_t)(cpu.s - here.s) > 0) {
            struct parked *p = here.outer;
            while (p && (int8_t)(cpu.s - p->s) > 0)
                p = p->outer;
            if (p)
                klongjmp(p->again, 1);
            klongjmp(top, TOP_GO_ON);
        }
    }
    parked = here.outer;
    depth = level - 1;
}

void machine_spend(uint32_t cycles)
{
    while (cycles) {
        if (cpu_interrupted() && depth < MAX_DEPTH) {
            uint16_t pc = cpu.pc;
            uint8_t s = cpu.s;
            cpu.service = 1;
            cpu_step();
            run_back(pc, s);
            continue;
        }
        uint32_t n = mach_next - mach_clock - 1;    /* cycles in which nothing happens */
        if (n >= cycles)
            n = cycles - 1;
        mach_clock += n;
        cpu_read(cpu.pc);
        cycles -= n + 1;
        if (antic_frames != frames_done)
            frame_end();
    }
}

/* args are pushed above the return address, the last one first (USR()) */
void machine_call_with(uint16_t addr, const uint8_t *args, int n)
{
    if (depth >= MAX_DEPTH)
        return;
    uint16_t pc = cpu.pc, ret = (uint16_t)(pc - 1);
    uint8_t s = cpu.s;
    cpu_push(ret >> 8);
    cpu_push(ret & 0xFF);
    for (int i = 0; i < n; i++)
        cpu_push(args[i]);
    cpu.pc = addr;
    run_back(pc, s);
}

void machine_call(uint16_t addr)
{
    machine_call_with(addr, 0, 0);
}

/* C code of the OS (the screen editor waiting for Ctrl+1, the printer...)
 * waits for the next frame. */
void machine_idle(void)
{
    int frame = antic_frames;
    while (antic_frames == frame)
        machine_spend(16);
}

void delay_ms(uint32_t ms)
{
    machine_spend(ms * 1773);
}

/* Is C code waiting for 6502 code at the moment? A trap that must not
 * grow the C stack (BASIC's, entered again by JMP $A000) leaves it first. */
int machine_nested(void)
{
    return depth;
}

int machine_has_medium(void)
{
    return inserted;
}

void machine_rerun(uint16_t pc)
{
    cpu.pc = pc;
    klongjmp(top, TOP_GO_ON);
}

/* Put a program medium in and switch the machine off and on. Does not
 * return: the power-on sequence starts the program like a real one would,
 * and when it ends machine_stop() brings BASIC back. */
int machine_run(const char *name, const uint8_t *data, uint32_t len, int with_basic)
{
    int kind = xos_media_kind(name, data, len);
    if (kind < 0)
        return -1;
    if (!inserted)
        memcpy(saved_ram, vmem, sizeof vmem);
    inserted = 1;
    xos_medium(kind, data, len, with_basic);
    klongjmp(top, TOP_POWER);
}

/* The 65XE for ever. The first lines are power on and RESET: the chips are
 * reset and the CPU starts at the address in $FFFC, where the OS takes over. */
void machine_main(void)
{
    int r = ksetjmp(top);
    parked = 0;
    depth = 0;
    cpu.service = 0;
    if (r == 0 || r == TOP_POWER) {
        for (int i = 0; i < EV_COUNT; i++)
            mach_cancel(i);
        cart_remove();
        xos_power_on();
        sound_reset();
    }
    if (r != TOP_GO_ON) {
        machine_hw_reset();
        cpu_reset();
    }
    find_event();
    frames_done = antic_frames;
    for (;;)
        step();
}
