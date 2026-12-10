; bumpers.asm - BUMPERS, a game for two players on the RETRO OS 6502 machine.
;
; Two blobs in a red ring. Steer with the joystick; the fire button gives a
; short burst of speed, and a blob that bumps into the other one while it is
; bursting shoves it away. Whoever is pushed out of the ring, or drives out of
; it, loses the round; first to 3 wins.
;
;   player 1: joystick 0 - the arrow keys or the numeric keypad, fire = Right Ctrl
;   player 2: joystick 1 - Scroll Lock (or F12, Settings) switches it on,
;             then W A S D, fire = Left Shift
;
; Shows off: players moved by the joystick shadows (STICK0/1, STRIG0/1), a
; bitmap playfield (mode D) with its colour registers, a text line for the
; score above it, and player/missile graphics in double-line resolution.
;
; Build: tools/asm6502.py samples/bumpers.asm -o BUMPERS.XEX

RTCLOK  = $12
SDMCTL  = $022F
SDLSTL  = $0230
STICK0  = $0278
STRIG0  = $0284
GPRIOR  = $026F
PCOLR0  = $02C0
COLOR0  = $02C4
COLOR1  = $02C5
COLOR2  = $02C6
COLOR4  = $02C8
HPOSP0  = $D000
GRACTL  = $D01D
PMBASE  = $D407

SCR     = $4000                 ; the arena: 96 lines of 40 bytes
PMG     = $3000                 ; players and missiles, double-line: P0 at +$200, P1 at +$280
LEFT    = 64                    ; the ring, in colour clocks and player lines
RIGHT   = 184                   ; (the leftmost position a blob may have, the rightmost)
TOP     = 29
BOTTOM  = 104
WIN     = 3                     ; rounds to win

; ---- variables (page zero), two bytes each: player 0, player 1 --------------
px      = $80
py      = $82
dash    = $84                   ; frames of burst left
cool    = $86                   ; frames until the next burst
score   = $88
wait    = $8A                   ; frames to stand still (after a round)
spd     = $8B
sx      = $8C                   ; which way player 1 lies from player 0: +1 or -1
sy      = $8D
pa      = $8E                   ; how hard to push
val     = $8F
ptr     = $90
tmp     = $92

        .org $2000
start:  lda #0
        sta SDMCTL              ; screen off while setting up
        sta score
        sta score+1
        jsr draw_arena
        jsr clear_pm
        lda #$A4
        sta COLOR0              ; the floor
        lda #$0E
        sta COLOR1              ; score text
        lda #$34
        sta COLOR2              ; the ring, and behind the score
        lda #$00
        sta COLOR4
        lda #1
        sta GPRIOR              ; blobs in front of the floor (priority 0 would mix their colours)
        lda #>PMG
        sta PMBASE
        lda #3
        sta GRACTL
        lda #<dl
        sta SDLSTL
        lda #>dl
        sta SDLSTL+1
        lda #$2E                ; normal width, display list, players, double line
        sta SDMCTL
        jsr new_round
        jsr show_score

; ---- once per frame ---------------------------------------------------------
main:   lda RTCLOK+2
.wait:  cmp RTCLOK+2
        beq .wait
        lda wait
        beq .play
        dec wait
        bne .show
        lda score               ; the pause is over: a finished match starts again
        cmp #WIN
        beq .newmatch
        lda score+1
        cmp #WIN
        bne .next
.newmatch:
        lda #0
        sta score
        sta score+1
.next:  jsr new_round
        jsr show_score
        jmp .show
.play:  ldx #1
.pl:    jsr move
        dex
        bpl .pl
        jsr collide
        jsr check_out
.show:  jsr draw_pm
        jmp main

; ---- a blob: X = player ---------------------------------------------------
move:   lda dash,x
        beq .nodash
        dec dash,x
.nodash:
        lda STRIG0,x            ; fire: 0 = pressed
        bne .nofire
        lda cool,x
        bne .nofire
        lda #8
        sta dash,x
        lda #40
        sta cool,x
.nofire:
        lda cool,x
        beq .step
        dec cool,x
.step:  ldy #1                  ; a step is 1, in a burst 3
        lda dash,x
        beq .sp
        ldy #3
.sp:    sty spd
        lda STICK0,x            ; the bits are 0 for a direction that is pressed
        and #1
        bne .noup
        lda py,x
        sec
        sbc spd
        sta py,x
.noup:  lda STICK0,x
        and #2
        bne .nodn
        lda py,x
        clc
        adc spd
        sta py,x
.nodn:  lda STICK0,x
        and #4
        bne .nolf
        lda px,x
        sec
        sbc spd
        sta px,x
.nolf:  lda STICK0,x
        and #8
        bne .nort
        lda px,x
        clc
        adc spd
        sta px,x
.nort:  rts

; ---- do the blobs touch? Blobs are 8 wide and 4 high. ----------------------
collide:
        lda px+1                ; the way from player 0 to player 1, and how far
        sec
        sbc px
        bmi .xneg
        ldy #1
        bne .xabs
.xneg:  eor #$FF
        clc
        adc #1
        ldy #$FF
.xabs:  sty sx
        cmp #8
        bcs .done
        lda py+1
        sec
        sbc py
        bmi .yneg
        ldy #1
        bne .yabs
.yneg:  eor #$FF
        clc
        adc #1
        ldy #$FF
