; meteors.asm - METEOR SHOWER, a small game for the RETRO OS 6502 machine.
;
; Move the cannon with the joystick (arrow keys), fire with the fire
; button (Right Ctrl or Left Alt), and shoot the meteors before they reach
; the ground or hit you. Every 10 meteors they fall faster.
;
; Shows off: a custom display list (mode 7 title, mode 2 score line, mode D
; playfield), a display list interrupt painting the title in moving
; rainbow colours, players and missiles (cannon, meteors, shot), hardware
; collision detection and POKEY sound effects.
;
; Build: tools/asm6502.py samples/meteors.asm -o METEORS.XEX

; ---- hardware and OS ---------------------------------------------------
RTCLOK  = $12
SDMCTL  = $022F
SDLSTL  = $0230
GPRIOR  = $026F
STICK0  = $0278
STRIG0  = $0284
PCOLR0  = $02C0
COLOR0  = $02C4
COLOR1  = $02C5
COLOR2  = $02C6
COLOR4  = $02C8
VDSLST  = $0200
HPOSP0  = $D000
HPOSM0  = $D004
M0PL    = $D008
P0PL    = $D00C
SIZEP0  = $D008
SIZEM   = $D00C
COLPF0  = $D016
GRACTL  = $D01D
HITCLR  = $D01E
AUDF1   = $D200
AUDC1   = $D201
AUDF2   = $D202
AUDC2   = $D203
AUDF3   = $D204
AUDC3   = $D205
AUDCTL  = $D208
RANDOM  = $D20A
PMBASE  = $D407
WSYNC   = $D40A
NMIEN   = $D40E

; ---- memory -------------------------------------------------------------
PMG     = $3000                 ; double-line players: $3180 missiles,
MIS     = PMG + $180            ;   $3200.. players 0-3
PL0     = PMG + $200
FIELD   = $4000                 ; mode D: 40 bytes x 76 lines
TOP     = 29                    ; PM line of the playfield's top
GROUND  = 100                   ; PM line where meteors hit the ground
CANNONY = 92                    ; PM line of the cannon's top

; ---- variables (page zero) --------------------------------------------
cx      = $80                   ; cannon x
shoty   = $81                   ; shot y, 0 = no shot
shotx   = $82
mx      = $83                   ; 3 meteors: x
my      = $86                   ;            y
mfrac   = $89                   ;            sub-line position
speed   = $8C                   ; added to mfrac each frame
score   = $8D                   ; 3 BCD bytes, high first
lives   = $90
playing = $91
hits    = $92                   ; meteors shot since the last speed-up
snd1    = $93                   ; shot sound volume
snd2    = $94                   ; explosion volume
snd3    = $95                   ; warning sound
flash   = $96
frame   = $97
ptr     = $98
tmp     = $9A
oldtrig = $9B

        .org $2000
start:  lda #0
        sta SDMCTL              ; screen off while setting up
        sta playing
        sta AUDCTL
        jsr clear_pmg
        jsr draw_field
        ; colours
        lda #$0A
        sta COLOR0              ; stars (and the title, changed by the DLI)
        lda #$C4
        sta COLOR1              ; ground; luminance of the score text
        lda #$00
        sta COLOR2              ; score line background
        lda #$00
        sta COLOR4              ; black sky
        lda #$1C
        sta PCOLR0              ; cannon: yellow
        lda #$26
        sta PCOLR0+1            ; meteors: orange, brown, red
        lda #$F4
        sta PCOLR0+2
        lda #$34
        sta PCOLR0+3
        lda #1
        sta GPRIOR              ; players in front of the playfield
        lda #1
        sta SIZEP0+1            ; meteors twice as wide
        sta SIZEP0+2
        sta SIZEP0+3
        lda #>PMG
        sta PMBASE
        lda #3
        sta GRACTL
        lda #<dli
        sta VDSLST
        lda #>dli
        sta VDSLST+1
        lda #<dl
        sta SDLSTL
        lda #>dl
        sta SDLSTL+1
        lda #$2E                ; normal playfield, DL, players+missiles, double line
        sta SDMCTL
        lda #$C0
        sta NMIEN
        jsr new_game
        lda #0
        sta playing
        sta oldtrig
        jsr show_status

; ---- the main loop: once per frame ---------------------------------------
main:   lda RTCLOK+2
.wait:  cmp RTCLOK+2
        beq .wait
        inc frame
        jsr collisions
        jsr move_cannon
        jsr move_shot
        jsr move_meteors
        jsr draw_pmg
        jsr sounds
        lda playing
        bne main
        lda STRIG0              ; title: pressing fire starts a game
        ldx oldtrig
        sta oldtrig
        cmp #0
        bne main
        cpx #0
        beq main                ; still held from the last game
        jsr new_game
        lda #1
        sta playing
        jsr show_status
        jmp main

