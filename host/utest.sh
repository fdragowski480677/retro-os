#!/bin/sh
# host/utest.sh - BASIC on the machine: what a BASIC program can do now that
# it runs on the 65XE's hardware: USR(), players, display lists, interrupts,
# device handlers, scrolling, RESET, power on... The machine code it uses is
# host/m/ubasic.asm; GOSUB 9000 POKEs it into page 6.
# Usage: host/utest.sh [build/sim]
SIM=${1:-build/sim}
D=build/mt
OUT=$D/utest.$$
mkdir -p $D
pass=0 fail=0

python3 tools/asm6502.py host/m/ubasic.asm -o $D/UBASIC.XEX || exit 1
python3 tools/asm6502.py host/m/boot.asm -o $D/BOOT.ATR -f atr || exit 1
python3 tools/mkpack.py -o $D/utest.pak $D/BOOT.ATR >/dev/null || exit 1
# the loader: "GOSUB 9000" POKEs every segment of the machine code
python3 - <<'PY' || exit 1
d = open('build/mt/UBASIC.XEX', 'rb').read()
nums, i = [], 2
while i < len(d):
    a, b = d[i] | d[i + 1] << 8, d[i + 2] | d[i + 3] << 8
    nums += [a, b - a + 1] + list(d[i + 4:i + 4 + b - a + 1])
    i += 4 + b - a + 1
nums.append(0)
lines = ['9000 RESTORE 9100', '9010 READ A:IF A=0 THEN RETURN',
         '9020 READ N:FOR I=0 TO N-1:READ B:POKE A+I,B:NEXT I:GOTO 9010']
for k in range(0, len(nums), 20):
    lines.append('%d DATA %s' % (9100 + k // 20, ','.join(map(str, nums[k:k + 20]))))
open('build/mt/ubasic.txt', 'w').write('\n'.join(lines) + '\n')
PY
LOAD="$(cat $D/ubasic.txt)
"

run() {
    timeout 60 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}
last() { printf '%s\n' "$1" | tail -1; }
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$' | tail -8; }
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then pass=$((pass+1)); else
        echo "FAIL: $(last "$1")"; echo "  expected: $2"; show; fail=$((fail+1)); fi
}
check_not() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then
        echo "FAIL: $(last "$1")"; echo "  must not show: $2"; show; fail=$((fail+1)); else pass=$((pass+1)); fi
}
# the text ends with a line that is exactly this
check_line() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qx -- "  $2" "$OUT.txt"; then pass=$((pass+1)); else
        echo "FAIL: $(last "$1")"; echo "  expected the line: $2"; show; fail=$((fail+1)); fi
}
# pixels: colour clock (.5 = its right half), scan line, Atari colour
pixels() {
    run "$1" || { fail=$((fail+1)); return; }
    if python3 host/mpixels.py "$OUT.png" build/gen/palette.c; then pass=$((pass+1)); else
        echo "  (script: $1)"; fail=$((fail+1)); fi
}

# ---- USR: the arguments on the stack, the result in FR0 ----
USR='10 DIM A$(20):FOR I=1 TO 12:READ B:IF B>=0 THEN A$(I,I)=CHR$(B)
15 NEXT I
'
check "${USR}20 DATA 104,169,52,133,212,169,18,133,213,96,-1,-1
30 ? USR(ADR(A\$)){RET}RUN{RET}"                      '4660'
check "${USR}20 DATA 104,104,133,213,104,133,212,96,-1,-1,-1,-1
30 ? USR(ADR(A\$),1234)+1{RET}RUN{RET}"                '1235'
check "${USR}20 DATA 104,104,133,213,104,133,212,104,104,96,-1,-1
30 ? USR(ADR(A\$),77,300)*2{RET}RUN{RET}"            '154'
check "${USR}20 DATA 104,104,104,104,104,104,133,213,104,133,212,96
30 ? USR(ADR(A\$),1,2,515)+1{RET}RUN{RET}"            '516'
check "$LOAD"'GOSUB 9000{RET}? USR(1536,40000)+1{RET}' '40001'
check "$LOAD"'GOSUB 9000{RET}A=USR(1536,7):? A*2{RET}' '14'
# machine code that never returns: RESET keeps the program
check "$LOAD"'GOSUB 9000{RET}10 ? "KEPT":X=USR(1552){RET}RUN{RET}{WAIT 20}{RESET}{WAIT 20}LIST 10{RET}' '10 ? "KEPT":X=USR(1552)'

