; cycles.asm - checks of the cycle-exact machine: WSYNC, interrupt timing,
; DMA, scrolling, players moved in mid-line, collisions, banking, PIA.
; Every test leaves one byte; the table at the end says what it should be.
; Prints "BAD name got" for wrong ones and "CYCLES n OK, n BAD".
        .include "os.inc"

PORTA   = $D300
PORTB   = $D301
PACTL   = $D302
PBCTL   = $D303
HPOSP0  = $D000
HPOSM0  = $D004
SIZEP0  = $D008
SIZEM   = $D00C
GRAFP0  = $D00D
GRAFM   = $D011
PRIOR   = $D01B
VDELAY  = $D01C
GRACTL  = $D01D
HITCLR  = $D01E
CONSOL  = $D01F
M0PF    = $D000
P0PF    = $D004
M0PL    = $D008
TRIG0   = $D010
DMACTL  = $D400
CHACTL  = $D401
DLISTL  = $D402
HSCROL  = $D404
VSCROL  = $D405
PMBASE  = $D407
CHBASE  = $D409
WSYNC   = $D40A
VCOUNT  = $D40B
NMIEN   = $D40E
NMIST   = $D40F

N       = $80                   ; number of results so far
CNT     = $82
TMP     = $84
OKS     = $86
BADS    = $87
NAME    = $88
RES     = $0600
BUFFER  = $3F00                 ; a page
PM      = $4000                 ; player/missile memory (2K, one-line)

        .org $2000
start:  sei
        lda #0
        sta N
        sta NMIEN
        sta DMACTL
        sta GRACTL
        jsr vblank

; ---- WSYNC and VCOUNT: lines 64 and 65 have VCOUNT $20, line 66 has $21, and
; it counts in cycle 111. After STA WSYNC the next instruction has one cycle
; before the wait, and goes on in cycle 105.
        jsr line64
        sta WSYNC
        bit $00                 ; *, 105, 106
        lda VCOUNT              ; 107-110
        jsr result
        jsr line64
        sta WSYNC
        bit $0100               ; *, 105-107
        lda VCOUNT              ; 108-111
        jsr result
        jsr line64
        inc WSYNC               ; both writes first: the next one starts in 105
        nop                     ; 105, 106
        lda VCOUNT              ; 107-110
        jsr result
        jsr line64
        inc WSYNC
        bit $00                 ; 105-107
        lda VCOUNT              ; 108-111
        jsr result
        ; a write in cycle 103 is in time for this line, 104 is not
        lda #$20
        jsr waitv
        sta WSYNC
        ldx #19                 ; *, 105
.w1:    dex                     ; 106-113, 0-94 (9 refresh cycles)
        bne .w1
        bit $00                 ; 95-97
        nop                     ; 98, 99
        sta WSYNC               ; 100-103
        lda VCOUNT
        jsr result
        lda #$20
        jsr waitv
        sta WSYNC
        ldx #19
.w2:    dex
        bne .w2
        bit $0100               ; 95-98
        nop                     ; 99, 100
        sta WSYNC               ; 101-104
        lda VCOUNT
        jsr result

; ---- DLI: NMI comes in cycle 8, the interrupt starts in cycle 10 or 11 ------
        ldx #<dl_dli
        ldy #>dl_dli
        lda #$20
        jsr display
        lda #<dli
        sta VDSLST
        lda #>dli
        sta VDSLST+1
        lda #$80
        sta NMIEN
        lda #15                 ; line 30; the DLI is on line 31
        jsr waitv
        sta WSYNC
sled1:  nop                     ; *, 105
        nop                     ; 106, 107
        nop                     ; 108 ...
        nop
        nop
        nop
        nop
        nop                     ; ... 4, 5
        nop                     ; 6, 7
        nop                     ; 8, 9
        nop                     ; 10: not before this one
        nop
        nop
        lda TMP
        sec
        sbc #<sled1
        jsr result
        lda #0
        sta NMIEN
        jsr vblank
        lda #$80
        sta NMIEN
        lda #15
        jsr waitv
        sta WSYNC
