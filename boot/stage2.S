/*
 * stage2.S - the second stage of the RETRO OS boot loader, at 0x7E00.
 *
 * The boot sector brings it in (STAGE2_SECTORS sectors, 2 KiB) with the BIOS
 * drive number in DL. In 16-bit real mode, where the BIOS can still be
 * asked things, it:
 *   1. asks how much memory there is (INT 15h, AX=E801h)
 *   2. loads the kernel from disk to 0x10000 (INT 13h extended read), and
 *      the disk pack (the program files of D1:) after it to 1 MiB, 32 KiB
 *      at a time through a buffer at 0x70000 (INT 15h AH=87h block move)
 *   3. picks the best screen mode the video card offers (see "video")
 *   4. enables the A20 line, loads a GDT and switches to 32-bit protected
 *      mode, and jumps to the kernel
 *
 * Build options (tools/mkimage.sh): CFG_BPP forces one colour depth (8, 15,
 * 16, 24 or 32; 0 = the best), CFG_MAXSCALE is how big the picture may be
 * made (a whole number of times, default 3).
 */
#include "bootinfo.h"

#ifndef KERNEL_SECTORS
#error "KERNEL_SECTORS must be defined by the Makefile"
#endif
#ifndef PACK_SECTORS
#define PACK_SECTORS 0
#endif
#ifndef CFG_BPP
#define CFG_BPP 0
#endif
#ifndef CFG_MAXSCALE
#define CFG_MAXSCALE 3
#endif

#define KERNEL_SEG    0x1000      /* kernel is loaded to 0x1000:0000 = 0x10000 */
#define CHUNK         64          /* sectors per BIOS read (32 KiB)          */
#define KERNEL_LBA    (1 + STAGE2_SECTORS)
#define PACK_LBA      (KERNEL_LBA + KERNEL_SECTORS)
#define VBECTRL_ADDR  0x800       /* 512-byte buffer for the VESA controller information */

#define PIC_W 384                 /* the machine's picture, in pixels (video.h) */
#define PIC_H 240

    .intel_syntax noprefix
    .code16
    .section .text
    .global stage2

stage2:
    mov [boot_drive], dl
    xor ax, ax
    mov ds, ax
    mov es, ax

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
    mov [BOOTINFO_ADDR + BI_EXT_KB], eax    /* KiB between 1 MiB and 16 MiB */
    mov [BOOTINFO_ADDR + BI_EXT_64K], ebx   /* 64 KiB blocks above 16 MiB   */
    mov dword ptr [BOOTINFO_ADDR + BI_PACK_LBA], PACK_LBA
    mov dword ptr [BOOTINFO_ADDR + BI_PACK_SECTORS], PACK_SECTORS

    /* --- load the kernel: KERNEL_SECTORS starting at KERNEL_LBA ------ */
    mov word ptr [dap_segment], KERNEL_SEG
    mov dword ptr [dap_lba], KERNEL_LBA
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

#if PACK_SECTORS > 0
    /* --- the disk pack: PACK_SECTORS more, to 1 MiB ------------------ */
    mov di, PACK_SECTORS
pack_loop:
    mov ax, CHUNK
    cmp di, ax
    jae 4f
    mov ax, di
4:  mov [dap_count], ax
    mov word ptr [dap_segment], 0x7000
    mov si, offset dap
    mov dl, [boot_drive]
    mov ah, 0x42
    int 0x13
    jc  boot_error
    mov cx, [dap_count]
    shl cx, 8                    /* sectors * 256 = words to move */
    xor ax, ax
    mov es, ax
    mov si, offset move_gdt
    mov ah, 0x87                 /* copy to extended memory */
    int 0x15
    jc  boot_error
    movzx eax, word ptr [dap_count]
    add [dap_lba], eax
    sub di, ax
    shl eax, 9
    add [move_dst + 2], eax      /* destination base += bytes (stays < 16 MiB) */
    test di, di
    jnz pack_loop
#endif

    /* --- video -------------------------------------------------------
     * Ask the VESA BIOS for every mode it has and keep the best. A mode
     * must be a graphics mode with a linear frame buffer, in a colour
     * depth we can draw (8 bits through the palette, or 15, 16, 24, 32 as
     * true colour), and the 384 x 240 picture must fit in it at least
     * once. The score is how many whole times it fits (at most
     * CFG_MAXSCALE) * 8, plus a preference for depths: 8 bits needs no
     * conversion, then 16, 32, 24, 15. Of equals the smaller screen wins
     * (less to write).
     */
    xor ax, ax
    mov es, ax
    mov di, VBECTRL_ADDR
    mov dword ptr [di], 0x32454256           /* "VBE2": we understand VBE 2 and 3 */
    mov ax, 0x4F00
    int 0x10
    cmp ax, 0x004F
    jne vga
    cmp dword ptr [VBECTRL_ADDR], 0x41534556 /* "VESA" */
    jne vga
    mov ax, [VBECTRL_ADDR + 14]              /* the list of modes: a far pointer */
    mov [list_off], ax
    mov ax, [VBECTRL_ADDR + 16]
    mov [list_seg], ax
    mov word ptr [best_mode], 0
    mov word ptr [best_score], 0
    mov dword ptr [best_area], 0

next_mode:
    mov si, [list_off]
    mov ax, [list_seg]
    mov fs, ax
    mov cx, fs:[si]
    add word ptr [list_off], 2
    cmp cx, 0xFFFF
    je  pick
    mov [cur_mode], cx
    xor ax, ax
    mov es, ax
    mov di, VBEINFO_ADDR
    mov ax, 0x4F01
    int 0x10
    cmp ax, 0x004F
    jne next_mode
    mov ax, [VBEINFO_ADDR]                   /* attributes: 0 supported, 4 graphics, 7 linear */
    and ax, 0x0091
    cmp ax, 0x0091
    jne next_mode

    /* colour depth: rank in bl, and the memory model must fit */
    movzx ax, byte ptr [VBEINFO_ADDR + 0x19]
    mov bx, offset depth_rank
