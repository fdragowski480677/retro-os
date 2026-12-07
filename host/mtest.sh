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
asm cycles.asm  CYCLES.XEX
asm pixels.asm  PIXELS.XEX
asm pause.asm   PAUSE.XEX
asm boot.asm    BOOT.ATR atr
asm cart.asm    CART.CAR car
asm cart4k.asm  ZROM4K.ROM raw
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
    $D/BOOT.ATR $D/CART.CAR $D/XEGS.CAR $D/LISTING.LST $D/ZROM4K.ROM >/dev/null || exit 1
python3 tools/mkpack.py -o $D/cycles.pak $D/CYCLES.XEX $D/PAUSE.XEX $D/PIXELS.XEX >/dev/null || exit 1
export RETRO_PACK=$D/test.pak
# the menu: A BOOT.ATR  B CART.CAR  C GFX.XEX  D HELLO.XEX  E INPUT.XEX
#           F LISTING.LST  G SYSTEST.XEX  H XEGS.CAR  I ZROM4K.ROM (a 4K cartridge)

run() {
    timeout 60 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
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
check 'DOS{RET}D{WAIT 10}XY{WAIT 10}'              'READY'     # the program ended: BASIC is back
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
check 'DOS{RET}I{WAIT 30}'                         'CARTRIDGE STARTED'     # a raw 4K ROM at $B000
check 'DOS{RET}F{WAIT 30}'                         'LISTING RAN'
check 'DOS{RET}G{WAIT 50}{COLD}{WAIT 20}'          'READY'
check '10 ? "KEPT"{RET}DOS{RET}G{WAIT 50}{RESET}{WAIT 10}{RET}LIST{RET}' '10 ? "KEPT"'
check 'DIM A$(20):OPEN #1,6,0,"D:*.CAR":INPUT #1,A$:? A${RET}' 'CART    CAR 066'
check 'OPEN #1,4,0,"D:NOFILE":? "X"{RET}'          'ERROR-   170'

# cycle by cycle: timing, DMA, interrupts, collisions, banking
RETRO_PACK=$D/cycles.pak
check 'DOS{RET}A{WAIT 300}'                        'CYCLES 30 OK, 00 BAD'
check 'DOS{RET}A{WAIT 300}'                        'OS RUNS IN RAM'

# C code that waits: the OS's interrupts and RESET go on
check 'DOS{RET}B{WAIT 20}{CTRL-1}{WAIT 60}{CTRL-1}{WAIT 20}' 'STOPPED'
check 'DOS{RET}B{WAIT 20}{CTRL-1}{WAIT 60}{RESET}{WAIT 30}'  'READY'

# pixels: colour clock (.5 = its right half), scan line, Atari colour
pixels() {
    run "$1" || { fail=$((fail+1)); return; }
    if python3 host/mpixels.py "$OUT.png" build/gen/palette.c; then pass=$((pass+1)); else fail=$((fail+1)); fi
}
pixels 'DOS{RET}C{WAIT 20}' <<'LIST'
# COLBK written in cycle 66 counts from colour clock 133
132 36 56    133 36 C8
# mode E, players over playfields (PRIOR 1)
92 44 02     93 44 28     94 44 CA     95 44 94
96 44 34     97 44 34     104 44 58    105 44 58    112 44 34   114 44 CA
# playfields over players (PRIOR 4)
96 52 34     97 52 28     98 52 CA     99 52 94     104 52 58   105 52 28
# the fifth player: missiles show PF3, above all other playfields
112 60 46    113 60 46    97 60 34
# two players mix (PRIOR $20)
100 68 7C    101 68 7C    97 68 34     104 68 58
# no priority at all: PF0, PF1 mix with players 0, 1; the players hide PF2
96 76 34     97 76 3C     98 76 FE     99 76 34
# hi-res: the hue of PF2 (or of a player), the luminance of PF1
80 84 9A     80.5 84 94   96 84 3A     96.5 84 34   47 84 02
# GTIA modes 9, 10 (one colour clock later) and 11
80 92 03     81 92 03     82 92 0F     83 92 0F     96 92 34    46 92 02
80 100 46    81 100 58    82 100 58    83 100 46    84 100 46   46 100 34
80 108 12    82 108 F2    46 108 00
# mode 4: the third colour is PF2, or PF3 in inverse characters
48 117 28    49 117 94    51 117 CA    129 117 46   128 117 28
# fine scrolling by 3: the pattern starts at colour clock $23
79 124 02    80 124 28    81 124 CA    82 124 94    48 124 28   47 124 02
LIST

rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "machine: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
