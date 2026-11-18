/*
 * isr.S - low-level interrupt entry points.
 *
 * Each of the 48 stubs pushes an error code (a dummy 0 if the CPU didn't
 * push one) and its interrupt number, then jumps to isr_common, which
 * saves all registers and calls the C function isr_handler(struct regs *).
 */
    .intel_syntax noprefix
    .code32
    .text

.macro ISR_NOERR n
isr\n:
    push 0
    push \n
    jmp isr_common
.endm

.macro ISR_ERR n                /* the CPU already pushed an error code */
isr\n:
    push \n
    jmp isr_common
.endm

    ISR_NOERR 0
    ISR_NOERR 1
    ISR_NOERR 2
    ISR_NOERR 3
    ISR_NOERR 4
    ISR_NOERR 5
    ISR_NOERR 6
    ISR_NOERR 7
    ISR_ERR   8
    ISR_NOERR 9
    ISR_ERR   10
    ISR_ERR   11
    ISR_ERR   12
    ISR_ERR   13
    ISR_ERR   14
    ISR_NOERR 15
    ISR_NOERR 16
    ISR_ERR   17
    ISR_NOERR 18
    ISR_NOERR 19
    ISR_NOERR 20
    ISR_ERR   21
    ISR_NOERR 22
    ISR_NOERR 23
    ISR_NOERR 24
    ISR_NOERR 25
    ISR_NOERR 26
    ISR_NOERR 27
    ISR_NOERR 28
    ISR_ERR   29
    ISR_ERR   30
    ISR_NOERR 31
    .irp n, 32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    ISR_NOERR \n                /* hardware IRQ 0-15 */
    .endr

isr_common:
    pushad                      /* eax, ecx, edx, ebx, esp, ebp, esi, edi */
    push ds
    push es
    push fs
    push gs
    mov ax, 0x10                /* kernel data segment */
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    cld                         /* C code expects the direction flag clear */
    push esp                    /* argument: pointer to struct regs */
    call isr_handler
    add esp, 4
    pop gs
    pop fs
    pop es
    pop ds
    popad
    add esp, 8                  /* drop int_no and err_code */
    iretd

    .section .rodata
    .global isr_stub_table
isr_stub_table:
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34,35,36,37,38,39,40,41,42,43,44,45,46,47
    .long isr\n
    .endr
