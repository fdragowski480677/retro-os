; clock.asm - shows the frame counter RTCLOK (3 bytes, hex) at the top of
; the screen, written straight into screen memory: for measuring how fast
; the emulated machine runs against a real clock.
        .include "os.inc"

        .org $2000
start:  lda RTCLOK+2
.w:     cmp RTCLOK+2
        beq .w
        ldy #2
        lda RTCLOK
        jsr show
        lda RTCLOK+1
        jsr show
        lda RTCLOK+2
        jsr show
        jmp start

show:   pha                     ; A as two hex digits at (SAVMSC)+Y
        lsr a
        lsr a
        lsr a
        lsr a
        jsr .d
        pla
        and #15
.d:     tax
        lda digits,x
        sta (SAVMSC),y
        iny
        rts

digits: .screen "0123456789ABCDEF"
        .run start