sled2:  bit $00                 ; *, 105, 106
        nop                     ; 107, 108
        nop
        nop
        nop
        nop
        nop
        nop
        nop                     ; 7, 8
        nop                     ; 9, 10
        nop                     ; 11
        nop
        nop
        lda TMP
        sec
        sbc #<sled2
        jsr result
        lda #0
        sta NMIEN
        ; NMIST shows the DLI although it is disabled
        jsr vblank
        sta NMIST
        lda #15
        jsr waitv
        sta WSYNC
        pha                     ; *, 105, 106
        pla                     ; 107-110
        lda $0100               ; 111-113, 0
        nop                     ; 1, 2
        lda NMIST               ; 3-6
        and #$80
        jsr result
        jsr vblank
        sta NMIST
        lda #15
        jsr waitv
        sta WSYNC
        pha                     ; *, 105, 106
        pla                     ; 107-110
        lda $0100               ; 111-113, 0
        bit $00                 ; 1-3
        lda NMIST               ; 4-7
        and #$80
        jsr result

; ---- a player moved in mid-line shows twice (write in cycle 89), not at
; ---- $B8 any more if the write comes one cycle later
        lda #0
        sta DMACTL
        lda #$FF
        sta GRAFP0
        lda #$0F                ; missiles 0 and 1 stand where it should be
        sta GRAFM
        lda #$40
        sta HPOSM0
        lda #$B8
        sta HPOSM0+1
        lda #0
        sta SIZEP0
        sta SIZEM
        sta HPOSP0+1
        sta HPOSP0+2
        sta HPOSP0+3
        lda #$40
        sta HPOSP0
        lda #$20
        jsr waitv
        lda #$B8
        sta WSYNC
        sta HITCLR              ; *, 105-107
        ldx #16                 ; 108, 109
.p1:    dex                     ; 79 cycles and 9 for refresh
        bne .p1
        nop
        sta HPOSP0              ; write in 89
        jsr where
        lda #$40
        sta HPOSP0
        lda #$20
        jsr waitv
        lda #$B8
        sta WSYNC
        sta HITCLR
        ldx #16
.p2:    dex
        bne .p2
        bit $00
        sta HPOSP0              ; write in 90
        jsr where

; ---- player sizes: which of four missiles in a row it covers
        lda #$80
        sta GRAFP0
        lda #$60
        sta HPOSP0
        sta HPOSM0
        lda #$61
        sta HPOSM0+1
        lda #$62
        sta HPOSM0+2
        lda #$63
        sta HPOSM0+3
        lda #$AA
        sta GRAFM
        ldy #0
.size:  tya
        pha
        sta SIZEP0
        jsr line64
        sta HITCLR
        sta WSYNC
        jsr covered
        pla
        tay
        iny
        cpy #4
        bne .size

; ---- an image retriggered in mid-image: the new one is ORed to what is left
        lda #$FF
        sta GRAFP0
        lda #0
        sta SIZEP0
        lda #$60
        sta HPOSP0
        lda #$68                ; the second image's last four pixels
        jsr missiles
        lda #$20
        jsr waitv
        sta WSYNC
        sta HITCLR              ; *, 105-107
        lda #$64                ; 108, 109
        ldx #8                  ; 110, 111
.r1:    dex                     ; 39 cycles, to 40
        bne .r1
        sta HPOSP0              ; 42-44, 46: counts from colour clock 97
        sta WSYNC
        jsr covered

; ---- P/M DMA, one-line resolution; VDELAY takes only odd lines' data
        ldx #0
.pm:    txa
        and #1
        beq .even
        lda #$01                ; odd lines: the last pixel
        bne .put
