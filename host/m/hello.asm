; hello.asm - CIO through IOCB #0 (E:) and #1 (K:), then back to DOS.
        .include "os.inc"

        .org $2000
start:  jsr print
        .byte "HELLO FROM THE 6502", $9B, 0
        ldx #$10                ; OPEN #1,4,0,"K:"
        lda #3
        sta ICCOM,x
        lda #<kname
        sta ICBAL,x
        lda #>kname
        sta ICBAL+1,x
        lda #4
        sta ICAX1,x
        jsr CIOV
        tya
        jsr hex8
        jsr print
        .byte " OPENED, PRESS A KEY", $9B, 0
        ldx #$10                ; GET #1,K
        lda #7
        sta ICCOM,x
        lda #0
        sta ICBLL,x
        sta ICBLL+1,x
        jsr CIOV
        pha
        jsr print
        .byte "KEY=", 0
        pla
        jsr putc
        lda #$9B
        jsr putc
        jsr print
        .byte "PRESS ANOTHER KEY TO END", $9B, 0
        ldx #$10
        lda #7
        sta ICCOM,x
        jsr CIOV
        rts                     ; back to DOS: the disk menu

kname:  .byte "K:", $9B
        .include "print.inc"
        .run start
