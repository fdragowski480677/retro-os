/*
 * entry.S - the very first kernel code. boot.S jumps to 0x10000, which
 * the linker script makes this _start. We are in 32-bit protected mode
 * with flat segments; all that's left is clearing .bss and calling C.
 */
#include "bootinfo.h"

    .intel_syntax noprefix
    .code32
    .section .text.entry
    .global _start

_start:
    mov esp, 0x90000            /* stack grows down from 576 KiB */
    cld
    xor eax, eax
    mov edi, offset __lowbss_start /* C expects uninitialised globals to be 0 */
    mov ecx, offset __lowbss_end
    sub ecx, edi
    rep stosb
    /* The rest of the zero-initialised data is above 16 MiB. With less
     * RAM than MIN_RAM_MB, clearing it would crash: say so instead. The
     * boot sector left the RAM above 16 MiB here, in 64 KiB blocks. */
    cmp dword ptr [bootinfo + 4], (MIN_RAM_MB - 16) * 16
    jae 2f
    call video_low_memory           /* does not return */
2:  xor eax, eax
    mov edi, offset __bss_start
    mov ecx, offset __bss_end
    sub ecx, edi
    rep stosb
    call kmain
1:  cli
    hlt
    jmp 1b
