; print.inc - output helpers for the test programs (through CIO, IOCB #0).
;   print:   JSR print / .byte "TEXT", $9B, 0   - prints the inline text
;   hex8:    A as two hex digits
;   putc:    A as one character

PTR     = $CB                   ; free page-zero bytes ($CB-$CE)

print:  pla                     ; the return address points at the text - 1
        sta PTR
        pla
        sta PTR+1
.next:  inc PTR
        bne .nocarry
        inc PTR+1
.nocarry:
        ldy #0
        lda (PTR),y
        beq .done
        jsr putc
        jmp .next
.done:  lda PTR+1               ; return after the zero byte
        pha
        lda PTR
        pha
        rts

putc:   ldx #0                  ; PUT CHARS with length 0: the byte in A
        stx ICBLL
        stx ICBLL+1
        ldy #11
        sty ICCOM
        jmp CIOV

hex8:   pha
        lsr a
        lsr a
        lsr a
        lsr a
        jsr .digit
        pla
        and #$0F
.digit: cmp #10
        bcc .num
        adc #6                  ; carry is set: +7
.num:   adc #'0'
        jmp putc