# ---- interrupts ----
# a deferred VBI installed with SETVBV counts frames
check "$LOAD"'GOSUB 9000{RET}X=USR(1568):FOR I=1 TO 300:NEXT I:? PEEK(1680)>10;" OK"{RET}' '1 OK'
# a keyboard hook still lets the keys through
check "$LOAD"'GOSUB 9000{RET}POKE 1620,PEEK(520):POKE 1621,PEEK(521):POKE 520,80:POKE 521,6{RET}? PEEK(1681)>5;" OK"{RET}' '1 OK'
# JMP $A000 from an interrupt, 60 times: BASIC starts again and is still there
check "$LOAD"'GOSUB 9000{RET}POKE 548,96:POKE 549,6{RET}{WAIT 100}? PEEK(1682)>59;" ALIVE"{RET}' '1 ALIVE'
# the real-time clock and the beam
check '10 T=PEEK(20):FOR I=1 TO 300:? I;:NEXT I:? PEEK(20)<>T;" OK"{RET}RUN{RET}' '1 OK'
check 'A=PEEK(54283):B=PEEK(54283):? A<>B;" OK"{RET}'          '1 OK'
check '10 FOR I=1 TO 200:V=PEEK(54283):IF V>M THEN M=V
20 NEXT I:? M>100;" OK"{RET}RUN{RET}'                   '1 OK'
check '{STICK 14}? STICK(0){RET}{WAIT 3}'                   '14'
check '{HELP}{WAIT 3}? PEEK(732){RET}'                      '17'    # HELPFG, set by the keyboard interrupt

# ---- a device handler X: added to HATABS ----
X='GOSUB 9000:POKE 812,88:POKE 813,160:POKE 814,6'
check "$LOAD$X{RET}"'OPEN #1,12,0,"X:":PUT #1,81:CLOSE #1:? PEEK(1684)+1{RET}' '82'
check "$LOAD$X{RET}"'OPEN #1,4,0,"X:":GET #1,A:? A:CLOSE #1{RET}'          '65'
check "$LOAD$X{RET}"'DIM A$(10):OPEN #1,4,0,"X:":INPUT #1,A$:? A$:CLOSE #1{RET}' 'ABC'
check "$LOAD$X{RET}"'OPEN #1,12,0,"Y:"{RET}'                                'ERROR-   130'

# ---- players and missiles: PMBASE, HPOSP0, collisions ----
PM='10 POKE 106,PEEK(106)-8:GRAPHICS @
20 PMB=PEEK(106):POKE 54279,PMB
30 FOR I=0 TO 7:POKE PMB*256+512+40+I,255:NEXT I
40 POKE 704,88:POKE 53277,3:POKE 559,46
'
PM0=$(printf '%s' "$PM" | sed 's/@/0/'; echo .); PM0=${PM0%.}
PM7=$(printf '%s' "$PM" | sed 's/@/7/'; echo .); PM7=${PM7%.}
# a player moved by POKE 53248: it ends at colour clock 140, lines 80-95
pixels "$PM0"'50 FOR X=100 TO 140:POKE 53248,X:FOR J=1 TO 20:NEXT J:NEXT X
RUN{RET}{WAIT 400}' <<'LIST'
140 85 58    147 85 58    148 85 94    139 85 94    144 80 58   144 95 58
144 79 94    144 96 94    100 85 94
LIST
# ... and a collision with a playfield 0 pixel is read by PEEK
check "$PM7"'50 POKE 53248,100:COLOR 1:PLOT 55,26:POKE 53278,0
60 FOR J=1 TO 50:NEXT J
70 ? PEEK(53252);" ";PEEK(53253)
RUN{RET}{WAIT 100}'                                       '1 0'

