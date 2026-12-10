; lights.asm - CITY LIGHTS, a scroller demo for the RETRO OS 6502 machine.
;
; Two banners of text slide in opposite directions, smoothly, a quarter of a
; character at a time, and between them 40 lines of colour roll through the
; rainbow. Nothing to play: watch it, or use it as a model.
;
; Shows off: fine horizontal scrolling (HSCROL) with a display list that
; changes its own screen address (LMS) when a whole character has passed,
; and a display list interrupt on every line of the band, which repaints the
; background colour from the line number - and, on the last line, sets
; HSCROL for the second banner, because the first one needed another value.
;
; Build: tools/asm6502.py samples/lights.asm -o LIGHTS.XEX

RTCLOK  = $12
SDMCTL  = $022F
SDLSTL  = $0230
VDSLST  = $0200
COLOR1  = $02C5
COLOR2  = $02C6
COLOR4  = $02C8
COLBK   = $D01A
HSCROL  = $D404
WSYNC   = $D40A
NMIEN   = $D40E

BANDS   = 40                    ; lines of colour between the banners
LEN1    = 74                    ; characters in banner 1 before it repeats
LEN2    = 59

; ---- variables (page zero) -------------------------------------------------
pos1    = $80                   ; banner 1: quarter characters, 16 bit, counting up
pos2    = $82                   ; banner 2: counting down
phase   = $84                   ; where the rainbow starts
idx     = $85                   ; band line the DLI is on
hs2     = $86                   ; HSCROL for banner 2

        .org $2000
start:  lda #0
        sta SDMCTL              ; screen off while setting up
        sta pos1
        sta pos1+1
        sta phase
        lda #<(LEN2 * 4 - 1)
        sta pos2
        lda #>(LEN2 * 4 - 1)
        sta pos2+1
        lda #$0E
        sta COLOR1              ; white text ...
        lda #$00
        sta COLOR2              ; ... on black
        sta COLOR4
        lda #<dli
        sta VDSLST
        lda #>dli
        sta VDSLST+1
        lda #<dl
        sta SDLSTL
        lda #>dl
        sta SDLSTL+1
        lda #$22                ; normal width, display list on
        sta SDMCTL
        lda #$C0
        sta NMIEN               ; vertical blank and display list interrupts

; ---- once per frame ---------------------------------------------------------
main:   lda RTCLOK+2
.wait:  cmp RTCLOK+2
        beq .wait
        lda #0
        sta idx
        inc phase

        ; banner 1: left, one quarter character a frame
        inc pos1
        bne .a
        inc pos1+1
.a:     lda pos1                ; wrap after LEN1 characters
        cmp #<(LEN1 * 4)
        bne .b
        lda pos1+1
        cmp #>(LEN1 * 4)
        bne .b
        lda #0
        sta pos1
        sta pos1+1
.b:     lda pos1                ; coarse = pos / 4
        sta $88
        lda pos1+1
        lsr a
        ror $88
        lsr a
        ror $88
        lda #<msg1              ; the screen address of the line is msg1 + coarse
        clc
        adc $88
        sta dl1
        lda #>msg1
        adc #0
        sta dl1+1
        lda pos1
        and #3
        eor #3                  ; fine = 3 - (pos mod 4)
        sta HSCROL              ; (banner 1 is the first thing drawn)

        ; banner 2: right, every other frame, the same sums
        lda RTCLOK+2
        and #1
        bne .show2
        lda pos2
        bne .c
        dec pos2+1
        bpl .c
        lda #<(LEN2 * 4 - 1)    ; before the start: wrap to the end
        sta pos2
        lda #>(LEN2 * 4 - 1)
        sta pos2+1
        jmp .show2
.c:     dec pos2
.show2: lda pos2
        sta $88
        lda pos2+1
        lsr a
        ror $88
        lsr a
        ror $88
        lda #<msg2
        clc
        adc $88
        sta dl2
        lda #>msg2
        adc #0
        sta dl2+1
        lda pos2
        and #3
        eor #3
        sta hs2
        jmp main

; ---- display list interrupt: one per line of the band --------------------------
dli:    pha
        txa
        pha
        lda idx                 ; the colour: the line plus where the rainbow is
        clc
        adc phase
        asl a
        asl a
        asl a
        asl a
        ora #$06                ; hue in the high nibble, luminance 3
        ldx idx
        inc idx
        cpx #BANDS              ; past the band: the interrupt on banner 2 puts the
        bcs .black              ; background back to black
        cpx #BANDS - 1
        bne .band
        ldx hs2                 ; the last line: banner 2 comes next
        sta WSYNC
        sta COLBK
        stx HSCROL
        jmp .out
.band:  sta WSYNC
        sta COLBK
        jmp .out
.black: lda #0
        sta WSYNC
        sta COLBK
.out:   pla
        tax
        pla
        rti

; ---- the display list ------------------------------------------------------------
dl:     .byte $70, $70, $70             ; 24 blank lines
        .byte $52                       ; mode 2, load memory scan, horizontal scrolling
dl1:    .word msg1
        .ds BANDS, $80                  ; blank lines, each with a DLI
        .byte $D2                       ; banner 2, with a DLI on its last line
dl2:    .word msg2
        .byte $70, $70, $70             ; blank lines to the bottom
        .byte $41, <dl, >dl

; ---- the banners: the text, then its first 48 characters again so that it joins --------
msg1:   .screen "RETRO OS   -   A 65XE ON YOUR PC   -   LOOK, THE LIGHTS OF THE CITY   -   "
        .screen "RETRO OS   -   A 65XE ON YOUR PC   -   LOOK, THE LI"
msg2:   .screen "SCROLLING BY HSCROL, COLOURS BY DLI, NO ROM REQUIRED   *   "
        .screen "SCROLLING BY HSCROL, COLOURS BY DLI, NO ROM"

        .run start
