; sound.asm - two tones from the 6502 (channel 1: 64 kHz / 2 / 122 =
; 260 Hz for 50 frames, then 520 Hz).
        .include "os.inc"

        .org $2000
start:  lda #0
        sta AUDCTL
        lda #121
        sta AUDF1
        lda #$AF
        sta AUDC1
        ldx #50
.f:     lda RTCLOK+2
.w:     cmp RTCLOK+2
        beq .w
        dex
        bne .f
        lda #60
        sta AUDF1
.e:     jmp .e
        .run start
