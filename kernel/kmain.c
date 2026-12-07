/* kmain.c - power on.
 *
 * The PC's hardware is set up and then the 65XE is switched on: the 6502
 * starts at the reset vector, the OS in its ROM initialises itself and
 * starts the built-in BASIC like a cartridge, which prints READY. RESET
 * (F5) keeps the BASIC program; Shift+F5 is like switching the computer
 * off and on again. */
#include "arch.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "machine.h"
#include "pack.h"
#include "audio.h"
#include "video.h"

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
    machine_main();
}