new_game:
        lda #0
        sta score
        sta score+1
        sta score+2
        sta shoty
        sta hits
        sta flash
        lda #3
        sta lives
        lda #24
        sta speed
        lda #116
        sta cx
        ldx #2
.m:     jsr new_meteor
        lda RANDOM              ; spread them out vertically
        and #31
        clc
        adc #TOP
        sta my,x
        dex
        bpl .m
        rts

new_meteor:                     ; X = meteor: back to the top
        lda RANDOM
        and #127
        clc
        adc #56
        sta mx,x
        lda #TOP-8
        sta my,x
        lda RANDOM
        sta mfrac,x
        rts

; ---- input -----------------------------------------------------------------
move_cannon:
        lda playing
        beq .done
        lda STICK0
        and #4                  ; bit 2 clear: left
        bne .noleft
        lda cx
        cmp #50
        bcc .noleft
        dec cx
        dec cx
.noleft:
        lda STICK0
        and #8                  ; bit 3 clear: right
        bne .noright
        lda cx
        cmp #196
        bcs .noright
        inc cx
        inc cx
.noright:
        lda STRIG0
        bne .done
        lda shoty
        bne .done
        lda #CANNONY-2          ; fire
        sta shoty
        lda cx
        clc
        adc #3
        sta shotx
        lda #15
        sta snd1
.done:  rts

move_shot:
        lda shoty
        beq .done
        sec
        sbc #3
        cmp #TOP
        bcs .keep
        lda #0
.keep:  sta shoty
.done:  rts

move_meteors:
        ldx #2
.m:     lda mfrac,x
        clc
        adc speed
        sta mfrac,x
        lda my,x
        adc #0                  ; carry: one more line down
        sta my,x
        cmp #GROUND
        bcc .next
        jsr new_meteor          ; landed
        lda playing
        beq .next
        lda #10
        sta snd3
.next:  dex
        bpl .m
        rts

; ---- collisions (from the frame just drawn) -----------------------------
collisions:
        lda playing
        beq .clear
        lda M0PL                ; the shot hit a meteor? (players 1-3)
        and #%1110
        beq .noshot
        ldx #0
        lsr a
.which: lsr a
        bcs .hit
        inx
        cpx #3
        bne .which
        beq .noshot
.hit:   jsr shot_meteor
.noshot:
        lda P0PL                ; a meteor hit the cannon?
        and #%1110
        beq .clear
        ldx #0
        lsr a
.who:   lsr a
        bcs .got
        inx
        cpx #3
        bne .who
        beq .clear
.got:   jsr new_meteor
        jsr lose_life
.clear: sta HITCLR
        rts

shot_meteor:                    ; X = meteor
        jsr new_meteor
        lda #0
        sta shoty
        lda #15
        sta snd2
        sed                     ; 10 points
        clc
        lda score+2
        adc #$10
        sta score+2
        lda score+1
        adc #0
        sta score+1
        lda score
        adc #0
        sta score
        cld
        inc hits
        lda hits
        cmp #10
        bcc .show
        lda #0
        sta hits
        lda speed               ; faster!
        clc
        adc #12
        bcs .show
        sta speed
.show:  jmp show_status

lose_life:
        lda #15
        sta snd2
        lda #20
        sta flash
        dec lives
        bne .show
        lda #0                  ; game over
        sta playing
        sta shoty
.show:  jmp show_status

; ---- drawing ---------------------------------------------------------------
clear_pmg:
        lda #0
        tax
.c:     sta MIS,x
        sta PL0,x
        sta PL0+$80,x
        sta PL0+$100,x
        sta PL0+$180,x
        inx
        bpl .c
        rts

draw_pmg:
        jsr clear_pmg
        lda cx                  ; cannon
        sta HPOSP0
        ldx #0
        ldy #CANNONY
.can:   lda cannon,x
        sta PL0,y
        iny
        inx
        cpx #8
        bne .can
        ldx #2                  ; meteors: players 1-3
.met:   lda mx,x
        sta HPOSP0+1,x
        txa                     ; ptr = PL0 + $80 * (x + 1)
        clc
        adc #1
        lsr a
        php
        clc
        adc #>PL0
        sta ptr+1
        lda #0
        plp
        bcc .even
        lda #$80
.even:  sta ptr
        lda my,x
        tay
        stx tmp
        ldx #0
.rock:  cpy #TOP
        bcc .skip               ; above the playfield: not drawn
        lda rock,x
        sta (ptr),y
