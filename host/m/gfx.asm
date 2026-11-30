; gfx.asm - a custom display list with every ANTIC mode, a display list
; interrupt changing the background colour, players and missiles in all
; sizes, and a fine-scrolled line. Checked by looking at the screenshot.
        .include "os.inc"

SCR     = $3000                 ; screen data
PMB     = $4000                 ; player/missile graphics (2K, single line)

        .org $2000
start:  lda #0
        sta SDMCTL              ; screen off while we set up
        ; ---- fill screen memory: text, then patterns for bitmap modes
        ldx #0
.text:  lda msg,x
        sta SCR,x               ; mode 2 line
        sta SCR+40,x            ; mode 3 line
        sta SCR+80,x            ; mode 4 line
        sta SCR+120,x           ; mode 5 line
        sta SCR+160,x           ; mode 6 line (first 20)
        sta SCR+200,x           ; mode 7 line
        inx
        cpx #40
        bne .text
        ldx #0
.pat:   txa                     ; bitmap modes: 40 bytes of a ramp
        sta SCR+256,x
        lda #$1B                ; %00011011: colours 0,1,2,3
        sta SCR+320,x
        lda #$55
        sta SCR+384,x
        lda #$AA
        sta SCR+448,x
        lda #$F0
        sta SCR+512,x
        inx
        cpx #48
        bne .pat
        ; ---- colours
        lda #$34
        sta COLOR0              ; red
        lda #$0E
        sta COLOR1              ; white
        lda #$94
        sta COLOR2              ; blue
        lda #$C8
        sta COLOR3              ; green
        lda #$02
        sta COLOR4              ; dark grey background
        lda #$1A
        sta PCOLR0
        lda #$46
        sta PCOLR0+1
        lda #$86
        sta PCOLR0+2
        lda #$D6
        sta PCOLR0+3
        ; ---- players: a solid 16-line block each, different sizes
        lda #>PMB
        sta PMBASE
        ldx #0
        txa
.clr:   sta PMB+$300,x
        sta PMB+$400,x
        sta PMB+$500,x
        sta PMB+$600,x
        sta PMB+$700,x
        inx
        bne .clr
        ldx #16
.blk:   lda #$FF
        sta PMB+$400+150,x      ; player 0, lines 150-165
        sta PMB+$500+150,x
        sta PMB+$600+150,x
        sta PMB+$700+150,x
        lda #$F3                ; missiles 3,2 = 2 bits, 1 = off, 0 = 2 bits
        sta PMB+$300+150,x
        dex
        bpl .blk
        lda #60
        sta HPOSP0
        lda #90
        sta HPOSP0+1
        lda #130
        sta HPOSP0+2
        lda #180
        sta HPOSP0+3
        lda #0
        sta SIZEP0              ; normal
        lda #1
        sta SIZEP0+1            ; double
        lda #3
        sta SIZEP0+2            ; quadruple
        lda #0
        sta SIZEP0+3
        lda #200
        sta HPOSM0
        lda #208
        sta HPOSM0+2
        lda #216
        sta HPOSM0+3
        lda #3
        sta GRACTL              ; players and missiles on
        lda #1
        sta GPRIOR
        ; ---- fine scrolling: HSCROL 2 on the scrolled line
        lda #2
        sta HSCROL
        ; ---- display list interrupt
        lda #<dli
        sta VDSLST
        lda #>dli
        sta VDSLST+1
        lda #<dl
        sta SDLSTL
        lda #>dl
        sta SDLSTL+1
        lda #$3E                ; normal playfield, DL, single-line PMG
        sta SDMCTL
        lda #$C0
        sta NMIEN
.forever:
        jmp .forever

dli:    pha
        lda #$66                ; purple background from the next line
        sta WSYNC
        sta COLBK
        lda #$02
        ldx #8
.wait:  sta WSYNC
        dex
        bne .wait
        sta COLBK
        pla
        rti

msg:    .screen "ANTIC MODE TEXT abc 0123 !#ATARI 65XE ok"

dl:     .byte $70, $70, $70
        .byte $42, <SCR, >SCR           ; mode 2
        .byte $43, <(SCR+40), >(SCR+40) ; mode 3
        .byte $44, <(SCR+80), >(SCR+80) ; mode 4
        .byte $45, <(SCR+120), >(SCR+120)
        .byte $46, <(SCR+160), >(SCR+160)
        .byte $C7, <(SCR+200), >(SCR+200) ; mode 7, DLI on its last line
        .byte $48, <(SCR+256), >(SCR+256) ; mode 8
        .byte $49, <(SCR+256), >(SCR+256)
        .byte $4A, <(SCR+256), >(SCR+256)
        .byte $4B, <(SCR+320), >(SCR+320)
        .byte $0B
        .byte $4C, <(SCR+384), >(SCR+384)
        .byte $0C, $0C, $0C
        .byte $4D, <(SCR+320), >(SCR+320)
        .byte $0D
        .byte $4E, <(SCR+448), >(SCR+448)
        .byte $0E, $0E, $0E
        .byte $4F, <(SCR+512), >(SCR+512)
        .byte $0F, $0F, $0F
        .byte $10                       ; 2 blank lines
        .byte $52, <SCR, >SCR           ; mode 2, horizontally scrolled
        .byte $41, <dl, >dl
        .include "print.inc"
        .run start