5:  mov dl, [bx]
    test dl, dl
    jz  next_mode                            /* a depth we cannot draw */
    cmp dl, al
    je  6f
    add bx, 2
    jmp 5b
6:  mov bl, [bx + 1]                         /* the rank */
#if CFG_BPP
    cmp al, CFG_BPP
    jne next_mode
#endif
    mov dl, 6                                /* direct colour... */
    cmp al, 8
    jne 7f
    mov dl, 4                                /* ... or packed pixel for 8 bits */
7:  cmp dl, [VBEINFO_ADDR + 0x1B]
    jne next_mode

    /* how many times the picture fits */
    xor dx, dx
    mov ax, [VBEINFO_ADDR + 0x12]            /* width */
    mov cx, PIC_W
    div cx
    mov si, ax
    xor dx, dx
    mov ax, [VBEINFO_ADDR + 0x14]            /* height */
    mov cx, PIC_H
    div cx
    cmp ax, si
    jae 8f
    mov si, ax
8:  cmp si, CFG_MAXSCALE
    jbe 9f
    mov si, CFG_MAXSCALE
9:  test si, si
    jz  next_mode
    shl si, 3
    movzx bx, bl
    add si, bx                               /* the score */

    movzx eax, word ptr [VBEINFO_ADDR + 0x12]
    movzx edx, word ptr [VBEINFO_ADDR + 0x14]
    imul eax, edx                            /* the area, to choose between equals */
    cmp si, [best_score]
    ja  10f
    jb  next_mode
    cmp eax, [best_area]
    jae next_mode
10: mov [best_score], si
    mov [best_area], eax
    mov cx, [cur_mode]
    mov [best_mode], cx
    jmp next_mode

pick:
    mov cx, [best_mode]
    test cx, cx
    jz  vga
    xor ax, ax
    mov es, ax
    mov di, VBEINFO_ADDR
    mov ax, 0x4F01                           /* its details again, for the kernel */
    int 0x10
    mov bx, [best_mode]
    or  bx, 0x4000                           /* with the linear frame buffer */
    mov ax, 0x4F02
    int 0x10
    cmp ax, 0x004F
    jne vga
    mov eax, [VBEINFO_ADDR + 0x28]           /* physical frame buffer address */
    mov [BOOTINFO_ADDR + BI_FB_ADDR], eax
    mov ax, [VBEINFO_ADDR + 0x10]            /* bytes per scan line */
    cmp word ptr [VBECTRL_ADDR + 4], 0x0300  /* VBE 3 has one for the linear modes */
    jb  11f
    cmp word ptr [VBEINFO_ADDR + 0x32], 0
    je  11f
    mov ax, [VBEINFO_ADDR + 0x32]
11: mov [BOOTINFO_ADDR + BI_FB_PITCH], ax
    mov ax, [VBEINFO_ADDR + 0x12]
    mov [BOOTINFO_ADDR + BI_FB_WIDTH], ax
    mov ax, [VBEINFO_ADDR + 0x14]
    mov [BOOTINFO_ADDR + BI_FB_HEIGHT], ax
    mov al, [VBEINFO_ADDR + 0x19]
    mov [BOOTINFO_ADDR + BI_FB_BPP], al
    mov ax, [VBEINFO_ADDR + 0x1F]            /* red size, position */
    mov [BOOTINFO_ADDR + BI_RED], ax
    mov ax, [VBEINFO_ADDR + 0x21]            /* green */
    mov [BOOTINFO_ADDR + BI_GREEN], ax
    mov ax, [VBEINFO_ADDR + 0x23]            /* blue */
    mov [BOOTINFO_ADDR + BI_BLUE], ax
    jmp video_done

vga:                             /* no VESA: VGA mode 13h, 320 x 200, 256 colours */
    mov ax, 0x0013
    int 0x10
    xor eax, eax
    mov [BOOTINFO_ADDR + BI_FB_ADDR], eax    /* fb_addr = 0 means mode 13h */
    mov word ptr [BOOTINFO_ADDR + BI_FB_PITCH], 320
    mov word ptr [BOOTINFO_ADDR + BI_FB_WIDTH], 320
    mov word ptr [BOOTINFO_ADDR + BI_FB_HEIGHT], 200
    mov byte ptr [BOOTINFO_ADDR + BI_FB_BPP], 8
video_done:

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
12: lodsb
    test al, al
    jz  13f
    mov ah, 0x0E
    mov bx, 0x0007
    int 0x10
    jmp 12b
13: cli
    hlt
    jmp 13b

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

#if PACK_SECTORS > 0
move_gdt:                        /* for INT 15h AH=87h */
    .quad 0, 0                   /* the BIOS uses these */
    .word 0xFFFF, 0x0000         /* source: limit, base 0x070000 */
    .byte 0x07, 0x93
    .word 0
move_dst:
    .word 0xFFFF, 0x0000         /* destination: limit, base 0x100000 */
    .byte 0x10, 0x93
    .word 0
    .quad 0, 0                   /* the BIOS uses these */
#endif

/* colour depths we can draw, and how much we like them: depth, rank */
depth_rank:
    .byte 8, 4,  16, 3,  32, 2,  24, 1,  15, 0,  0

list_off:    .word 0
list_seg:    .word 0
cur_mode:    .word 0
best_mode:   .word 0
best_score:  .word 0
best_area:   .long 0
boot_drive:  .byte 0
msg_error:   .asciz "BOOT ERROR 2"
