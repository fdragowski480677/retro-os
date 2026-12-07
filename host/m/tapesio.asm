; tapesio.asm - the cassette through SIOV, device $60: read the first two
; records of the tape (128 bytes each) and show their status and first bytes.
        .include "os.inc"
BUF     = $0600

        .org $2000
start:  jsr rec
        jsr rec
        jsr print
        .byte "END", $9B, 0
hang:   jmp hang

rec:    lda #$60
        sta DDEVIC
        lda #1
        sta DUNIT
        lda #'R'
        sta DCOMND
        lda #$40
        sta DSTATS
        lda #<BUF
        sta DBUFLO
        lda #>BUF
        sta DBUFLO+1
        lda #128
        sta DBYTLO
        lda #0
        sta DBYTLO+1
        jsr SIOV
        sty $82
        jsr print
        .byte "ST ", 0
        lda $82
        jsr hex8
        jsr print
        .byte " DATA ", 0
        lda BUF
        jsr hex8
        lda BUF+1
        jsr hex8
        lda BUF+127
        jsr hex8
        lda #$9B
        jmp putc

        .include "print.inc"
        .run start
