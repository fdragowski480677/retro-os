/*
 * boot.S - RETRO OS boot sector (the first 512 bytes of the disk).
 *
 * The BIOS loads this sector to 0x7C00 and jumps here in 16-bit real mode.
 * All it can do in 512 bytes is load the rest of the boot loader, stage 2
 * (STAGE2_SECTORS sectors from LBA 1, to 0x7E00), and jump to it; stage2.S
 * does the rest. Read errors stop here with a message.
 *
 * Assembled with GNU as (via gcc, so we get the C preprocessor) using
 * Intel syntax. GNU-as Intel-syntax gotcha: `mov si, label` LOADS FROM
 * memory at label; `mov si, offset label` loads the ADDRESS.
 */
#include "bootinfo.h"

    .intel_syntax noprefix
    .code16
    .section .text
    .global start

start:
    cli
    cld
    xor ax, ax
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov sp, 0x7C00               /* stack grows down below the boot sector */
    sti
    mov [boot_drive], dl         /* BIOS tells us which drive we booted from */

    mov si, offset dap
    mov ah, 0x42                 /* extended read (LBA) */
    int 0x13
    jc  boot_error
    mov dl, [boot_drive]
    jmp 0x7E00                   /* stage 2 */

boot_error:
    /* Still in the BIOS text mode, so the teletype service can print. */
    mov si, offset msg_error
1:  lodsb
    test al, al
    jz  2f
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp 1b
2:  cli
    hlt
    jmp 2b

dap:                             /* Disk Address Packet for INT 13h AH=42h */
    .byte 0x10, 0                /* size of packet, reserved */
    .word STAGE2_SECTORS         /* sectors */
    .word 0x7E00, 0              /* where: offset, segment */
    .quad 1                      /* from LBA 1 */

boot_drive:  .byte 0
msg_error:   .asciz "BOOT ERROR"

    .org 510
    .word 0xAA55                 /* boot signature */