.even:  lda #$80
.put:   sta PM+$400,x
        lda #$03
        sta PM+$300,x           ; missile 0
        inx
        bne .pm
        lda #>PM
        sta PMBASE
        lda #$3C                ; players, missiles, one-line, no playfield
        sta DMACTL
        lda #3
        sta GRACTL
        lda #$60
        sta HPOSP0
        sta HPOSM0
        lda #$66
        sta HPOSM0+1
        lda #0
        sta SIZEP0
        jsr line64
        sta WSYNC
        sta HITCLR
        sta WSYNC
        sta WSYNC
        lda M0PL                ; P0 at $60 (even lines) under missile 0
        and #1
        jsr result
        lda #$10                ; now player 0 only on odd lines: never at $60
        sta VDELAY
        jsr line64
        sta WSYNC
        sta HITCLR
        sta WSYNC
        sta WSYNC
        lda M0PL
        and #1
        jsr result
        lda #0
        sta VDELAY
        sta GRACTL
        sta DMACTL
        sta GRAFP0
        sta GRAFM

; ---- how many times a loop runs in 64 lines: what DMA leaves to the CPU
        ldx #<dl_blank
        ldy #>dl_blank
        lda #$22
        jsr display
        jsr count
        ldx #<dl_mode2
        ldy #>dl_mode2
        lda #$22
        jsr display
        jsr count
        ldx #<dl_mode7
        ldy #>dl_mode7
        lda #$22
        jsr display
        jsr count
        ldx #<dl_modeF
        ldy #>dl_modeF
        lda #$22
        jsr display
        jsr count
        lda #$23                ; wide
        sta DMACTL
        jsr count
        lda #$3E                ; players and missiles too
        sta DMACTL
        jsr count

; ---- horizontal scrolling: byte 3 of a normal line appears at $40 of a
; ---- narrow, scrolled one when HSCROL is 4
        ldx #<dl_scroll
        ldy #>dl_scroll
        lda #$21
        jsr display
        lda #$40
        jsr missiles
        lda #$AA
        sta GRAFM
        lda #4
        jsr scrolled
        lda #5
        jsr scrolled
        lda #7
        jsr scrolled
        lda #8
        jsr scrolled

; ---- vertical scrolling: the first line of the region is shortened, and its
; ---- DLI comes earlier
        ldx #<dl_vscroll
        ldy #>dl_vscroll
        lda #$22
        jsr display
        lda #<dli_line
        sta VDSLST
        lda #>dli_line
        sta VDSLST+1
        ldy #0
.vs:    tya
        pha
        sta VSCROL
        jsr vblank
        lda #$80
        sta NMIEN
        jsr vblank2
        lda #0
        sta NMIEN
        lda TMP
        jsr result
        pla
        clc
        adc #3
        tay
        cpy #9
        bne .vs

; ---- collisions with the playfield, by mode (missile 0 over the marker)
        lda #$FF                ; a character set of solid blocks
        ldx #0
.solid: sta PM+$400,x
        sta PM+$500,x
        sta PM+$600,x
        sta PM+$700,x
        inx
        bne .solid
        lda #>PM+4
        sta CHBASE
.col:   txa
        pha
        lda colmode,x
        sta dl_one
        lda colprior,x
        sta PRIOR
        txa
        pha
        ldx #<dl_coll
        ldy #>dl_coll
        lda #$22
        jsr display
        pla
        tax
        lda colpos,x
        jsr missiles
        jsr vblank
        sta HITCLR
        jsr vblank2
        lda M0PF
        jsr result
        pla
        tax
        inx
        cpx #6
        bne .col
        lda #0
        sta PRIOR
        sta GRAFM
        sta DMACTL

; ---- nobody drives the bus at $D1xx: the last byte on it is read
        lda $D123
        jsr result
        ldx #5
        lda $D7F3,x
        jsr result

; ---- CONSOL lines pulled down read back as 0
        lda #2
        sta CONSOL
        lda CONSOL
        and #7
        jsr result
        lda #8
        sta CONSOL

; ---- PIA: the direction register, pins as inputs, the edge CB2 sees itself
        lda #$38
        sta PACTL
        lda #$F0
        sta PORTA
        lda PORTA
        jsr result
        lda #$3C
        sta PACTL
        lda #$A5
        sta PORTA
        lda PORTA               ; outputs A, joystick 0 centred
        jsr result
        lda #$38
        sta PACTL
        lda #0
        sta PORTA
        lda #$3C
        sta PACTL
        lda #$34
        sta PBCTL
        lda #$3C
        sta PBCTL
        lda #$0C                ; CB2 becomes an input
        sta PBCTL
        lda PBCTL
        jsr result
        lda #$3C
        sta PBCTL
        lda PBCTL
        jsr result

