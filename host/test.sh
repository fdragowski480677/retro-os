#!/bin/sh
# host/test.sh - type sessions into the simulator and check the screen text.
# Usage: host/test.sh [path/to/sim]      (or: make test)
#   check     'KEYS'  'text that must be on the screen'
#   check_not 'KEYS'  'text that must NOT be on the screen'
SIM=${1:-build/sim}
OUT=${TMPDIR:-/tmp}/retro-os-test.$$
pass=0 fail=0

run() {
    timeout 60 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}

show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | $'; }

check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then pass=$((pass+1)); else
        echo "FAIL: $1"; echo "  expected: $2"; show; fail=$((fail+1)); fi
}

check_last() {          # the last non-empty line of the screen
    run "$1" || { fail=$((fail+1)); return; }
    last=$(grep -v '^ *$' "$OUT.txt" | tail -1 | sed 's/^ *//')
    if [ "$last" = "$2" ]; then pass=$((pass+1)); else
        echo "FAIL: $1"; echo "  last line should be: $2"; show; fail=$((fail+1)); fi
}

check_noline() {        # no screen line is exactly this text
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qx -- "  $2" "$OUT.txt"; then
        echo "FAIL: $1"; echo "  must not show the line: $2"; show; fail=$((fail+1)); else pass=$((pass+1)); fi
}

check_not() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then
        echo "FAIL: $1"; echo "  must not show: $2"; show; fail=$((fail+1)); else pass=$((pass+1)); fi
}

# power on, memory map
check ''                                       'READY'
check '? FRE(0){RET}'                          '37902'
check '? PEEK(88)+256*PEEK(89){RET}'           '40000'
check '? PEEK(560)+256*PEEK(561){RET}'         '39968'
check '? PEEK(106);" ";PEEK(710){RET}'         '160 148'

# numbers, Atari style
check '? 1/3{RET}'                             '0.3333333333'
check '? 2/3{RET}'                             '0.6666666666'
check '? 10/3{RET}'                            '3.33333333'
check '? 1E10;" ";0.001{RET}'                  '1E+10 1.0E-03'
check '? -7/2;" ";INT(-1.5){RET}'              '-3.5 -2'
check '? 1,2{RET}'                             '1         2'
check 'DEG:? SIN(30){RET}'                     '0.5'
check '? CHR$(65);ASC("B");STR$(12);VAL("3.5"){RET}' 'A66123.5'
check '? "ABC"<"ABD";3>2 AND 1{RET}'           '11'
check '? RND(0)<1{RET}'                        '1'

# errors and messages
check 'PRIMT 1{RET}'                           'ERROR-   PRIMT 1'
check '? 1/0{RET}'                             'ERROR-   11'
check_last '? 1/0{RET}'                        'ERROR-   11'
check '10 ? 1/0{RET}RUN{RET}'                  'ERROR-   11 AT LINE 10'
check '10 STOP{RET}RUN{RET}'                   'STOPPED AT LINE 10'
check '10 STOP{RET}20 ? "CONT OK"{RET}RUN{RET}CONT{RET}' 'CONT OK'
check '10 TRAP 100:? 1/0{RET}100 ? "TRAPPED";PEEK(195){RET}RUN{RET}' 'TRAPPED11'
check 'RETURN{RET}'                            'ERROR-   16'
check 'NEXT I{RET}'                            'ERROR-   13'
check 'GOTO 999{RET}'                          'ERROR-   12'
check 'A$="X"{RET}'                            'ERROR-   9'
check 'PLOT 1,1{RET}'                          'ERROR-   133'
check 'LPRINT 1{RET}'                          'ERROR-   138'
check 'LOAD "D:GAME"{RET}'                     'ERROR-   130'
check '10 PRIMT 1{RET}LIST{RET}'               '10 ERROR-   PRIMT 1'
check '10 PRIMT 1{RET}RUN{RET}'                'ERROR-   17 AT LINE 10'
check '{CAPS}print 1{RET}'                     'ERROR-   print 1'

