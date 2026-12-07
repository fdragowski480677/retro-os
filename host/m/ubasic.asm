; ubasic.asm - machine code that BASIC programs (host/utest.sh) POKE into
; page 6 and use: USR(), vertical blank routines, a keyboard hook, a
; display list interrupt and a device handler "X:" in HATABS.
        .include "os.inc"

COUNT   = $0690         ; counted by the deferred VBI
KEYS    = $0691         ; counted by the keyboard hook
AGAIN   = $0692         ; counted by the VBI that jumps to BASIC
POS     = $0693         ; where X: is in its text
LAST    = $0694         ; the last byte put to X:

        .org $0600      ; USR(1536,n) returns n
usr1:   pla
        pla
        sta FR0+1
        pla
        sta FR0
        rts

        .org $0610      ; USR(1552) never returns
spin:   pla
.l:     jmp .l

        .org $0620      ; USR(1568) installs the deferred VBI at $0640
setvbv: pla
        lda #7
        ldx #>vbi
        ldy #<vbi
        jsr SETVBV
        rts

        .org $0640
vbi:    inc COUNT
        jmp XITVBV

        .org $0650      ; a keyboard hook: counts, then goes on to the old one
kbhook: inc KEYS
        jmp $FFFF       ; patched by the program

        .org $0660      ; VBI: 60 times JMP $A000, BASIC's start
again:  inc AGAIN
        lda AGAIN
        cmp #60
        bcs .done
        jmp $A000
.done:  jmp XITVBV

        .org $0680      ; a display list interrupt: the background changes
dli:    pha
        lda #$46
        sta $D40A       ; WSYNC
        sta $D018       ; COLPF2
        pla
        rti

        .org $06A0      ; the handler table of X: (see HATABS)
xtab:   .word xopen-1, xclose-1, xget-1, xput-1, xstatus-1, xstatus-1
        jmp xstatus

        .org $06C0
xopen:  lda #0
        sta POS
xstatus:
xclose: ldy #1
        rts
xget:   lda POS
        cmp #3
        bcs .eol
        clc
        adc #'A'
        inc POS
        ldy #1
        rts
.eol:   lda #0
        sta POS
        lda #$9B
        ldy #1
        rts
xput:   sta LAST
        ldy #1
        rts
