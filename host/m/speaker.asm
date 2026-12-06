; speaker.asm - a tone on the console speaker: the level changes every 16
; scan lines, and no interrupt comes in between. 15557 / 32 = 486 Hz.
        .include "os.inc"

CONSOL  = $D01F
WSYNC   = $D40A
NMIEN   = $D40E

        .org $2000
start:  sei
        lda #0
        sta NMIEN
        lda #8
tone:   sta CONSOL
        ldx #16
.wait:  sta WSYNC
        dex
        bne .wait
        eor #8
        jmp tone
        .run start
