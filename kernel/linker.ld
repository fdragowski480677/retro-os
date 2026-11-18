/* The boot sector loads the flat kernel image to 0x10000 and jumps there. */
ENTRY(_start)

/* boot.S leaves BIOS memory info here (see boot/bootinfo.h) */
bootinfo = 0x500;

SECTIONS
{
    . = 0x10000;

    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .bss    : {
        __bss_start = .;
        *(.bss .bss.*) *(COMMON)
        __bss_end = .;
    }
    __kernel_end = .;

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