# program flow
check '10 IF 1 THEN 30{RET}20 ? "NO"{RET}30 ? "YES"{RET}RUN{RET}' 'YES'
check_noline '10 IF 0 THEN ? "A":? "B"{RET}20 ? "C"{RET}RUN{RET}' 'B'
check '10 X=2:ON X GOTO 20,30{RET}20 ? "TWENTY":END{RET}30 ? "THIRTY"{RET}RUN{RET}' 'THIRTY'
check 'FOR I=3 TO 1 STEP -1:? I;:NEXT I{RET}'  '321'
check '10 GOSUB 100:? "BACK":END{RET}100 ? "SUB";:RETURN{RET}RUN{RET}' 'SUBBACK'
check '10 INPUT A,B:? A+B{RET}RUN{RET}3,4{RET}' '7'
check '10 DIM B$(5):READ A,B$:? A;B${RET}20 DATA 42,HI{RET}RUN{RET}' '42HI'
check 'DIM A$(20):A$="HELLO":A$(LEN(A$)+1)=" WORLD":? A${RET}' 'HELLO WORLD'

# LIST shows the long keyword names and Atari spacing
check '10 PR."HI":GR.0{RET}LIST{RET}'          '10 PRINT "HI":GRAPHICS 0'
check '10 P.#1,1,1{RET}LIST{RET}'              '10 POINT #1,1,1'
check '10 IF A=1 THEN PRINT "X"{RET}LIST{RET}' '10 IF A=1 THEN PRINT "X"'
check '10 FORI=1TO9STEP2:NEXTI{RET}LIST{RET}'  '10 FOR I=1 TO 9 STEP 2:NEXT I'
check '10 A=NOT B AND C OR D{RET}LIST{RET}'    '10 A= NOT B AND C OR D'

# graphics
check 'GR.8:? PEEK(88)+256*PEEK(89){RET}'      '33104'
check 'GR.3:COLOR 1:PLOT 5,5:LOCATE 5,5,C:? C{RET}' '1'
check 'GR.2:? #6;"BIG"{RET}'                   'READY'

# cassette in RAM, RESET, Self Test
check '10 ? "TAPE OK"{RET}CSAVE{RET}{RET}NEW{RET}CLOAD{RET}{RET}RUN{RET}' 'TAPE OK'
check '10 ? "KEPT"{RET}BYE{RET}{WAIT 10}{RESET}LIST{RET}' '10 ? "KEPT"'
check '10 ? 1{RET}X=USR(58487){RET}? FRE(0){RET}' '37902'

# timing: FOR I=1 TO 1000:NEXT I takes about 2.2 s (110 frames) on the real machine
check 'T=PEEK(19)*256+PEEK(20):FOR I=1 TO 1000:NEXT I:D=PEEK(19)*256+PEEK(20)-T:? "OK";D>=105 AND D<=115{RET}{WAIT 400}' 'OK1'
# ... and the cost follows the work: 100 SINs take far longer than a loop of nothing
check 'T=PEEK(19)*256+PEEK(20):FOR I=1 TO 100:X=SIN(I):NEXT I:D=PEEK(19)*256+PEEK(20)-T:? "OK";D>=50{RET}{WAIT 400}' 'OK1'

# math pack: underflow is zero, a zero exponent is no exponent, ZFR0 clears FR0 only (it is LDX #FR0 before ZF1)
check '? 10^-99;" ";EXP(-1000){RET}'          '0 0'
check '? 1E0{RET}'                            'ERROR-   ? 1E0'
check 'POKE 1536,104:POKE 1537,32:POKE 1538,68:POKE 1539,218:POKE 1540,96{RET}POKE 212,64:POKE 213,1:POKE 224,7:X=USR(1536):? PEEK(212);PEEK(213);PEEK(224){RET}' '007'

check '? EXP(1000){RET}'                       'ERROR-   3'
check '? 10^100{RET}'                          'ERROR-   11'

rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
