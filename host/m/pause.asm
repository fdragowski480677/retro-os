; pause.asm - prints for ever; when a character took long because the screen
; was stopped with Ctrl+1 meanwhile, it says so. The clock has to run on while
; the screen editor (C code) waits.
        .include "os.inc"

T       = $80

        .org $2000
start:  lda RTCLOK+2
        sta T
        lda #'.'
        jsr putc
        lda RTCLOK+2
        sec
        sbc T
        cmp #40
        bcc start
        jsr print
        .byte $9B, "STOPPED", $9B, 0
halt:   jmp halt

        .include "print.inc"
        .run start
