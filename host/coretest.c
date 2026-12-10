/* coretest.c - the services that C code in a ROM trap has: machine_spend()
 * and machine_call(), interrupts and traps inside them, handlers that never
 * come back, RESET. It is an "OS" of its own: the ROM has a trap stub for
 * every test, and a small 6502 program in RAM calls them one after another. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "antic.h"
#include "arch.h"
#include "atari.h"
#include "cpu6502.h"
#include "keyboard.h"
#include "machine.h"
#include "video.h"
#include "xos.h"

/* ---- what the machine needs from its surroundings ---------------------------- */

uint8_t sim_framebuffer[800 * 600];
uint8_t xos_rom[0x4000];
void sim_kbd_init(void);
void sim_request_reset(int how);
static uint32_t ms;

uint32_t timer_ticks(void)                { return ms; }
void outb(uint16_t port, uint8_t v)       { (void)port; (void)v; }
uint8_t inb(uint16_t port)                { (void)port; return 0; }
void kbd_update_leds(void)                {}

static int frames, reset_in = -1;
/* the sound card the menu asks about: none */
const char *audio_name(void) { return 0; }
void audio_set_volume(int level) { (void)level; }
int  audio_get_volume(void) { return 10; }
void audio_set_paused(int on) { (void)on; }

void sim_machine_frame(void)
{
    ms += 20;
    frames++;
    if (reset_in >= 0 && reset_in-- == 0)
        sim_request_reset(1);
    if (frames > 2000) {
        printf("FAIL: coretest does not end\n");
        exit(1);
    }
}

/* ---- checks -------------------------------------------------------------------- */

static int checks, bad;
static void expect(const char *what, long got, long want)
{
    checks++;
    if (got != want) {
        bad++;
        printf("FAIL: %s: got %ld, expected %ld\n", what, got, want);
    }
}

#define STACK_LEVEL() ((char *)__builtin_frame_address(0))

/* ---- the program ----------------------------------------------------------------- */

enum { T_SPEND = 1, T_VBI, T_CALL, T_NESTED, T_INNER, T_LOST_IRQ, T_LOST_CALL, T_OUTER,
       T_POPPER, T_AFTER, T_WAIT_RESET, T_STOP, T_END, T_RESET, T_AGAIN };
#define STUB(t) (0xC000 + 4 * (t))          /* $02 nn RTS */

static uint16_t at;
static void put(int n, const uint8_t *b)    { memcpy(vmem + at, b, (size_t)n); at = (uint16_t)(at + n); }
#define PUT(...) do { const uint8_t b_[] = { __VA_ARGS__ }; put(sizeof b_, b_); } while (0)
#define LO(w) ((uint8_t)(w))
#define HI(w) ((uint8_t)((w) >> 8))
#define JSR(w) 0x20, LO(w), HI(w)
#define JMP(w) 0x4C, LO(w), HI(w)

#define MAIN   0x2000
#define VBI    0x3000       /* counts in $80 */
#define SUB    0x3100       /* counts in $81 */
#define VBI2   0x3200       /* calls a trap */
#define IRQ    0x3300       /* throws everything away and goes to AFTER1 */
#define AFTER1 0x3400
#define QUITS  0x3500       /* a subroutine that never returns: goes to AFTER2 */
#define AFTER2 0x3600
#define SUB2   0x3700       /* calls T_POPPER, then counts in $82 */
#define POPS   0x3800       /* throws its own return address away */
#define LOOP   0x3900
#define STOPS  0x3A00
#define BACK   0x3B00       /* jumps back to the trap T_AGAIN */

