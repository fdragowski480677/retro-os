; systest.asm - checks of the 6502 machine and its OS, each printing
; "OK name" or "BAD name xx". The last line is "DONE n BAD".
        .include "os.inc"

CNT     = $80                   ; counters used by interrupt routines
CNT2    = $81
FLAG    = $82
BADS    = $83
TMP     = $84
SAVE    = $86

        .org $2000
start:  lda #0
        sta BADS
        jsr s_test              ; S: first: it reopens the screen
        lda TMP
        sta FLAG
        jsr print
        .byte "SYSTEM TEST", $9B, 0
        lda FLAG
        cmp #2
        bne .sbad
        jsr ok
        .byte "S: PUT/GET", 0
        jmp t_clock
.sbad:  jsr bad
        .byte "S: PUT/GET", 0

; ---- RTCLOK counts frames -------------------------------------------------
t_clock:
        lda RTCLOK+2
        sta TMP
        ldx #0
        ldy #0
.wait:  lda RTCLOK+2
        cmp TMP
        bne .ok
        dex
        bne .wait
        dey
        bne .wait
        lda #1
        jsr bad
        .byte "CLOCK", 0
        jmp t_dvbi
.ok:    jsr ok
        .byte "CLOCK", 0

; ---- deferred VBI installed with SETVBV runs every frame -----------------
t_dvbi: lda #0
        sta CNT
        ldy #<dvbi
        ldx #>dvbi
        lda #7
        jsr SETVBV
        lda #10
        jsr frames
        ldy #<XITVBV            ; take it out again
        ldx #>XITVBV
        lda #7
        jsr SETVBV
        lda CNT
        cmp #9
        bcc .bad
        cmp #12
        bcs .bad
        jsr ok
        .byte "DEFERRED VBI", 0
        jmp t_ivbi
.bad:   jsr bad
        .byte "DEFERRED VBI", 0
        jmp t_ivbi
dvbi:   inc CNT
        jmp XITVBV

; ---- immediate VBI chained in front of SYSVBV ----------------------------
t_ivbi: lda #0
        sta CNT
        lda VVBLKI
        sta SAVE
        lda VVBLKI+1
        sta SAVE+1
        ldy #<ivbi
        ldx #>ivbi
        lda #6
        jsr SETVBV
        lda #5
        jsr frames
        ldy SAVE
        ldx SAVE+1
        lda #6
        jsr SETVBV
        lda CNT
        cmp #4
        bcc .bad
        jsr ok
        .byte "IMMEDIATE VBI", 0
        jmp t_timer
.bad:   jsr bad
        .byte "IMMEDIATE VBI", 0
        jmp t_timer
ivbi:   inc CNT
        jmp SYSVBV

; ---- CDTMV1 counts down and calls CDTMA1 --------------------------------
t_timer:
        lda #0
        sta FLAG
        lda #<tmr1
        sta CDTMA1
        lda #>tmr1
        sta CDTMA1+1
        ldy #4
        ldx #0
        lda #1
        jsr SETVBV
        lda #8
        jsr frames
        lda FLAG
        cmp #1
        beq .ok
        jsr bad
        .byte "TIMER 1", 0
        jmp t_dli
.ok:    jsr ok
        .byte "TIMER 1", 0
        jmp t_dli
tmr1:   inc FLAG
        rts

; ---- display list interrupts: two per frame ------------------------------
t_dli:  lda #0
        sta CNT
        lda #<dli
        sta VDSLST
        lda #>dli
        sta VDSLST+1
        lda SDLSTL              ; the OS's GRAPHICS 0 display list: set the
        sta TMP                 ; DLI bit on two of its lines
        lda SDLSTL+1
        sta TMP+1
        ldy #8
        lda (TMP),y
        ora #$80
        sta (TMP),y
        ldy #12
        lda (TMP),y
        ora #$80
        sta (TMP),y
        lda #$C0
        sta NMIEN
        lda #10
        jsr frames
        lda #$40
        sta NMIEN
        ldy #8
        lda (TMP),y
        and #$7F
        sta (TMP),y
        ldy #12
        lda (TMP),y
        and #$7F
        sta (TMP),y
        lda CNT
        cmp #18
        bcc .bad
        cmp #23
        bcs .bad
        jsr ok
        .byte "DLI", 0
        jmp t_coll
.bad:   jsr bad
        .byte "DLI", 0
        jmp t_coll
dli:    inc CNT
        rti