# ---- a display list built with POKEs, fine scrolling ----
DLB='10 GRAPHICS 0:DL=1536:SCR=PEEK(88)+256*PEEK(89)
20 POKE DL,112:POKE DL+1,112:POKE DL+2,112
'
HI='25 POKE SCR+120,40:POKE SCR+121,41
'
# four text rows, the last with "HI"
run "${DLB}"'30 POKE DL+3,66:POKE DL+4,SCR-256*INT(SCR/256):POKE DL+5,INT(SCR/256)
40 FOR I=6 TO 8:POKE DL+I,2:NEXT I:POKE DL+9,65:POKE DL+10,0:POKE DL+11,6
50 POKE 560,0:POKE 561,6:POKE SCR+120,40:POKE SCR+121,41
RUN{RET}{WAIT 20}'
if [ "$(wc -l <"$OUT.txt")" = 4 ] && [ "$(sed -n 4p "$OUT.txt")" = HI ]; then pass=$((pass+1)); else
    echo "FAIL: a display list of four text rows"; show; fail=$((fail+1)); fi
# HSCROL: a block moves right by the number of colour clocks
HS="${DLB}"'30 POKE DL+3,82:POKE DL+4,SCR-256*INT(SCR/256):POKE DL+5,INT(SCR/256)
40 POKE DL+6,65:POKE DL+7,0:POKE DL+8,6
45 FOR I=0 TO 47:POKE SCR+I,0:NEXT I:POKE SCR+20,128
50 POKE 560,0:POKE 561,6
'
pixels "${HS}"'60 POKE 54276,0
RUN{RET}{WAIT 20}' <<'LIST'
112 36 9A    115 36 9A    116 36 94    111 36 94
LIST
pixels "${HS}"'60 POKE 54276,4
RUN{RET}{WAIT 20}' <<'LIST'
112 36 94    115 36 94    116 36 9A    119 36 9A    120 36 94
LIST
# VSCROL: the first of two rows loses its top lines
VS="${DLB}"'30 POKE DL+3,114:POKE DL+4,SCR-256*INT(SCR/256):POKE DL+5,INT(SCR/256)
40 POKE DL+6,34:POKE DL+7,65:POKE DL+8,0:POKE DL+9,6
45 FOR I=0 TO 39:POKE SCR+I,128:POKE SCR+40+I,0:NEXT I
50 POKE 560,0:POKE 561,6
'
pixels "${VS}"'60 POKE 54277,0
RUN{RET}{WAIT 20}' <<'LIST'
150 35 9A    150 36 9A    150 39 9A    150 40 94    150 44 94
LIST
pixels "${VS}"'60 POKE 54277,4
RUN{RET}{WAIT 20}' <<'LIST'
150 35 9A    150 36 94    150 39 94    150 40 94    150 44 00
LIST

# ---- a display list interrupt changes the background half way down ----
pixels "$LOAD"'GOSUB 9000{RET}5 ? CHR$(125)
10 DL=PEEK(560)+256*PEEK(561):POKE DL+15,130
20 POKE 512,128:POKE 513,6:POKE 54286,192
RUN{RET}{WAIT 20}' <<'LIST'
150 100 94    150 110 94    150 125 46    150 200 46
LIST

# ---- BREAK, power off and on, OPTION ----
check '10 GOTO 10{RET}RUN{RET}{WAIT 20}{BREAK}{WAIT 20}'    'STOPPED AT LINE 10'
check_not '10 ? "GONE"{RET}{COLD}{WAIT 20}LIST{RET}'        '10 ? "GONE"'
check '10 ? "GONE"{RET}{COLD}{WAIT 20}'                     'READY'
check_not '{COLD OPTION}{WAIT 30}'                          'READY'
check_not '{COLD OPTION}{WAIT 30}{RESET}{WAIT 30}'          'READY'

# ---- a boot disk, with and without BASIC ----
export RETRO_PACK=$D/utest.pak
check 'DOS{RET}A{WAIT 60}'                                  'BOOTED, DOSINI CALLS: 01'
check_not 'DOS{RET}A{WAIT 60}'                              'READY'
check 'DOS{RET}{SHIFT-A}{WAIT 60}'                          'READY'
check_not 'DOS{RET}{SHIFT-A}{WAIT 60}'                      'BOOTED'
# ... the DOS statement goes to the DOS that was booted
check 'DOS{RET}{SHIFT-A}{WAIT 60}DOS{RET}{WAIT 30}'         'BOOTED, DOSINI CALLS:'
unset RETRO_PACK

rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "utest: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
