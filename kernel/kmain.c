/* kmain.c - where the C part of the kernel starts (called from entry.S). */
#include "arch.h"
#include "editor.h"
#include "idt.h"
#include "io.h"
#include "keyboard.h"
#include "memmap.h"
#include "shell.h"
#include "video.h"

void kmain(void)
{
    memmap_init();          /* default colours, margins, CAPS on    */
    video_init();           /* palette + clear the screen           */
    memmap_apply_colors();
    e_init();               /* screen editor: empty screen, cursor  */
    idt_init();             /* interrupts: exceptions + PIC remap   */
    timer_init();           /* IRQ 0: 1000 Hz                       */
    kbd_init();             /* IRQ 1: keyboard                      */
    cpu_sti();              /* let the interrupts in                */
    shell_run();            /* never returns                        */
}

void system_reboot(void)
{
    cpu_cli();
    for (int i = 0; i < 100000 && (inb(0x64) & 2); i++)
        ;
    outb(0x64, 0xFE);       /* keyboard controller: pulse the CPU reset line */

    /* If that didn't work: load an empty IDT and cause an interrupt.
     * The CPU can't handle it, triple-faults, and resets. */
    struct { uint16_t limit; uint32_t base; } __attribute__((packed)) none = { 0, 0 };
    __asm__ volatile ("lidt %0; int3" : : "m"(none));
    for (;;)
        __asm__ volatile ("hlt");
}
