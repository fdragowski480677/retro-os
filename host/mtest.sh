#!/bin/sh
# host/mtest.sh - tests of the 6502 machine: assemble the programs in
# host/m/, put them on a disk pack and run them from the DOS menu in the
# simulator, checking what they print.  Usage: host/mtest.sh [build/sim]
SIM=${1:-build/sim}
D=build/mt
OUT=$D/mtest.$$
mkdir -p $D
pass=0 fail=0

asm() { python3 tools/asm6502.py "host/m/$1" -o "$D/$2" ${3:+-f $3} || exit 1; }
asm systest.asm SYSTEST.XEX
asm hello.asm   HELLO.XEX
asm input.asm   INPUT.XEX
asm gfx.asm     GFX.XEX
asm boot.asm    BOOT.ATR atr
asm cart.asm    CART.CAR car
asm xegs.asm    xegs.rom raw
python3 - <<'EOF' || exit 1
# a 32K XEGS cartridge: banks 0-2 hold their own number, bank 3 the program
fixed = open('build/mt/xegs.rom', 'rb').read()
assert len(fixed) == 8192
img = b''.join(bytes([n]) * 8192 for n in range(3)) + fixed
open('build/mt/XEGS.CAR', 'wb').write(b'CART' + (12).to_bytes(4, 'big') +
                                       (sum(img) & 0xFFFFFFFF).to_bytes(4, 'big') + bytes(4) + img)
open('build/mt/LISTING.LST', 'wb').write(b'10 PRINT "LISTING RAN"\x9b20 END\x9b')
EOF
python3 tools/mkpack.py -o $D/test.pak $D/SYSTEST.XEX $D/HELLO.XEX $D/INPUT.XEX $D/GFX.XEX \
    $D/BOOT.ATR $D/CART.CAR $D/XEGS.CAR $D/LISTING.LST >/dev/null || exit 1
export RETRO_PACK=$D/test.pak
# the menu: A BOOT.ATR  B CART.CAR  C GFX.XEX  D HELLO.XEX  E INPUT.XEX
#           F LISTING.LST  G SYSTEST.XEX  H XEGS.CAR

run() {
    "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed): $1"; cat "$OUT.err"; return 1; }
}
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$'; }
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then pass=$((pass+1)); else
        echo "FAIL: $1"; echo "  expected: $2"; show; fail=$((fail+1)); fi
}

check 'DOS{RET}'                                   'G  SYSTEST  XEX  BINARY FILE'
check 'DOS{RET}'                                   'A  BOOT     ATR  BOOT DISK'
check 'DOS{RET}G{WAIT 150}'                        'DONE 00 BAD'
check 'DOS{RET}G{WAIT 150}'                        'OK POKEY TIMER IRQ'
check 'DOS{RET}D{WAIT 10}X{WAIT 5}'                'KEY=X'
check 'DOS{RET}D{WAIT 10}XY{WAIT 10}'              'LETTER: RUN IT'
check 'DOS{RET}D{WAIT 10}XY{WAIT 10}{RET}'         'READY'
check 'DOS{RET}E{WAIT 5}{STICK 13}{WAIT 3}'        'STICK 0D'
check 'DOS{RET}E{WAIT 5}{TRIG 1}{WAIT 3}'          'TRIG 00'
check 'DOS{RET}E{WAIT 5}{OPTION}{WAIT 3}'          'CONSOL 03'
check 'DOS{RET}E{WAIT 5}k{WAIT 3}'                 'KEY 05'
check 'DOS{RET}C{WAIT 20}'                         'ANTIC MODE TEXT abc 0123'
check 'DOS{RET}A{WAIT 60}'                         'HELLO FROM R:'
check 'DOS{RET}A{WAIT 60}'                         'STATUS 01 10'
check 'DOS{RET}A{WAIT 60}'                         'DRIVE 2 8A'
check 'DOS{RET}A{WAIT 60}{RESET}{WAIT 30}'         'DOSINI CALLS: 02'
check 'DOS{RET}B{WAIT 30}'                         'RAMTOP A0'
check 'DOS{RET}B{WAIT 30}{RESET}{WAIT 30}'         'INIT CALLED 02'
check 'DOS{RET}H{WAIT 30}'                         'XEGS BANKS:00 01 02'
check 'DOS{RET}F{WAIT 30}'                         'LISTING RAN'
check 'DOS{RET}G{WAIT 50}{COLD}{WAIT 20}'          'READY'
check '10 ? "KEPT"{RET}DOS{RET}G{WAIT 50}{RESET}{WAIT 10}{RET}LIST{RET}' '10 ? "KEPT"'
check 'DIM A$(20):OPEN #1,6,0,"D:*.CAR":INPUT #1,A$:? A${RET}' 'CART    CAR 066'
check 'OPEN #1,4,0,"D:NOFILE":? "X"{RET}'          'ERROR-   170'
check 'OPEN #1,8,0,"D:NEW":? "X"{RET}'             'ERROR-   144'

rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "machine: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
