/*
 * entry.S - the very first kernel code. boot.S jumps to 0x10000, which
 * the linker script makes this _start. We are in 32-bit protected mode
 * with flat segments; all that's left is clearing .bss and calling C.
 */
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
    mov edi, offset __bss_start
    mov ecx, offset __bss_end
    sub ecx, edi
    rep stosb
    call kmain
1:  cli
    hlt
    jmp 1b