; ---- banking: RAM under the OS ROM, the ROM again, BASIC's ROM
        lda #$FE
        sta PORTB
        lda #$5A
        sta $E000
        lda #$FF
        sta PORTB
        lda $E008               ; the character set: "!"
        sta $E000               ; ignored
        lda #$FE
        sta PORTB
        lda $E000
        jsr result
        lda #$FF
        sta PORTB
        lda #$33
        sta $A000
        lda #$FD                ; BASIC in: RAM is hidden and protected
        sta PORTB
        lda $A000
        eor #$FF
        sta $A000
        lda #$FF
        sta PORTB
        lda $A000
        jsr result

; ---- traps work in a copy of the ROM in RAM, too
        lda #0
        sta CNT
        ldx #$C0
.copy:  cpx #$D0
        bne .page
        ldx #$D8
.page:  stx CNT+1
        ldy #0
.get:   lda (CNT),y
        sta BUFFER,y
        iny
        bne .get
        dec PORTB
.put2:  lda BUFFER,y
        sta (CNT),y
        iny
        bne .put2
        inc PORTB
        ldx CNT+1
        inx
        bne .copy
        dec PORTB
        lda #<text
        sta ICBAL
        lda #>text
        sta ICBAL+1
        lda #14
        sta ICBLL
        lda #0
        sta ICBLL+1
        lda #9
        sta ICCOM
        ldx #0
        jsr CIOV
        tya
        inc PORTB
        jsr result

; ---- done: the OS again, and print
        lda #0
        sta GRACTL
        sta NMIST
        lda #$40
        sta NMIEN
        cli
        lda #0
        sta OKS
        sta BADS
        tax
.check: lda RES,x
        cmp expect,x
        bne .bad
        inc OKS
        bne .next
.bad:   inc BADS
        txa
        pha
        jsr print
        .byte "BAD ", 0
        pla
        pha
        jsr hex8
        jsr print
        .byte " GOT ", 0
        pla
        pha
        tax
        lda RES,x
        jsr hex8
        lda #$9B
        jsr putc
        pla
        tax
.next:  inx
        cpx #expect_end-expect
        bne .check
        lda N
        cmp #expect_end-expect
        beq .all
        inc BADS
.all:   jsr print
        .byte "CYCLES ", 0
        lda OKS
        jsr hex8
        jsr print
        .byte " OK, ", 0
        lda BADS
        jsr hex8
        jsr print
        .byte " BAD", $9B, 0
halt:   jmp halt

text:   .byte "OS RUNS IN RAM", $9B

; ---- helpers ---------------------------------------------------------------

result: ldx N                   ; A is the next result
        sta RES,x
        inc N
        rts

waitv:  cmp VCOUNT              ; wait until VCOUNT has just become A
        beq waitv
.w:     cmp VCOUNT
        bne .w
        rts

vblank: lda #124
        jmp waitv
vblank2:
        jsr vblank
        jmp vblank

line64: pha                     ; returns in cycle 110 of line 64
        lda #$20
        jsr waitv
        pla
        sta WSYNC
        rts

display:                        ; X/Y display list, A DMACTL
        pha
        jsr vblank
        stx DLISTL
        sty DLISTL+1
        pla
        sta DMACTL
        jsr vblank2
        rts

missiles:                       ; four missiles in a row from A
        clc
        sta HPOSM0
        adc #1
        sta HPOSM0+1
        adc #1
        sta HPOSM0+2
        adc #1
        sta HPOSM0+3
        rts

where:  sta WSYNC               ; player 0 under missile 0, 1
        lda M0PL
        and #1
        sta TMP
        lda M0PL+1
        and #1
        asl a
        ora TMP
        jmp result

covered:                        ; player 0 under missiles 0-3
        lda #0
        sta TMP
        ldx #3
