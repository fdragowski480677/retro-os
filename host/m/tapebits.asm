; tapebits.asm - the cassette recorder as a program that reads POKEY itself
; sees it: with the motor on (PIA CA2 low) the tape's bytes arrive as 600
; baud frames. The program sets POKEY up like the OS does for the cassette
; (AUDF3/4 = $05CC, asynchronous receive), starts the motor, reads 12 bytes
; with the serial input IRQ flag, prints them, and says how many frames
; (1/50 s) passed between the 2nd byte and the 12th: ten bytes at 600 baud
; are 100 bit times, 0.167 s, which is 8 or 9 frames.
        .include "os.inc"

SKCTL   = $D20F
SERIN   = $D20D
AUDF3   = $D204
AUDF4   = $D206
PACTL   = $D302
BUF     = $0600

        .org $2000
start:  sei
        lda #$28                ; channel 3 at 1.79 MHz, 4 clocked by 3: 16 bits
        sta AUDCTL
        lda #$CC
        sta AUDF3
        lda #$05
        sta AUDF4
        lda #0
        sta SKCTL               ; reset the serial port ...
        lda #$13                ; ... asynchronous receive
        sta SKCTL
        lda #0                  ; the serial input interrupt must be enabled for
        sta IRQEN               ; its flag to show in IRQST
        lda #$20
        sta IRQEN
        lda #$34                ; PACTL: CA2 low, the motor runs
        sta PACTL
        ldx #0
next:   lda IRQST               ; bit 5 low: a byte has come
        and #$20
        bne next
        lda SERIN
        sta BUF,x
        lda RTCLOK+2            ; the frame counter, as it was for this byte
        sta BUF+32,x
        lda #0                  ; clear the flag, and let it set again
        sta IRQEN
        lda #$20
        sta IRQEN
        inx
        cpx #12
        bne next
        lda #$3C                ; the motor stops
        sta PACTL
        cli
        lda #0
        sta $CD                 ; (CIO uses X and Y, so the index lives in page zero)
show:   ldx $CD
        lda BUF,x
        jsr hex8
        lda #' '
        jsr putc
        inc $CD
        lda $CD
        cmp #12
        bne show
        lda #$9B
        jsr putc
        jsr print
        .byte "SPAN ", 0
        lda BUF+32+11
        sec
        sbc BUF+32+1
        jsr hex8
        lda #$9B
        jsr putc
hang:   jmp hang

        .include "print.inc"
        .run start
