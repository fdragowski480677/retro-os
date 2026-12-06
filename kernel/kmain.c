/* kmain.c - power on, RESET and the hand-over to BASIC.
 *
 * Like a 65XE with no disk drive: the OS initialises itself, opens the
 * screen editor and starts the built-in BASIC, which prints READY.
 * RESET (F5) keeps the BASIC program; Shift+F5 is like switching the
 * computer off and on again. */
#include "arch.h"
#include "basic.h"
#include "cio.h"
#include "idt.h"
#include "io.h"
#include "kjmp.h"
#include "keyboard.h"
#include "memmap.h"
#include "pack.h"
#include "audio.h"
#include "video.h"

static kjmp_buf restart;

static void fpu_init(void)
{
    uint32_t cr0;
    __asm__ volatile ("mov %%cr0, %0" : "=r"(cr0));
    cr0 &= ~(1u << 2);                  /* EM: FPU instructions are not emulated */
    cr0 |= (1u << 1) | (1u << 5);       /* MP, NE */
    __asm__ volatile ("mov %0, %%cr0" : : "r"(cr0));
    __asm__ volatile ("fninit");
}

void kmain(void)
{
    fpu_init();
    video_init();
    idt_init();
    timer_init();
    kbd_init();
    pack_init();                        /* the program files of D1: */
    audio_init();                       /* a sound card, if there is one */
    cpu_sti();

    int how = ksetjmp(restart);         /* 0 = power on, 1 = RESET, 2 = cold start */
    cpu_sti();
    if (how == 1)
        memmap_warm();
    else
        memmap_cold();
    cio_reset();                        /* IOCB #0 = E:, GRAPHICS 0 */
    if (how == 1)
        basic_warm();
    else
        basic_cold();
}

void os_reset(int how)
{
    klongjmp(restart, how == 1 ? 1 : 2);
}

void os_check_reset(void)
{
    int r = kbd_take_reset();
    if (r)
        os_reset(r);
}
