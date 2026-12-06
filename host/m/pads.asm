; pads.asm - prints the two joysticks and their buttons, as the OS reports
; them in STICK0/1 and STRIG0/1, whenever one changes: "S0 0E", "T1 00".
        .include "os.inc"

STICK1  = $0279
STRIG1  = $0285
OLD     = $80                   ; the last values: S0 S1 T0 T1
SAVEX   = $84

        .org $2000
start:  ldx #3
        lda #$FF
.init:  sta OLD,x
        dex
        bpl .init
        jsr print
        .byte "PADS", $9B, 0
loop:   lda RTCLOK+2
.w:     cmp RTCLOK+2
        beq .w
        lda STICK0
        ldx #0
        jsr check
        lda STICK1
        ldx #1
        jsr check
        lda STRIG0
        ldx #2
        jsr check
        lda STRIG1
        ldx #3
        jsr check
        jmp loop

; A = new value of item X: if it changed, print its name and the value
check:  cmp OLD,x
        beq .same
        sta OLD,x
        stx SAVEX               ; putc uses X
        pha
        lda names,x
        jsr putc
        ldx SAVEX
        lda digits,x
        jsr putc
        lda #' '
        jsr putc
        pla
        jsr hex8
        lda #$9B
        jsr putc
.same:  rts

names:  .byte "SSTT"
digits: .byte "0101"
        .include "print.inc"
        .run start