; ---- collisions: player 0 over the text (lit pixels are PF2), missile 0
; ---- over player 1 ----------------------------------------------------------
t_coll: lda #$FF
        sta GRAFP0              ; written directly, no DMA
        sta GRAFP0+1
        lda #3
        sta GRAFP0+4            ; GRAFM: missile 0
        lda #50                 ; over the first text columns (SYSTEM TEST)
        sta HPOSP0
        lda #150
        sta HPOSP0+1
        sta HPOSM0
        lda #0
        sta SIZEP0
        sta SIZEP0+1
        lda #1
        jsr frames
        sta HITCLR
        lda #2
        jsr frames
        lda P0PF
        sta TMP
        lda M0PL
        sta TMP+1
        lda #0
        sta GRAFP0
        sta GRAFP0+1
        sta GRAFP0+4
        lda TMP
        cmp #4
        bne .bad
        lda TMP+1
        cmp #2
        bne .bad
        jsr ok
        .byte "COLLISIONS", 0
        jmp t_pokey
.bad:   lda TMP
        jsr bad
        .byte "COLLISIONS", 0
        jmp t_pokey

; ---- POKEY timer 1 interrupts ---------------------------------------------
t_pokey:
        lda #0
        sta CNT
        lda #<pirq
        sta VTIMR1
        lda #>pirq
        sta VTIMR1+1
        lda #0
        sta AUDCTL              ; 64 kHz clock
        lda #255
        sta AUDF1               ; 64 kHz / 256 = ~247 interrupts a second
        lda #0
        sta AUDC1
        sei
        lda POKMSK
        ora #1
        sta POKMSK
        sta IRQEN
        cli
        sta STIMER
        lda #10                 ; 0.2 s: about 49
        jsr frames
        sei
        lda POKMSK
        and #$FE
        sta POKMSK
        sta IRQEN
        cli
        lda CNT
        cmp #40
        bcc .bad
        cmp #60
        bcs .bad
        jsr ok
        .byte "POKEY TIMER IRQ", 0
        jmp t_disk
.bad:   jsr bad
        .byte "POKEY TIMER IRQ", 0
        jmp t_disk
pirq:   inc CNT
        pla
        rti

; ---- D: reads files of the disk ---------------------------------------------
t_disk: ldx #$20                ; OPEN #2,4,0,"D:SYSTEST.XEX"
        lda #3
        sta ICCOM,x
        lda #<dname
        sta ICBAL,x
        lda #>dname
        sta ICBAL+1,x
        lda #4
        sta ICAX1,x
        jsr CIOV
        bmi .bad
        ldx #$20                ; GET 2 bytes
        lda #7
        sta ICCOM,x
        lda #<SAVE
        sta ICBAL,x
        lda #0
        sta ICBAL+1,x
        lda #2
        sta ICBLL,x
        lda #0
        sta ICBLL+1,x
        jsr CIOV
        ldx #$20
        lda #12
        sta ICCOM,x
        jsr CIOV
        lda SAVE
        and SAVE+1
        cmp #$FF
        bne .bad
        jsr ok
        .byte "D: READ", 0
        jmp t_fp
.bad:   jsr bad
        .byte "D: READ", 0
        jmp t_fp

; ---- math pack: "3.5" + 1.5 = 5 -------------------------------------------
t_fp:   lda #<num
        sta INBUFF
        lda #>num
        sta INBUFF+1
        lda #0
        sta CIX
        jsr $D800               ; AFP
        bcs .bad
        jsr $DDB6               ; FMOVE: FR1 = 3.5
        lda #<num2
        sta INBUFF
        lda #>num2
        sta INBUFF+1
        lda #0
        sta CIX
        jsr $D800               ; FR0 = 1.5
        jsr $DA66               ; FADD
        jsr $D9D2               ; FPI
        lda FR0
        cmp #5
        bne .bad
        lda #<1234
        sta FR0
        lda #>1234
        sta FR0+1
        jsr $D9AA               ; IFP
        jsr $D8E6               ; FASC: "1234" at (INBUFF)
        ldy #3
        lda (INBUFF),y
        cmp #'4'+$80
        bne .bad
        jsr ok
        .byte "MATH PACK", 0
        jmp t_ops
.bad:   jsr bad
        .byte "MATH PACK", 0
        jmp t_ops

; ---- undocumented opcodes and decimal mode -----------------------------------
t_ops:  lda #$5A
        sta TMP
        lax TMP                 ; A = X = $5A
        cpx #$5A
        bne .bad
        lda #$F0
        ldx #$3C
        sax TMP                 ; $30
        lda TMP
        cmp #$30
        bne .bad
        lda #$2F
        dcp TMP                 ; TMP = $2F, compare: equal
        bne .bad
        sed
        clc
        lda #$19
        adc #$28                ; 47 in BCD
        cld
        cmp #$47
        bne .bad
        jsr ok
        .byte "CPU", 0
        jmp t_ram
