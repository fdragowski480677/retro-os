#!/bin/sh
# host/test.sh - type commands into the simulator and check the screen text.
# Usage: host/test.sh [path/to/sim]      (or: make test)
# Add a case: check 'KEYS{RET}' 'text that must appear on the screen'
SIM=${1:-build/sim}
OUT=${TMPDIR:-/tmp}/retro-os-test.$$
pass=0 fail=0

check() {
    "$SIM" "$1" "$OUT.png" >/dev/null || { echo "FAIL (sim crashed): $1"; fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then
        pass=$((pass+1))
    else
        echo "FAIL: $1"; echo "  expected to see: $2"; sed 's/^/  | /' "$OUT.txt" | grep -v '^  | $'
        fail=$((fail+1))
    fi
}

check ''                                   'READY'
check '? 2+3*4{RET}'                       '14'
check '? (2+3)*4,-2^2,2^10{RET}'           '20        4         1024'
check '? 7/2;" ";-7/2{RET}'                '3 -3'
check '? 3>2 AND 1,NOT 0,1=2 OR 0{RET}'    '1         1         0'
check '? $FF,ASC("A"),DPEEK(88){RET}'      '255       65        40000'
check 'PR.1:?2{RET}'                       '2'
check '? "HI";:? "THERE"{RET}'             'HITHERE'
check 'PRNT 1{RET}'                        'ERROR-  PRNT 1'   # the P is inverse on screen
check '? 1/0{RET}'                         'ERROR-  11'
check 'POKE 70000,1{RET}'                  'ERROR-  3'
check 'GR.3{RET}'                          'ERROR-  146'
check '? (-2147483647-1)/-1{RET}'          '-2147483648'
check 'POKE 710,0:? PEEK(710){RET}'        '0'
check 'SE.2,3,4:? PEEK(710){RET}'          '52'
check 'POKE 40000,33{RET}'                 'A RETRO OS'       # column 0 is left of the margin
check 'POKE 82,0{RET}? "X"{RET}'           'X'
check '? 1+1{RET}{UP}{UP}{UP}{UP}{RET}'    '2'
check 'CLS{RET}'                           'READY'
check 'REM HI:POKE 710,0{RET}? PEEK(710){RET}' '148'   # REM swallows the POKE
check '? "A123456789B123456789C123456789D123456789E"{RET}' '  A123456789B123456789C123456789D1234567'  # 2-row line
check 'ABC{LEFT}{LEFT}{DEL}{RET}'          'ERROR-  AC'
check 'AC{LEFT}{INS}B{RET}'                'ERROR-  ABC'

rm -f "$OUT.png" "$OUT.txt"
echo "$pass passed, $fail failed"
[ "$fail" -eq 0 ]
