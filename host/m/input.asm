; input.asm - a program's own keyboard interrupt handler (VKEYBD), the
; joystick through the OS shadows (STICK0, STRIG0) and the console keys.
        .include "os.inc"

LASTKEY = $80
FLAG    = $81
OLDS    = $82
OLDT    = $83
OLDC    = $84

        .org $2000
start:  sei
        lda #<kbd
        sta VKEYBD
        lda #>kbd
        sta VKEYBD+1
        cli
        lda #$FF
        sta OLDS
        sta OLDT
        sta OLDC
        lda #0
        sta FLAG
        jsr print
        .byte "INPUT TEST", $9B, 0
loop:   lda RTCLOK+2
.w:     cmp RTCLOK+2
        beq .w
        lda FLAG
        beq .nokey
        lda #0
        sta FLAG
        jsr print
        .byte "KEY ", 0
        lda LASTKEY
        jsr hex8
        jsr print
        .byte " SKSTAT ", 0
        lda SKSTAT
        jsr hex8
        lda #$9B
        jsr putc
.nokey: lda STICK0
        cmp OLDS
        beq .nos
        sta OLDS
        jsr print
        .byte "STICK ", 0
        lda OLDS
        jsr hex8
        lda #$9B
        jsr putc
.nos:   lda STRIG0
        cmp OLDT
        beq .not
        sta OLDT
        jsr print
        .byte "TRIG ", 0
        lda OLDT
        jsr hex8
        lda #$9B
        jsr putc
.not:   lda CONSOL
        and #7
        cmp OLDC
        beq loop
        sta OLDC
        jsr print
        .byte "CONSOL ", 0
        lda OLDC
        jsr hex8
        lda #$9B
        jsr putc
        jmp loop

kbd:    lda KBCODE              ; the OS pushed A before jumping here
        sta LASTKEY
        inc FLAG
        pla
        rti

        .include "print.inc"
        .run start