.yabs:  sty sy
        cmp #4
        bcs .done
        ; they touch: a blob in a burst pushes the other, otherwise both give way
        lda dash
        beq .not0
        lda dash+1
        bne .both
        ldx #1                  ; 0 pushes 1, in the direction from 0 to 1
        lda #4
        jsr shove_away
        rts
.not0:  lda dash+1
        beq .both
        ldx #0                  ; 1 pushes 0
        lda #4
        jsr shove_away
        rts
.both:  ldx #0
        lda #2
        jsr shove_away
        ldx #1
        lda #2
        jsr shove_away
.done:  rts

; X = blob to move, A = how far: away from the other one (sx, sy point from
; player 0 to 1, so player 0 goes the opposite way)
shove_away:
        sta pa
        lda sx
        jsr signed
        sta val
        lda px,x
        clc
        adc val
        sta px,x
        lda sy
        jsr signed
        sta val
        lda py,x
        clc
        adc val
        sta py,x
        rts

; A = +1 or -1 (the way from player 0 to 1); returns pa with that sign, and
; with the opposite one for player 0 (X = 0)
signed: cpx #0
        bne .keep
        eor #$FF                ; player 0 is pushed the other way
        clc
        adc #1
.keep:  cmp #$80                ; negative?
        bcs .neg
        lda pa
        rts
.neg:   lda pa
        eor #$FF
        clc
        adc #1
        rts

; ---- who is out? ----------------------------------------------------------------
check_out:
        ldx #1
.who:   lda px,x
        cmp #LEFT
        bcc .out
        cmp #RIGHT + 1
        bcs .out
        lda py,x
        cmp #TOP
        bcc .out
        cmp #BOTTOM + 1
        bcs .out
        dex
        bpl .who
        rts
.out:   txa                     ; the other one scores
        eor #1
        tax
        inc score,x
        lda #50
        sta wait
        lda score,x
        cmp #WIN
        bne .round
        lda #150                ; the match is over: stand still a while longer
        sta wait
.round: jmp show_score

new_round:
        lda #92
        sta px
        lda #148
        sta px+1
        lda #66
        sta py
        sta py+1
        lda #0
        sta dash
        sta dash+1
        sta cool
        sta cool+1
        rts

; ---- the picture --------------------------------------------------------------------
clear_pm:
        lda #0
        tax
.c:     sta PMG+$200,x
        sta PMG+$280,x
        inx
        bpl .c
        rts

draw_pm:
        jsr clear_pm
        ldx #1
.p:     lda px,x
        sta HPOSP0,x
        lda strip,x             ; this blob's strip of player memory
        sta ptr
        lda #>(PMG + $200)
        sta ptr+1
        ldy py,x
        lda #$3C                ; a round blob, four lines
        sta (ptr),y
        iny
        lda #$7E
        sta (ptr),y
        iny
        sta (ptr),y
        iny
        lda #$3C
        sta (ptr),y
        lda dash,x              ; yellow and cyan, brighter in a burst
        beq .calm
        lda bright,x
        bne .col
.calm:  lda calm,x
.col:   sta PCOLR0,x
        dex
        bpl .p
        rts

strip:  .byte <(PMG + $200), <(PMG + $280)
calm:   .byte $18, $98
bright: .byte $1E, $9E

draw_arena:
        lda #<SCR
        sta ptr
        lda #>SCR
        sta ptr+1
        ldx #15                 ; clear the 15 pages of screen memory
        ldy #0
        tya
.clr:   sta (ptr),y
        iny
        bne .clr
        inc ptr+1
        dex
        bne .clr
        lda #<(SCR + 8 * 40)    ; the ring: lines 8 to 87, bytes 4 to 35
        sta ptr
        lda #>(SCR + 8 * 40)
        sta ptr+1
        ldx #8
.row:   ldy #4
.col:   cpx #8
        beq .solid
        cpx #87
        beq .solid
        lda #$55                ; floor: pixel value 1
        cpy #4
        bne .nl
        lda #$C0                ; the left wall: pixel value 3
.nl:    cpy #35
        bne .put
        lda #$03                ; the right wall
        bne .put
.solid: lda #$FF
.put:   sta (ptr),y
        iny
        cpy #36
        bne .col
        lda ptr
        clc
        adc #40
        sta ptr
        bcc .nc
        inc ptr+1
.nc:    inx
        cpx #88
        bne .row
        rts

; ---- the score line ----------------------------------------------------------------------
show_score:
        ldx #39
.t:     lda stat,x
        sta status,x
        dex
        bpl .t
        lda score
        ora #$10                ; screen code of the digit
        sta status+11
        lda score+1
        ora #$10
        sta status+38
        lda score
        cmp #WIN
        bne .p2
        ldx #12
.w1:    lda win1,x
        sta status+13,x
        dex
        bpl .w1
        rts
.p2:    lda score+1
        cmp #WIN
        bne .no
        ldx #12
.w2:    lda win2,x
        sta status+13,x
        dex
        bpl .w2
.no:    rts

stat:   .screen " PLAYER 1: 0  FIRE = BURST  PLAYER 2: 0 "
win1:   .screen "PLAYER 1 WINS"
win2:   .screen "PLAYER 2 WINS"
status: .ds 40

dl:     .byte $70, $70, $70
        .byte $42, <status, >status     ; mode 2: the score
        .byte $4D, <SCR, >SCR           ; mode D: the arena
        .ds 95, $0D
        .byte $41, <dl, >dl

        .run start