static void build(void)
{
    memset(xos_rom, 0, sizeof xos_rom);
    for (int t = T_SPEND; t <= T_AGAIN; t++) {
        xos_rom[STUB(t) - 0xC000] = 0x02;
        xos_rom[STUB(t) - 0xC000 + 1] = (uint8_t)t;
        xos_rom[STUB(t) - 0xC000 + 2] = 0x60;
    }
    xos_rom[0x3FFA] = 0x00; xos_rom[0x3FFB] = 0xC1;      /* NMI: JMP ($0222) */
    xos_rom[0x3FFC] = STUB(T_RESET) & 0xFF; xos_rom[0x3FFD] = STUB(T_RESET) >> 8;
    xos_rom[0x0100] = 0x6C; xos_rom[0x0101] = 0x22; xos_rom[0x0102] = 0x02;
    xos_rom[0x3FFE] = 0x00; xos_rom[0x3FFF] = 0x33;      /* IRQ: $3300 */
    at = MAIN;
    PUT(JSR(STUB(T_SPEND)), JSR(STUB(T_VBI)), JSR(STUB(T_CALL)), JSR(STUB(T_NESTED)),
        JSR(STUB(T_AGAIN)), JSR(STUB(T_LOST_IRQ)), JMP(MAIN));
    at = VBI;    PUT(0x48, 0x8A, 0x48, 0xE6, 0x80, 0xA9, 0x55, 0xA2, 0x66, 0x68, 0xAA, 0x68, 0x40);
    at = SUB;    PUT(0xE6, 0x81, 0x60);
    at = VBI2;   PUT(0x48, 0x8A, 0x48, 0x98, 0x48, JSR(STUB(T_INNER)), 0xE6, 0x80,
                     0x68, 0xA8, 0x68, 0xAA, 0x68, 0x40);
    at = IRQ;    PUT(0xA9, 0x00, 0x8D, 0x0E, 0xD2,       /* IRQEN = 0 */
                     0x68, 0x68, 0x68, 0x68, 0x68, JMP(AFTER1));
    at = AFTER1; PUT(0xE6, 0x83, JSR(STUB(T_AFTER)), JSR(STUB(T_LOST_CALL)), JMP(AFTER1));
    at = QUITS;  PUT(0xA2, 0xFF, 0x9A, JMP(AFTER2));
    at = AFTER2; PUT(0xE6, 0x83, JSR(STUB(T_AFTER)), JSR(STUB(T_OUTER)),
                     JSR(STUB(T_WAIT_RESET)), JMP(AFTER2));
    at = SUB2;   PUT(JSR(STUB(T_POPPER)), 0xE6, 0x82, 0x60);
    at = POPS;   PUT(0x68, 0x68, 0x60);
    at = LOOP;   PUT(JMP(LOOP));
    at = STOPS;  PUT(JSR(STUB(T_END)), JMP(LOOP));
    at = BACK;   PUT(JMP(STUB(T_AGAIN)));
}

static char *top_level;
static int warm_starts, inner_level, popper_came_back, powered, again;
static char *again_level;
static uint8_t again_s;

static void set_vbi(uint16_t a, int on)
{
    pokew_raw(0x0222, a);
    bus_write(0xD40E, on ? 0x40 : 0);
}

