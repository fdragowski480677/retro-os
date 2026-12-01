; pixels.asm - a picture that shows how colours come about: priorities,
; mixed colours, the fifth player, hi-res luminance, the GTIA modes, fine
; scrolling, and a colour register changed in mid-line. Rows of 8 lines from
; line 32 on; host/mtest.sh knows which pixel has to have which colour.
        .include "os.inc"

HPOSP0  = $D000
HPOSM0  = $D004
GRAFP0  = $D00D
GRAFM   = $D011
COLPM0  = $D012
COLPF0  = $D016
COLBK   = $D01A
PRIOR   = $D01B
DMACTL  = $D400
DLISTL  = $D402
HSCROL  = $D404
WSYNC   = $D40A
VCOUNT  = $D40B
NMIEN   = $D40E

        .org $2000
start:  sei
        lda #0
        sta NMIEN
        ldx #8
.col:   lda colors,x
        sta COLPM0,x
        dex
        bpl .col
        lda #$FF
        sta GRAFP0
        sta GRAFP0+1
        lda #$03
        sta GRAFM
        lda #$60
        sta HPOSP0
        lda #$64
        sta HPOSP0+1
        lda #$70
        sta HPOSM0
        lda #3
        sta HSCROL
        lda #<dlist
        sta DLISTL
        lda #>dlist
        sta DLISTL+1
        lda #$22
        sta DMACTL

frame:  lda #15                 ; line 30
.w:     cmp VCOUNT
        bne .w
        sta WSYNC
        sta WSYNC               ; line 31, cycle 105
        lda #1
        sta PRIOR
        lda #7                  ; the first row: COLBK changes in mid-line
        sta $80
.line:  sta WSYNC
        dec $80                 ; *, 105-108
        lda #$56                ; 109, 110
        sta COLBK               ; 111-113, 0: before the line begins to show
        ldy #10                 ; 1, 2
.d:     dey                     ; 49 cycles: 3-24, 26-28 ... 57 is the last
        bne .d                  ; refresh: to 60
        ldx #$C8                ; 61, 62
        stx COLBK               ; 63-66: counts from colour clock 133
        lda $80
        bne .line
        sta WSYNC
        lda #$02
        sta COLBK
        ldy #0
.row:   ldx #8                  ; the other rows: one value of PRIOR each
        lda priors,y
        sta PRIOR
.l8:    sta WSYNC
        dex
        bne .l8
        iny
        cpy #11
        bne .row
        jmp frame

colors: .byte $34, $58, $00, $00, $28, $CA, $94, $46, $02
priors: .byte $01, $04, $11, $21, $00, $01, $41, $81, $C1, $01, $01

        .align 1024
dlist:  .byte $70, $70, $70     ; 8-31
        .byte $70               ; 32
        .byte $4E               ; 40: row 1
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4E
        .word pixel
        .byte $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel
        .byte $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel
        .byte $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel
        .byte $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel, $4D, <pixel, >pixel
        .byte $4F, <dots, >dots, $4F, <dots, >dots, $4F, <dots, >dots, $4F, <dots, >dots
        .byte $4F, <dots, >dots, $4F, <dots, >dots, $4F, <dots, >dots, $4F, <dots, >dots
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia, $4F, <gtia, >gtia
        .byte $44, <chars, >chars
        .byte $5D, <pixel, >pixel, $5D, <pixel, >pixel, $5D, <pixel, >pixel, $5D, <pixel, >pixel
        .byte $41
        .word dlist

        .org $3000
pixel:  .ds 48, $1B             ; BK PF0 PF1 PF2
dots:   .ds 40, $AA
gtia:   .ds 40, $1F             ; pixels 1 and 15
chars:  .ds 20, $21             ; "A", normal and inverse
        .ds 20, $A1
        .run start