.bad:   cld
        jsr bad
        .byte "CPU", 0
        jmp t_ram

; ---- RAM under the OS ROM (PORTB bit 0) -----------------------------------
t_ram:  sei
        lda #0
        sta NMIEN               ; no interrupts while the ROM is away
        lda $E000               ; a byte of the character set
        sta SAVE
        lda PORTB
        and #$FE
        sta PORTB
        lda #$A5
        sta $E000
        lda $E000
        sta TMP
        lda PORTB
        ora #1
        sta PORTB
        lda #$40
        sta NMIEN
        cli
        lda TMP
        cmp #$A5
        bne .bad
        lda $E000
        cmp SAVE
        bne .bad
        jsr ok
        .byte "RAM UNDER ROM", 0
        jmp t_sync
.bad:   jsr bad
        .byte "RAM UNDER ROM", 0
        jmp t_sync

; ---- WSYNC waits for the next line; VCOUNT counts lines in pairs ----------
t_sync: sei
        lda #0
        sta NMIEN
.w0:    lda VCOUNT              ; not near the end of the frame
        cmp #100
        bcs .w0
        lda VCOUNT
        sta TMP
        ldx #20
.l:     sta WSYNC
        dex
        bne .l
        lda VCOUNT
        sec
        sbc TMP
        sta TMP
        lda #$40
        sta NMIEN
        cli
        lda TMP
        cmp #10
        beq .ok
        cmp #11
        beq .ok
        lda TMP
        jsr bad
        .byte "WSYNC", 0
        jmp t_end
.ok:    jsr ok
        .byte "WSYNC", 0

        jmp t_end

; ---- S: in GRAPHICS 3 + text window: put a pixel, read it back ------------
s_test:
        jsr close6
        ldx #$60                ; OPEN #6,12+16,3,"S:"
        lda #3
        sta ICCOM,x
        lda #<sname
        sta ICBAL,x
        lda #>sname
        sta ICBAL+1,x
        lda #28
        sta ICAX1,x
        lda #3
        sta ICAX2,x
        jsr CIOV
        bmi .bad
        lda #7                  ; POSITION 5,5 : PUT #6,2
        sta $55
        lda #0
        sta $56
        lda #5
        sta $54
        ldx #$60
        lda #11
        sta ICCOM,x
        lda #0
        sta ICBLL,x
        sta ICBLL+1,x
        lda #2
        jsr CIOV
        lda #7
        sta $55
        lda #5
        sta $54
        ldx #$60
        lda #7                  ; GET #6
        sta ICCOM,x
        jsr CIOV
        sta TMP
        jsr close6
        ldx #0                  ; back to GRAPHICS 0 for the report
        lda #12
        sta ICCOM,x
        jsr CIOV
        ldx #0
        lda #3
        sta ICCOM,x
        lda #<ename
        sta ICBAL,x
        lda #>ename
        sta ICBAL+1,x
        lda #12
        sta ICAX1,x
        jsr CIOV
        rts
.bad:   lda #$FF
        sta TMP
        rts

t_end:  jsr print
        .byte "DONE ", 0
        lda BADS
        jsr hex8
        jsr print
        .byte " BAD", $9B, 0
.loop:  jmp .loop

; ---- helpers -------------------------------------------------------------------
frames: clc                     ; wait A frames
        adc RTCLOK+2
.w:     cmp RTCLOK+2
        bne .w
        rts

close6: ldx #$60
        lda #12
        sta ICCOM,x
        jmp CIOV

ok:     jsr print
        .byte "OK ", 0
        pla                     ; the name follows the JSR
        sta SAVE
        pla
        sta SAVE+1
        jsr putname
        lda #$9B
        jsr putc
        jmp retname

bad:    sta TMP
        inc BADS
        jsr print
        .byte "BAD ", 0
        pla
        sta SAVE
        pla
        sta SAVE+1
        jsr putname
        lda #' '
        jsr putc
        lda TMP
        jsr hex8
        lda #$9B
        jsr putc
retname:
        lda SAVE+1              ; return past the name's zero byte
        pha
        lda SAVE
        pha
        rts

putname:
        inc SAVE
        bne .nc
        inc SAVE+1
.nc:    ldy #0
        lda (SAVE),y
        beq .end
        jsr putc
        jmp putname
.end:   rts

sname:  .byte "S:", $9B
ename:  .byte "E:", $9B
dname:  .byte "D:SYSTEST.XEX", $9B
num:    .byte "3.5", $9B
num2:   .byte "1.5", $9B
        .include "print.inc"
        .run start