.skip:  iny
        inx
        cpx #6
        bne .rock
        ldx tmp
        dex
        bpl .met
        lda shoty               ; shot: missile 0, 3 lines
        beq .noshot
        tay
        lda #3
        sta MIS,y
        sta MIS+1,y
        sta MIS+2,y
        lda shotx
        sta HPOSM0
.noshot:
        lda flash               ; hit: the sky flashes
        beq .done
        dec flash
        and #2
        beq .dark
        lda #$34
        sta COLOR4
        rts
.dark:  lda #0
        sta COLOR4
.done:  rts

draw_field:
        lda #<FIELD             ; clear 76 lines
        sta ptr
        lda #>FIELD
        sta ptr+1
        ldx #13
        ldy #0
        tya
.clr:   sta (ptr),y
        iny
        bne .clr
        inc ptr+1
        dex
        bne .clr
        ldx #60                 ; stars: 60 random pixels of colour 1
.star:  lda RANDOM
        and #63                 ; line 0-63
        tay
        lda times40lo,y
        sta ptr
        lda times40hi,y
        sta ptr+1
        lda RANDOM
        and #3
        tay
        lda starbits,y
        sta tmp
        lda RANDOM
        and #31
        clc
        adc #4
        tay                     ; byte 4-35
        lda tmp
        ora (ptr),y
        sta (ptr),y
        dex
        bne .star
        ldx #0                  ; ground: the last 4 lines in colour 2
        lda #$AA
.gnd:   sta FIELD+72*40,x
        sta FIELD+72*40+80,x
        inx
        cpx #80
        bne .gnd
        rts

times40lo:
        .byte <(FIELD+0*40), <(FIELD+1*40), <(FIELD+2*40), <(FIELD+3*40)
        .byte <(FIELD+4*40), <(FIELD+5*40), <(FIELD+6*40), <(FIELD+7*40)
        .byte <(FIELD+8*40), <(FIELD+9*40), <(FIELD+10*40), <(FIELD+11*40)
        .byte <(FIELD+12*40), <(FIELD+13*40), <(FIELD+14*40), <(FIELD+15*40)
        .byte <(FIELD+16*40), <(FIELD+17*40), <(FIELD+18*40), <(FIELD+19*40)
        .byte <(FIELD+20*40), <(FIELD+21*40), <(FIELD+22*40), <(FIELD+23*40)
        .byte <(FIELD+24*40), <(FIELD+25*40), <(FIELD+26*40), <(FIELD+27*40)
        .byte <(FIELD+28*40), <(FIELD+29*40), <(FIELD+30*40), <(FIELD+31*40)
        .byte <(FIELD+32*40), <(FIELD+33*40), <(FIELD+34*40), <(FIELD+35*40)
        .byte <(FIELD+36*40), <(FIELD+37*40), <(FIELD+38*40), <(FIELD+39*40)
        .byte <(FIELD+40*40), <(FIELD+41*40), <(FIELD+42*40), <(FIELD+43*40)
        .byte <(FIELD+44*40), <(FIELD+45*40), <(FIELD+46*40), <(FIELD+47*40)
        .byte <(FIELD+48*40), <(FIELD+49*40), <(FIELD+50*40), <(FIELD+51*40)
        .byte <(FIELD+52*40), <(FIELD+53*40), <(FIELD+54*40), <(FIELD+55*40)
        .byte <(FIELD+56*40), <(FIELD+57*40), <(FIELD+58*40), <(FIELD+59*40)
        .byte <(FIELD+60*40), <(FIELD+61*40), <(FIELD+62*40), <(FIELD+63*40)