.c:     lda M0PL,x
        lsr a
        rol TMP
        dex
        bpl .c
        lda TMP
        jmp result

count:  lda #0
        sta CNT
        sta CNT+1
        lda #24                 ; from line 48
        jsr waitv
        sta WSYNC
        sta WSYNC
.l:     inc CNT
        bne .n
        inc CNT+1
.n:     lda VCOUNT
        cmp #56                 ; to line 112
        bcc .l
        lda CNT
        jmp result

scrolled:
        sta HSCROL
        jsr vblank
        sta HITCLR
        jsr vblank2
        lda #0
        sta TMP
        ldx #3
.s:     lda M0PF,x
        cmp #1                  ; carry if there was a collision
        rol TMP
        dex
        bpl .s
        lda TMP
        jmp result

dli:    pha                     ; where was the CPU?
        txa
        pha
        tsx
        lda $0104,x
        sta TMP
        pla
        tax
        pla
        rti

dli_line:
        pha
        lda VCOUNT
        sta TMP
        pla
        rti

        .include "print.inc"

; ---- display lists ------------------------------------------------------------

        .align 1024
dl_dli: .byte $70, $70, $F0, $70, $41
        .word dl_dli
dl_blank:
        .byte $70, $70, $70, $70, $70, $70, $70, $70, $70, $70, $70, $70, $70, $70, $41
        .word dl_blank
dl_mode2:
        .byte $70, $70, $70, $42
        .word data
        .byte 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, $41
        .word dl_mode2
dl_mode7:
        .byte $70, $70, $70, $47
        .word data
        .byte 7, 7, 7, 7, 7, 7, $41
        .word dl_mode7
dl_scroll:
        .byte $70, $70, $70, $5E
        .word marker
        .byte $41
        .word dl_scroll
dl_vscroll:
        .byte $70, $70, $70, $E2
        .word data
        .byte $22, $02, $41
        .word dl_vscroll
dl_coll:
        .byte $70, $70, $70
dl_one: .byte $4E
        .word center
        .byte $41
        .word dl_coll
        .align 256
dl_modeF:
        .byte $70, $70, $70, $4F
        .word data
        .ds 89, $0F
        .byte $41
        .word dl_modeF

marker: .byte 0, 0, 0, $FF
        .ds 36
center: .ds 20                  ; a normal line; byte 20 (or 10) is at $80
        .byte $9C
        .ds 19
data    = $5000

; modes and PRIOR for the collision tests
colmode:  .byte $4E, $4F, $44, $4F, $4F, $4F
colprior: .byte 0, 0, 0, $40, $80, $C0
colpos:   .byte $80, $80, $80, $80, $83, $80

        .org $5000
        .ds 1024

; ---- what should come out --------------------------------------------------
        .org $5800
expect: .byte $20, $21, $20, $21, $20, $21      ; WSYNC, VCOUNT
        .byte 10, 11, $00, $80                  ; DLI
        .byte 3, 1                              ; moved player
        .byte 1, 3, 1, 15                       ; sizes
        .byte 15                                ; retriggered
        .byte 1, 0                              ; VDELAY
        ; The loop of 17 cycles runs from line 49, cycle 104 to line 111,
        ; cycle 111 (7075 cycles). Stolen per line: 9 for refresh, 1 for an
        ; instruction; mode 2: 40 names (and only 1 refresh) + 40 shapes;
        ; mode 7: 20 + 20; mode F: 40, wide 47 (the last one comes too late);
        ; players and missiles 5.
        .byte 384-256, 225, 307-256, 235, 209, 216
        .byte $0F, $0E, $08, $00                ; HSCROL
        .byte 19, 18, 16                        ; VSCROL
        .byte 2, 4, 8, 0, 1, 0                  ; collisions
        .byte $D1, $D7                          ; floating bus
        .byte 5                                 ; CONSOL
        .byte $F0, $AF, $4C, $3C                ; PIA
        .byte $5A, $33                          ; banking
        .byte 1                                 ; the copied OS
expect_end:
        .run start
