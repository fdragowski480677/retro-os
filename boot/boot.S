/*
 * boot.S - RETRO OS boot sector (the first 512 bytes of the disk).
 *
 * The BIOS loads this sector to 0x7C00 and jumps here in 16-bit real mode.
 * We:
 *   1. set up segments and a stack
 *   2. ask the BIOS how much memory there is (INT 15h, AX=E801h)
 *   3. load the kernel from disk to 0x10000 (INT 13h extended read)
 *   4. pick a screen: VESA 800x600 with 256 colours if the video card has
 *      it (the Atari picture is drawn 2x with a TV-like border), otherwise
 *      VGA mode 13h, 320x200
 *   5. enable the A20 line, load a GDT and switch to 32-bit protected mode
 *   6. jump to the kernel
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

#ifndef KERNEL_SECTORS
#error "KERNEL_SECTORS must be defined by the Makefile"
#endif

#define KERNEL_SEG   0x1000       /* kernel is loaded to 0x1000:0000 = 0x10000 */
#define CHUNK        64           /* sectors per BIOS read (32 KiB)          */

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

    /* --- memory size (INT 15h E801h) -------------------------------- */
    xor ecx, ecx
    xor edx, edx
    mov ax, 0xE801
    int 0x15
    jnc 1f
    xor ax, ax                   /* call failed: report 0 extra memory */
    xor bx, bx
    jmp 2f
1:  jcxz 2f                      /* some BIOSes answer in AX/BX only */
    mov ax, cx
    mov bx, dx
2:  movzx eax, ax
    movzx ebx, bx
    mov [BOOTINFO_ADDR + 0], eax /* KiB between 1 MiB and 16 MiB */
    mov [BOOTINFO_ADDR + 4], ebx /* 64 KiB blocks above 16 MiB   */

    /* --- load kernel: KERNEL_SECTORS starting at LBA 1 --------------- */
    mov word ptr [dap_segment], KERNEL_SEG
    mov dword ptr [dap_lba], 1
    mov di, KERNEL_SECTORS       /* sectors still to read */
load_loop:
    mov ax, CHUNK
    cmp di, ax
    jae 3f
    mov ax, di
3:  mov [dap_count], ax
    mov si, offset dap
    mov dl, [boot_drive]
    mov ah, 0x42                 /* extended read (LBA) */
    int 0x13
    jc  boot_error
    mov ax, [dap_count]
    sub di, ax
    add [dap_lba], ax
    shl ax, 5                    /* sectors * 512 / 16 = paragraphs */
    add [dap_segment], ax
    test di, di
    jnz load_loop

    /* --- video: VESA mode 0x103 = 800x600, 256 colours --------------- */
    mov ax, 0x4F01               /* get mode information into 0:VBEINFO_ADDR */
    mov cx, 0x103
    mov di, VBEINFO_ADDR
    int 0x10
    cmp ax, 0x004F
    jne 4f
    test byte ptr [VBEINFO_ADDR], 0x80        /* linear framebuffer available? */
    jz  4f
    cmp byte ptr [VBEINFO_ADDR + 0x19], 8     /* 8 bits per pixel? */
    jne 4f
    mov ax, 0x4F02               /* set mode 0x103 with linear framebuffer */
    mov bx, 0x4103
    int 0x10
    cmp ax, 0x004F
    jne 4f
    mov eax, [VBEINFO_ADDR + 0x28]            /* physical framebuffer address */
    mov [BOOTINFO_ADDR + 8], eax
    mov ax, [VBEINFO_ADDR + 0x10]             /* bytes per scan line */
    mov [BOOTINFO_ADDR + 12], ax
    mov ax, [VBEINFO_ADDR + 0x12]             /* width */
    mov [BOOTINFO_ADDR + 14], ax
    mov ax, [VBEINFO_ADDR + 0x14]             /* height */
    mov [BOOTINFO_ADDR + 16], ax
    jmp 5f
4:  mov ax, 0x0013               /* fallback: VGA 320x200 */
    int 0x10
    xor eax, eax
    mov [BOOTINFO_ADDR + 8], eax /* fb_addr = 0 means mode 13h */
5:

    /* --- A20 line: "fast A20" via system control port 0x92 ---------- */
    in  al, 0x92
    or  al, 2
    and al, 0xFE                 /* never write bit 0 - it resets the PC */
    out 0x92, al

    /* --- protected mode ---------------------------------------------- */
    cli
    lgdt [gdt_descriptor]
    mov eax, cr0
    or  eax, 1                   /* PE bit */
    mov cr0, eax
    jmp 0x08:pm_entry            /* far jump reloads CS with a 32-bit selector */

boot_error:
    /* Still in the BIOS text mode, so the teletype service can print. */
    mov si, offset msg_error
6:  lodsb
    test al, al
    jz  7f
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp 6b
7:  cli
    hlt
    jmp 7b

    .code32
pm_entry:
    mov ax, 0x10                 /* data selector */
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    mov esp, 0x90000
    mov eax, 0x10000             /* hello, kernel */
    jmp eax

/* ----------------------------------------------------------------------- */
    .align 8
gdt:
    .quad 0                      /* 0x00: null descriptor (required)          */
    .quad 0x00CF9A000000FFFF     /* 0x08: code, base 0, limit 4 GiB, ring 0   */
    .quad 0x00CF92000000FFFF     /* 0x10: data, base 0, limit 4 GiB, ring 0   */
gdt_end:

gdt_descriptor:
    .word gdt_end - gdt - 1
    .long gdt

dap:                             /* Disk Address Packet for INT 13h AH=42h */
    .byte 0x10, 0                /* size of packet, reserved */
dap_count:   .word 0
dap_offset:  .word 0
dap_segment: .word 0
dap_lba:     .quad 0

boot_drive:  .byte 0
msg_error:   .asciz "BOOT ERROR"

    .org 510
    .word 0xAA55                 /* boot signature */
