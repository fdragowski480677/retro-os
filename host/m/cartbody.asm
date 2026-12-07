; cartbody.asm - the program of cart.asm (8K, $A000) and cart4k.asm (4K, $B000), which
; set CBASE: a cartridge window $A000-$BFFF whose end is $BFFF. The OS calls CARTINI ($BFFE),
; then, because bit 2 of $BFFD is set, jumps to CARTCS ($BFFA).
        .include "os.inc"

        .org CBASE
start:  jsr print
        .byte "CARTRIDGE STARTED", $9B, 0
        jsr print
        .byte "INIT CALLED ", 0
        lda $80
        jsr hex8
        jsr print
        .byte $9B, "RAMTOP ", 0
        lda $6A
        jsr hex8
        jsr print
        .byte $9B, "TRIG3 ", 0
        lda $D013
        jsr hex8
        lda #$9B
        jsr putc
.loop:  jmp .loop

init:   inc $80
        rts

        .include "print.inc"

        .org $BFFA
        .word start             ; CARTCS
        .byte 0                 ; a cartridge is present
        .byte 4                 ; start it
        .word init              ; CARTINI
