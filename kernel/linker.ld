/* The boot sector loads the flat kernel image to 0x10000 and jumps there.
 *
 *   0x10000   code and data, then buffers for ISA DMA (.bss.low)
 *   0x90000   top of the stack
 *   1 MiB     the disk pack (up to 15 MiB, loaded by the boot sector)
 *   16 MiB    everything else that starts out as zeros
 */
ENTRY(_start)

/* boot.S leaves BIOS memory info here (see boot/bootinfo.h) */
bootinfo = 0x500;

/* the boot sector, where the BIOS put it: ata.c finds the boot disk by it */
bootsector_at_7c00 = 0x7C00;

SECTIONS
{
    . = 0x10000;

    .text   : { *(.text.entry) *(.text .text.*) }
    .rodata : { *(.rodata .rodata.*) }
    .data   : { *(.data .data.*) }
    .lowbss (NOLOAD) : {
        __lowbss_start = .;
        *(.bss.low)
        __lowbss_end = .;
    }
    __kernel_end = .;
    ASSERT(__kernel_end <= 0x88000, "the kernel would run into its stack")

    . = 0x1000000;
    .bss (NOLOAD) : {
        __bss_start = .;
        *(.bss .bss.*) *(COMMON)
        __bss_end = .;
    }

    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
