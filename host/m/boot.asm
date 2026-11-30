; boot.asm - a boot disk. The OS loads the boot sectors, calls the boot
; code at load+6, then DOSINI, then jumps through DOSVEC - and on RESET
; calls DOSINI and jumps through DOSVEC again. The program reads sector 1
; back with DSKINV, asks the drive for its status with SIOV, and installs
; its own device "R:" in HATABS, which CIO then calls like a DOS's D:.
        .include "os.inc"

RESETS  = $80
BUF     = $0600

        .org $0700
        .byte 0                 ; boot flags
        .byte 0                 ; sectors to load (filled in by the assembler)
        .word $0700             ; load address
        .word init              ; DOSINI
boot:   lda #<main
        sta DOSVEC
        lda #>main
        sta DOSVEC+1
        lda #0
        sta RESETS
        clc                     ; boot succeeded
        rts

init:   inc RESETS              ; at boot and on every RESET
        rts

main:   jsr print
        .byte "BOOTED, DOSINI CALLS: ", 0
        lda RESETS
        jsr hex8
        lda #$9B
        jsr putc
        ; ---- read sector 1 into BUF with DSKINV
        lda #1
        sta DUNIT
        lda #$52
        sta DCOMND
        lda #<BUF
        sta DBUFLO
        lda #>BUF
        sta DBUFLO+1
        lda #1
        sta DAUX1
        lda #0
        sta DAUX1+1
        jsr DSKINV
        sty $82
        jsr print
        .byte "DSKINV ", 0
        lda $82
        jsr hex8
        lda #' '
        jsr putc
        lda BUF+2               ; the load address from sector 1: 00 07
        jsr hex8
        lda BUF+3
        jsr hex8
        lda #$9B
        jsr putc
        ; ---- drive status through SIOV
        lda #$31
        sta DDEVIC
        lda #1
        sta DUNIT
        lda #$53
        sta DCOMND
        lda #$40
        sta DSTATS
        lda #<BUF
        sta DBUFLO
        lda #>BUF
        sta DBUFLO+1
        lda #4
        sta DBYTLO
        lda #0
        sta DBYTLO+1
        jsr SIOV
        sty $82
        jsr print
        .byte "STATUS ", 0
        lda $82
        jsr hex8
        lda #' '
        jsr putc
        lda BUF
        jsr hex8
        lda #$9B
        jsr putc
        ; ---- drive 2 is not there
        lda #2
        sta DUNIT
        lda #$52
        sta DCOMND
        jsr DSKINV
        sty $82
        jsr print
        .byte "DRIVE 2 ", 0
        lda $82
        jsr hex8
        lda #$9B
        jsr putc
        ; ---- our own device R: in HATABS
        ldx #0
.find:  lda HATABS,x
        beq .free
        inx
        inx
        inx
        cpx #36
        bne .find
.free:  lda #'R'
        sta HATABS,x
        lda #<rtab
        sta HATABS+1,x
        lda #>rtab
        sta HATABS+2,x
        ldx #$10                ; OPEN #1,4,0,"R:"
        lda #3
        sta ICCOM,x
        lda #<rname
        sta ICBAL,x
        lda #>rname
        sta ICBAL+1,x
        lda #4
        sta ICAX1,x
        jsr CIOV
        ldx #$10                ; INPUT #1: GET RECORD into BUF
        lda #5
        sta ICCOM,x
        lda #<BUF
        sta ICBAL,x
        lda #>BUF
        sta ICBAL+1,x
        lda #40
        sta ICBLL,x
        lda #0
        sta ICBLL+1,x
        jsr CIOV
        ldx #$10
        lda ICBLL,x             ; bytes read, with the EOL
        sta $82
        lda #12
        sta ICCOM,x
        jsr CIOV
        ldx #0                  ; PRINT the record: PUT RECORD
        lda #9
        sta ICCOM,x
        lda #<BUF
        sta ICBAL,x
        lda #>BUF
        sta ICBAL+1,x
        lda #40
        sta ICBLL,x
        lda #0
        sta ICBLL+1,x
        jsr CIOV
        jsr print
        .byte "RECORD LENGTH ", 0
        lda $82
        jsr hex8
        lda #$9B
        jsr putc
.loop:  jmp .loop

; ---- the R: device: GET returns "HELLO FROM R:" and an EOL, again and again
rtab:   .word r_open-1, r_close-1, r_get-1, r_put-1, r_status-1, r_special-1
        jmp r_init
r_open: lda #0
        sta rpos
        ldy #1
        rts
r_close:
r_put:
r_status:
        ldy #1
        rts
r_special:
        ldy #146
        rts
r_init: rts
r_get:  ldx rpos
        lda rtext,x
        inx
        cpx #rlen
        bne .keep
        ldx #0
.keep:  stx rpos
        ldy #1
        rts
rpos:   .byte 0
rtext:  .byte "HELLO FROM R:", $9B
rlen    = * - rtext
rname:  .byte "R:", $9B
        .include "print.inc"