void xos_trap(uint8_t n)
{
    uint16_t pc = cpu.pc;
    uint8_t s = cpu.s;
    uint32_t t = mach_clock;
    int f = frames, line;
    switch (n) {
    case T_SPEND:
        top_level = STACK_LEVEL();
        while (machine_cycle_x() < 60)
            machine_spend(1);
        line = machine_line();
        t = mach_clock;
        machine_spend(105 * 10);                /* a line has 9 refresh cycles */
        expect("ten lines of CPU cycles", (long)(mach_clock - t), 1140);
        expect("... are ten lines", machine_line() - line, 10);
        t = mach_clock;
        machine_spend(0);
        expect("no time at all", (long)(mach_clock - t), 0);
        break;
    case T_VBI:
        set_vbi(VBI, 1);
        cpu.a = 1, cpu.x = 2, cpu.y = 3;
        while (frames < f + 5)
            machine_spend(1000);
        machine_spend(100);
        expect("five VBIs while C code waits", vmem[0x80], 5);
        expect("registers as they were", cpu.a * 65536 + cpu.x * 256 + cpu.y, 0x010203);
        expect("PC and S too", cpu.pc * 256 + cpu.s, pc * 256 + s);
        machine_idle();
        machine_spend(100);
        expect("machine_idle() waits for one frame", vmem[0x80], 6);
        set_vbi(VBI, 0);
        break;
    case T_CALL:
        machine_call(SUB);
        machine_call(SUB);
        expect("machine_call", vmem[0x81], 2);
        expect("it comes back to the same place", cpu.pc * 256 + cpu.s, pc * 256 + s);
        break;
    case T_NESTED:                              /* VBI -> trap -> call -> 6502 code */
        vmem[0x80] = vmem[0x81] = 0;
        set_vbi(VBI2, 1);
        while (frames < f + 3)
            machine_spend(5000);
        machine_spend(20000);
        set_vbi(VBI2, 0);
        expect("traps in an interrupt handler", inner_level, 3);
        expect("which called 6502 code", vmem[0x81], 3);
        expect("and returned", vmem[0x80], 3);
        expect("to the same place", cpu.pc * 256 + cpu.s, pc * 256 + s);
        break;
    case T_INNER:
        inner_level++;
        machine_spend(3000);
        machine_call(SUB);
        break;
    case T_LOST_IRQ:
        set_vbi(VBI, 0);
        cpu.p &= ~FLAG_I;
        bus_write(0xD20F, 3);
        bus_write(0xD200, 200);                 /* timer 1 interrupts soon */
        bus_write(0xD208, 0);
        bus_write(0xD20E, 1);
        bus_write(0xD209, 0);
        machine_spend(1000000);
        expect("a handler that never returns", 1, 0);
        break;
    case T_LOST_CALL:
        machine_call(QUITS);
        expect("a subroutine that never returns", 1, 0);
        break;
    case T_AFTER:
        expect("the C code it interrupted is gone", STACK_LEVEL() == top_level, 1);
        break;
    case T_OUTER:
        machine_call(SUB2);
        expect("the outer call goes on", vmem[0x82], 1);
        expect("the inner one is gone", popper_came_back, 0);
        expect("same place", cpu.pc * 256 + cpu.s, pc * 256 + s);
        break;
    case T_POPPER:
        machine_call(POPS);
        popper_came_back++;
        break;
    case T_WAIT_RESET:
        expect("two handlers went their own way", vmem[0x83], 2);
        reset_in = 3;
        machine_call(LOOP);
        expect("RESET gets out of an endless loop", 1, 0);
        break;
    case T_AGAIN:                               /* BASIC's trap, entered again by a JMP */
        if (machine_nested())
            machine_rerun((uint16_t)(pc - 2));
        if (!again++) {
            again_level = STACK_LEVEL();
            again_s = s;
        }
        expect("entered again without growing the C stack", labs(STACK_LEVEL() - again_level) < 64, 1);
        if (again < 100)
            machine_call(BACK);
        expect("the 100th time", again, 100);
        cpu.s = again_s;                        /* the returns that never came */
        break;
    case T_END:                                 /* from inside a call inside a spend */
        expect("one warm start", warm_starts, 1);
        printf("coretest: %d checks, %d failed\n", checks, bad);
        exit(bad != 0);
    case T_RESET:
        if (!powered) {                         /* power on */
            powered = 1;
            cpu.s = 0xFF;
            cpu.pc = MAIN;
            break;
        }
        warm_starts++;
        expect("after RESET the C code is gone", labs(STACK_LEVEL() - top_level) < 1024, 1);
        cpu.s = 0xFF;
        cpu.pc = LOOP;
        machine_call(STOPS);
        expect("the end is reached", 1, 0);
        break;
    default:
        expect("unknown trap", n, 0);
        exit(1);
    }
}

int xos_media_kind(const char *name, const uint8_t *data, uint32_t len)
{
    (void)name; (void)data; (void)len;
    return 0;
}

void xos_medium(int kind, const uint8_t *data, uint32_t len, int with_basic)
{
    (void)kind; (void)data; (void)len; (void)with_basic;
}

void xos_power_on(void)
{
    memset(vmem, 0, 65536);
    build();
}

int main(void)
{
    sim_kbd_init();
    video_init();
    machine_main();
}
