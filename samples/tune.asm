; tune.asm - LITTLE TUNE, a sound demo for the RETRO OS 6502 machine.
;
; An eight-bar tune of my own on three of POKEY's four voices: the melody
; (a pure tone, volume dying away like a plucked string), a bass line, and a
; hi-hat made of noise (the 17-bit polynomial counter). The background colour
; pulses with the melody. It loops for ever; you need a sound card for the
; full effect - the PC speaker only plays the melody.
;
; Shows off: AUDF/AUDC registers, the different "distortions" (pure tone and
; noise), volume envelopes done by hand once per frame, and talking to the
; screen through CIO.
;
; Build: tools/asm6502.py samples/tune.asm -o TUNE.XEX

CIOV    = $E456
RTCLOK  = $12
COLOR4  = $02C8
ICCOM   = $0342
ICBAL   = $0344
ICBLL   = $0348
AUDF1   = $D200
AUDC1   = $D201
AUDF2   = $D202
AUDC2   = $D203
AUDF3   = $D204
AUDC3   = $D205
AUDCTL  = $D208

; the 64 kHz clock: AUDF = 63337 / (2 * frequency) - 1
C3 = 241
G3 = 161
A3 = 143
C4 = 121
D4 = 108
E4 = 95
G4 = 80
A4 = 71
C5 = 60
D5 = 53
E5 = 47

STEP    = 12                    ; frames to a note

; ---- variables (page zero) -------------------------------------------------
step    = $80                   ; which note of the tune
tick    = $81                   ; frames since the note began
v1      = $82                   ; volumes, 0-15, dying away
v2      = $83
v3      = $84

        .org $2000
start:  lda #0
        sta AUDCTL              ; the 64 kHz clock for all channels
        sta step
        sta tick
        sta v1
        sta v2
        sta v3
        ldx #0                  ; the title, through CIO: PUT RECORD on the screen
        lda #9
        sta ICCOM
        lda #<title
        sta ICBAL
        lda #>title
        sta ICBAL+1
        lda #40
        sta ICBLL
        stx ICBLL+1
        jsr CIOV

; ---- once per frame ---------------------------------------------------------
main:   lda RTCLOK+2
.wait:  cmp RTCLOK+2
        beq .wait
        lda tick
        bne .decay
        ; a new note
        ldx step
        lda melody,x
        sta AUDF1
        lda #12
        sta v1
        txa                     ; the bass changes every 8 notes
        and #7
        bne .nobass
        txa
        lsr a
        lsr a
        lsr a
        tay
        lda bass,y
        sta AUDF2
        lda #9
        sta v2
.nobass:
        txa                     ; the hi-hat on every other note
        and #1
        beq .decay
        lda #8
        sta v3
        lda #14
        sta AUDF3
.decay: lda tick                ; the melody fades by 1 every 2 frames, the bass
        and #1                  ; every 3, the hi-hat by 2 at once
        bne .d2
        lda v1
        beq .d2
        dec v1
.d2:    lda tick
        cmp #4
        bne .d3
        lda v2                  ; the bass sags a little
        beq .d3
        dec v2
.d3:    lda v3
        beq .out
        sec
        sbc #2
        bcs .s3
        lda #0
.s3:    sta v3
.out:   lda v1                  ; volumes to the chip: 10 = pure tone, 8 = noise
        ora #$A0
        sta AUDC1
        lda v2
        ora #$A0
        sta AUDC2
        lda v3
        ora #$80
        sta AUDC3
        lda step                ; the colour: a hue for the note, as bright as the melody
        asl a
        asl a
        asl a
        asl a
        sta COLOR4
        lda v1
        and #$0E
        ora COLOR4
        sta COLOR4
        inc tick
        lda tick
        cmp #STEP
        beq .next
        jmp main
.next:  lda #0
        sta tick
        inc step
        lda step
        and #31                 ; 32 notes, then again
        sta step
        jmp main

; ---- the music ------------------------------------------------------------------------
melody: .byte E4, G4, A4, C5, A4, G4, E4, G4
        .byte D4, E4, G4, A4, G4, E4, D4, C4
        .byte E4, G4, A4, C5, D5, C5, A4, C5
        .byte E5, D5, C5, A4, G4, A4, C5, C5
bass:   .byte C3, G3, A3, G3

title:  .byte "LITTLE TUNE - THREE VOICES OF POKEY", $9B

        .run start