times40hi:
        .byte >(FIELD+0*40), >(FIELD+1*40), >(FIELD+2*40), >(FIELD+3*40)
        .byte >(FIELD+4*40), >(FIELD+5*40), >(FIELD+6*40), >(FIELD+7*40)
        .byte >(FIELD+8*40), >(FIELD+9*40), >(FIELD+10*40), >(FIELD+11*40)
        .byte >(FIELD+12*40), >(FIELD+13*40), >(FIELD+14*40), >(FIELD+15*40)
        .byte >(FIELD+16*40), >(FIELD+17*40), >(FIELD+18*40), >(FIELD+19*40)
        .byte >(FIELD+20*40), >(FIELD+21*40), >(FIELD+22*40), >(FIELD+23*40)
        .byte >(FIELD+24*40), >(FIELD+25*40), >(FIELD+26*40), >(FIELD+27*40)
        .byte >(FIELD+28*40), >(FIELD+29*40), >(FIELD+30*40), >(FIELD+31*40)
        .byte >(FIELD+32*40), >(FIELD+33*40), >(FIELD+34*40), >(FIELD+35*40)
        .byte >(FIELD+36*40), >(FIELD+37*40), >(FIELD+38*40), >(FIELD+39*40)
        .byte >(FIELD+40*40), >(FIELD+41*40), >(FIELD+42*40), >(FIELD+43*40)
        .byte >(FIELD+44*40), >(FIELD+45*40), >(FIELD+46*40), >(FIELD+47*40)
        .byte >(FIELD+48*40), >(FIELD+49*40), >(FIELD+50*40), >(FIELD+51*40)
        .byte >(FIELD+52*40), >(FIELD+53*40), >(FIELD+54*40), >(FIELD+55*40)
        .byte >(FIELD+56*40), >(FIELD+57*40), >(FIELD+58*40), >(FIELD+59*40)
        .byte >(FIELD+60*40), >(FIELD+61*40), >(FIELD+62*40), >(FIELD+63*40)
starbits:
        .byte $40, $10, $04, $01

; ---- the score line --------------------------------------------------------
show_status:
        ldx #39
        lda #0
.clr:   sta status,x
        dex
        bpl .clr
        lda playing
        bne .game
        lda lives
        beq .over
        ldx #0                  ; before the first game
.t:     lda txt_fire,x
        bmi .done
        sta status+11,x
        inx
        bne .t
.over:  ldx #0
.o:     lda txt_over,x
        bmi .score
        sta status+22,x
        inx
        bne .o
.game:  ldx #0
.l:     lda txt_lives,x
        bmi .lv
        sta status+28,x
        inx
        bne .l
.lv:    lda lives
        ora #$10                ; screen code of the digit
        sta status+34
.score: ldx #0
.s:     lda txt_score,x
        bmi .num
        sta status+1,x
        inx
        bne .s
.num:   ldx #0
        ldy #7
.d:     lda score,x
        lsr a
        lsr a
        lsr a
        lsr a
        ora #$10
        sta status,y
        iny
        lda score,x
        and #$0F
        ora #$10
        sta status,y
        iny
        inx
        cpx #3
        bne .d
.done:  rts

txt_score:  .screen "SCORE"
            .byte $FF
txt_lives:  .screen "SHIPS"
            .byte $FF
txt_fire:   .screen "PRESS FIRE TO PLAY"
            .byte $FF
txt_over:   .screen "GAME OVER - FIRE"
            .byte $FF

; ---- sound -----------------------------------------------------------------
sounds: lda snd1                ; shot: a rising whistle
        beq .s2
        dec snd1
        asl a
        asl a
        eor #$FF
        sta AUDF1
        lda snd1
        lsr a
        ora #$A0
        sta AUDC1
        jmp .s2b
.s2:    lda #0
        sta AUDC1
.s2b:   lda snd2                ; explosion: noise dying away
        beq .s3
        dec snd2
        lda #40
        sta AUDF2
        lda snd2
        ora #$80
        sta AUDC2
        jmp .s3b
.s3:    lda #0
        sta AUDC2
.s3b:   lda snd3                ; a meteor landed: low buzz
        beq .off3
        dec snd3
        lda #200
        sta AUDF3
        lda #$C6
        sta AUDC3
        rts
.off3:  lda #0
        sta AUDC3
        rts

; ---- display list interrupt: rainbow title ---------------------------------
dli:    pha
        txa
        pha
        ldx #0
.l:     txa
        asl a
        asl a
        asl a
        asl a
        adc frame
        ora #$0A
        sta WSYNC
        sta COLPF0
        inx
        cpx #16
        bne .l
        lda #$0A                ; stars from here on
        sta WSYNC
        sta COLPF0
        pla
        tax
        pla
        rti

; ---- graphics data -----------------------------------------------------------
cannon: .byte %00011000
        .byte %00011000
        .byte %00111100
        .byte %00111100
        .byte %01111110
        .byte %11111111
        .byte %11111111
        .byte %11100111
rock:   .byte %00111100
        .byte %01111110
        .byte %11111011
        .byte %11111111
        .byte %01101110
        .byte %00111100

title:  .screen "   METEOR  SHOWER   "
status: .ds 40

dl:     .byte $70, $70, $F0             ; 24 blank lines, DLI on the last
        .byte $47, <title, >title       ; mode 7: the title
        .byte $42, <status, >status     ; mode 2: the score line
        .byte $00
        .byte $4D, <FIELD, >FIELD       ; mode D: 76 lines
        .ds 75, $0D
        .byte $41, <dl, >dl

        .run start
