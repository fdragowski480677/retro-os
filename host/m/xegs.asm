; xegs.asm - the fixed (last) bank of a 32K XEGS cartridge. Banks 0-2
; appear at $8000-$9FFF when their number is written to $D500; host/mtest.sh
; fills each with its own number. The program prints what it finds.
        .include "os.inc"

        .org $A000
start:  jsr print
        .byte "XEGS BANKS:", 0
        ldx #0
.b:     stx $D500
        lda $8000
        stx $80
        jsr hex8
        ldx $80
        lda #' '
        jsr putc
        ldx $80
        inx
        cpx #3
        bne .b
        lda #$9B
        jsr putc
.loop:  jmp .loop

init:   rts
        .include "print.inc"

        .org $BFFA
        .word start
        .byte 0, 4
        .word init
