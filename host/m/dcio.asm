; dcio.asm - the D: device from the 6502: a program uses CIO on D2: to format
; a blank disk, write a file, read it back, ask for the status and NOTE the
; position, and meets the error for a missing file. Needs a blank disk in D2:.
        .include "os.inc"
ICAX3   = $034C
ICAX5   = $034E

        .org $2000
start:  ; XIO 254: format D2:
        ldx #$10
        lda #254
        sta ICCOM,x
        jsr setname
        jsr CIOV
        jsr report
        ; OPEN #1,8,0,"D2:OUT.DAT"
        ldx #$10
        lda #3
        sta ICCOM,x
        lda #8
        sta ICAX1,x
        jsr setname2
        jsr CIOV
        jsr report
        ; PUT RECORD
        ldx #$10
        lda #9
        sta ICCOM,x
        lda #<text
        sta ICBAL,x
        lda #>text
        sta ICBAL+1,x
        lda #textend-text
        sta ICBLL,x
        lda #0
        sta ICBLL+1,x
        jsr CIOV
        jsr report
        jsr close
        ; OPEN #1,4,0,"D2:OUT.DAT"
        ldx #$10
        lda #3
        sta ICCOM,x
        lda #4
        sta ICAX1,x
        jsr setname2
        jsr CIOV
        jsr report
        ; GET RECORD into LBUFF
        ldx #$10
        lda #5
        sta ICCOM,x
        lda #<LBUFF
        sta ICBAL,x
        lda #>LBUFF
        sta ICBAL+1,x
        lda #40
        sta ICBLL,x
        lda #0
        sta ICBLL+1,x
        jsr CIOV
        jsr report
        ; show it: PUT RECORD to E:
        ldx #0
        lda #9
        sta ICCOM
        lda #<LBUFF
        sta ICBAL
        lda #>LBUFF
        sta ICBAL+1
        lda #40
        sta ICBLL
        lda #0
        sta ICBLL+1
        jsr CIOV
        ; NOTE
        ldx #$10
        lda #38
        sta ICCOM,x
        jsr CIOV
        jsr report
        jsr print
        .byte "NOTE ", 0
        lda ICAX3+$10+1
        jsr hex8
        lda ICAX3+$10
        jsr hex8
        lda ICAX5+$10
        jsr hex8
        lda #$9B
        jsr putc
        ; STATUS
        ldx #$10
        lda #13
        sta ICCOM,x
        jsr CIOV
        jsr report
        jsr close
        ; OPEN #1,4,0,"D2:NOPE.DAT": file not found
        ldx #$10
        lda #3
        sta ICCOM,x
        lda #4
        sta ICAX1,x
        jsr setname3
        jsr CIOV
        jsr report
        jsr print
        .byte "DONE", $9B, 0
hang:   jmp hang                ; the screen stays for the test to read

close:  ldx #$10
        lda #12
        sta ICCOM,x
        jsr CIOV
        jmp report

report: tya                     ; the status CIO returned
        pha
        jsr print
        .byte "ST ", 0
        pla
        jsr hex8
        lda #$9B
        jmp putc

setname:  lda #<n1
          ldy #>n1
          jmp setn
setname2: lda #<n2
          ldy #>n2
          jmp setn
setname3: lda #<n3
          ldy #>n3
setn:   sta ICBAL,x
        tya
        sta ICBAL+1,x
        rts

n1:     .byte "D2:", $9B
n2:     .byte "D2:OUT.DAT", $9B
n3:     .byte "D2:NOPE.DAT", $9B
text:   .byte "HELLO FROM THE 6502", $9B
textend:
        .include "print.inc"
        .run start
