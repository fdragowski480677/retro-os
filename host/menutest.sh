#!/bin/sh
# host/menutest.sh - the F12 menu: every page and what it does, in the
# simulator. While the menu is open the simulator's text dump is the menu's
# own text (what is on the grid), so the checks read it like a screen.
# Usage: host/menutest.sh [build/sim]
SIM=${1:-build/sim}
D=build/mn
OUT=$D/menutest.$$
mkdir -p $D
pass=0 fail=0
ok() { pass=$((pass+1)); }
bad() { echo "FAIL: $1"; shift; for l in "$@"; do echo "  $l"; done; fail=$((fail+1)); }
run() {
    timeout 120 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$' | head -${1:-14}; }
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then ok; else bad "$1" "expected: $2" "$(show)"; fi
}
check_line() {                              # a line of the machine's screen that is exactly this
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qx -- "  $2" "$OUT.txt"; then ok; else bad "$1" "expected the line: $2" "$(show)"; fi
}
check_not() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then bad "$1" "must not show: $2" "$(show)"; else ok; fi
}

# ---- the disk pack: A BOOT.ATR  B CART.CAR  C DATA.CAS  D HELLO.XEX  E LISTING.LST
python3 tools/asm6502.py host/m/hello.asm -o $D/HELLO.XEX || exit 1
python3 tools/asm6502.py host/m/boot.asm -o $D/BOOT.ATR -f atr || exit 1
python3 tools/asm6502.py host/m/cart.asm -o $D/CART.CAR -f car || exit 1
python3 tools/asm6502.py host/m/clock.asm -o $D/CLOCK.XEX || exit 1
python3 tools/asm6502.py host/m/sound.asm -o $D/SOUND.XEX || exit 1
printf '10 PRINT "LISTING RAN"\233' > $D/LISTING.LST
python3 host/cas.py make $D/DATA.CAS $D/LISTING.LST || exit 1
python3 tools/mkpack.py -o $D/test.pak $D/BOOT.ATR $D/CART.CAR $D/DATA.CAS $D/HELLO.XEX $D/LISTING.LST \
    $D/CLOCK.XEX >/dev/null || exit 1
export RETRO_PACK=$D/test.pak
# the program list, sorted: BOOT.ATR CART.CAR CLOCK.XEX DATA.CAS HELLO.XEX LISTING.LST
B='{WAIT 120}'                              # BASIC is at READY after this

# ---- opening, closing, and the machine going on as if nothing happened
check "$B{F12}{WAIT 2}"                                'PROGRAMS AND DISKS'
check "$B{F12}{WAIT 2}"                                'COLD START (POWER OFF AND ON)'
check_not "$B{F12}{WAIT 2}"                            'LEAVE THE PROGRAM'
check "$B{F12}{WAIT 2}{F12}{WAIT 2}? 6*7{RET}{WAIT 20}" '42'
check_not "$B{F12}{WAIT 2}{F12}{WAIT 5}"               'RETRO OS'
check "$B{F12}{WAIT 2}{ESC}{WAIT 2}? 6*7{RET}{WAIT 20}" '42'
check_not "$B{F12}{WAIT 2}abc{WAIT 3}{F12}{WAIT 5}"    'ABC'          # keys do not reach the machine
check "$B? 1{RET}{F12}{WAIT 2}{F12}{WAIT 5}"           'READY'

# ---- the program list
check "$B{F12}{RET}{WAIT 2}"                           'HELLO.XEX    BINARY FILE'
check "$B{F12}{RET}{WAIT 2}"                           'BOOT.ATR     BOOT DISK'
check "$B{F12}{RET}{WAIT 2}"                           'CART.CAR     CARTRIDGE'
check "$B{F12}{RET}{WAIT 2}"                           'DATA.CAS     CASSETTE TAPE'
check "$B{F12}{RET}{WAIT 2}"                           'LISTING.LST  BASIC LISTING'
check "$B{F12}{RET}{WAIT 2}"                           '1/6'
check "$B{F12}{RET}{END}{WAIT 2}"                      '6/6'
check "$B{F12}{RET}{END}{HOME}{DOWN}{WAIT 2}"          '2/6'
check "$B{F12}{RET}{PGDN}{WAIT 2}"                     '6/6'
check "$B{F12}{RET}h{WAIT 2}"                         '5/6'
check "$B{F12}{RET}{ESC}{WAIT 2}"                      'CASSETTE'    # back at the main page
# ---- running programs from it
check "$B{F12}{RET}h{RET}{WAIT 100}"                   'HELLO FROM THE 6502'
check "$B{F12}{RET}c{RET}{WAIT 100}"                   'CARTRIDGE STARTED'
check "$B{F12}{RET}b{RET}{WAIT 100}"                   'BOOTED, DOSINI CALLS: 01'
check "$B{F12}{RET}l{RET}{WAIT 150}LIST{RET}{WAIT 30}" '10 PRINT "LISTING RAN"'
# ---- while a program runs, the menu offers to leave it
check "$B{F12}{RET}h{RET}{WAIT 100}{F12}{WAIT 2}"      'LEAVE THE PROGRAM, BACK TO BASIC'
check "$B{F12}{RET}h{RET}{WAIT 100}{F12}{END}{UP}{RET}{WAIT 200}" 'READY'
check_not "$B{F12}{RET}h{RET}{WAIT 100}{F12}{END}{UP}{RET}{WAIT 200}" 'HELLO FROM'

# ---- the machine stands still while the menu is open: the frame counter of a program
run "$B{F12}{RET}c{DOWN}{RET}{WAIT 60}{SNAP}{F12}{WAIT 150}{F12}{WAIT 1}{SNAP}" || fail=$((fail+1))
a=$(head -1 $OUT.txt | tr -d ' ')
b=$(head -1 ${OUT}-1.txt | tr -d ' ')
echo "$a $b" | python3 -c "
import sys
a, b = sys.stdin.read().split()
# 150 frames passed with the menu open; the counter may move by a few, not by 150
sys.exit(0 if 0 <= int(b, 16) - int(a, 16) <= 6 else 1)" && ok || bad "the program's clock stands still while the menu is open" "before $a, after $b"
rm -f ${OUT}-*.txt ${OUT}-*.png

# ---- drives
check "$B{F12}{DOWN}{RET}{WAIT 2}"                     'D1: (EMPTY)'
check "$B{F12}{DOWN}{RET}{WAIT 2}"                     'D4: (EMPTY)'
check "$B{F12}{DOWN}{RET}{RET}{WAIT 2}"                'CHOOSE A DISK'
check "$B{F12}{DOWN}{RET}{RET}{WAIT 2}"                'BOOT.ATR'
check_not "$B{F12}{DOWN}{RET}{RET}{WAIT 2}"            'HELLO.XEX'    # only disks are offered
check "$B{F12}{DOWN}{RET}{RET}{RET}{WAIT 2}"           'IN DRIVE D1:'
check "$B{F12}{DOWN}{RET}{RET}{RET}{WAIT 2}"           'D1: BOOT.ATR'
check "$B{F12}{DOWN}{RET}{RET}{RET}{WAIT 2}"           'WRITABLE'
check "$B{F12}{DOWN}{RET}{RET}{RET}p{WAIT 2}"          'READ ONLY'
check "$B{F12}{DOWN}{RET}{RET}{RET}{RET}{WAIT 2}"      'THE DISK IS OUT'
check "$B{F12}{DOWN}{RET}{RET}{RET}{RET}{WAIT 2}"      'D1: (EMPTY)'
check "$B{F12}{DOWN}{RET}{DOWN}b{WAIT 2}"              'D2: BLANK'
check "$B{F12}{DOWN}{RET}{DOWN}b{WAIT 2}"              'A BLANK DISK IS IN THE DRIVE'
check_not "$B{F12}{RET}{F12}{WAIT 5}"                  'RETRO OS'     # F12 closes the whole menu, from any page
# a file mounted from the list (1-4 puts the selected disk in a drive)
check "$B{F12}{RET}3{WAIT 2}"                          'IN DRIVE D3:'
check "$B{F12}{RET}{DOWN}3{WAIT 2}"                    'THAT IS NOT A DISK.'
# a blank disk is a real DOS disk for BASIC: write a file on it and read it back
check_line "$B{F12}{DOWN}{RET}b{F12}{WAIT 3}DIM A\$(9):OPEN #1,8,0,\"D1:T.TXT\":PRINT #1;\"ZQX\":CLOSE #1{RET}{WAIT 60}OPEN #1,4,0,\"D1:T.TXT\":INPUT #1,A\$:PRINT A\$:CLOSE #1{RET}{WAIT 60}" 'ZQX'
# a disk can be saved into the pack and then is in the list
check "$B{F12}{DOWN}{RET}bs{WAIT 2}"                   'SAVED AS DISK1.ATR'
check "$B{F12}{DOWN}{RET}bs{ESC}{UP}{RET}{WAIT 2}"     'DISK1.ATR'

# ---- cassette
check "$B{F12}{DOWN}{DOWN}{RET}{WAIT 2}"               'THE RECORDER IS EMPTY'
check "$B{F12}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}"  'CHOOSE A TAPE'
check "$B{F12}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{RET}{RET}{WAIT 2}" 'TAPE IN THE RECORDER'
check "$B{F12}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{RET}{RET}{WAIT 2}" 'A TAPE IS IN THE RECORDER'
check "$B{F12}{DOWN}{DOWN}{RET}{DOWN}{RET}{WAIT 2}"    'THE TAPE IS REWOUND'
check "$B{F12}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{RET}{WAIT 2}" 'THE TAPE IS OUT'

# ---- cartridge
check "$B{F12}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}"         'NO CARTRIDGE'
check "$B{F12}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{RET}{WAIT 2}" 'CHOOSE A CARTRIDGE'
check "$B{F12}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{RET}{RET}{WAIT 100}" 'CARTRIDGE STARTED'
check "$B{F12}{RET}c{RET}{WAIT 100}{F12}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}" 'A CARTRIDGE IS IN'
check "$B{F12}{RET}c{RET}{WAIT 100}{F12}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{RET}{WAIT 200}" 'READY'

# ---- settings
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}"   'TV SYSTEM'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}"   'PAL'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{RET}{WAIT 2}"  'NTSC'
check_line "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{RET}{F12}{WAIT 3}? PEEK(53268){RET}{WAIT 20}" '15'
check_line "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}{F12}{WAIT 3}? PEEK(53268){RET}{WAIT 20}" '1'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{WAIT 2}" '10 OF 10'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{LEFT}{LEFT}{LEFT}{WAIT 2}" '7 OF 10'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{RET}{WAIT 2}" 'VOLUME                  0 OF 10'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{WAIT 2}" 'JOYSTICK 1 ON W A S D   OFF'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{RET}{WAIT 2}" 'JOYSTICK 1 ON W A S D   ON'
# joysticks: swapped, the stick of port 1 is the one the script moves
check "$B{STICK 14}{WAIT 5}? STICK(0);\"/\";STICK(1){RET}{WAIT 20}" '14/15'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{RET}{F12}{WAIT 3}{STICK 14}{WAIT 5}? STICK(0);\"/\";STICK(1){RET}{WAIT 20}" '15/14'
# BASIC off and on again (a cold start each time)
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 150}{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 2}" 'BASIC (COLD START)      OFF'
check "$B{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 150}{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 150}" 'READY'

# ---- RESET keeps the BASIC program, a cold start does not
check "${B}10 ? \"KEPT\"{RET}{F12}{DOWN}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 100}LIST{RET}{WAIT 20}" '10 ? "KEPT"'
check_not "${B}10 ? \"KEPT\"{RET}{F12}{DOWN}{DOWN}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{WAIT 150}LIST{RET}{WAIT 20}" '10 ? "KEPT"'

# ---- sound: silent while the menu is open, and the volume setting works
python3 - "$SIM" "$D" <<'PY'
import os, subprocess, sys
sim, d = sys.argv[1:]
def peaks(script):
    w = f'{d}/menu.wav'
    env = dict(os.environ, RETRO_WAV=w)
    subprocess.run([sim, script, f'{d}/snd.png'], env=env, check=True, stdout=subprocess.DEVNULL, timeout=120)
    raw = open(w, 'rb').read()[44:]
    frame = 441                                     # samples in 1/50 s at 22050 Hz
    out = []
    for i in range(0, len(raw) - frame + 1, frame):
        part = raw[i:i + frame]
        out.append(max(part) - min(part))
    return out
bad = 0
def check(what, ok, detail=''):
    global bad
    if not ok:
        bad += 1
        print(f'FAIL: {what} {detail}')
    return ok
# a tone, the menu open for 60 frames, the tone again: a gap in the middle, and the tone is back
p = peaks('{WAIT 120}SOUND 0,121,10,8{RET}{WAIT 40}{F12}{WAIT 60}{F12}{WAIT 40}')
loud = [i for i, v in enumerate(p) if v > 20]
check('the tone plays', len(loud) > 40, f'{len(loud)} loud frames')
if loud:
    first, last = loud[0], loud[-1]
    gap = [i for i in range(first, last) if p[i] <= 2]
    check('the menu is silent', len(gap) >= 50, f'{len(gap)} silent frames inside the tone')
    check('the tone is back after it', last - first > 100, f'tone from frame {first} to {last}')
# volume 5 of 10 is a quarter of the loudness of 10 (the steady tone, before and after)
p = peaks('{WAIT 120}SOUND 0,121,10,8{RET}{WAIT 60}{F12}{DOWN}{DOWN}{DOWN}{DOWN}{RET}{DOWN}'
          '{LEFT}{LEFT}{LEFT}{LEFT}{LEFT}{F12}{WAIT 60}')
loud = [i for i, v in enumerate(p) if v > 8 and i >= 100]      # (the boot clicks come before)
if check('there is sound at both volumes', len(loud) > 40):
    runs, start = [], loud[0]
    for prev, i in zip(loud, loud[1:] + [None]):
        if i != prev + 1 and (i is None or i - prev > 5):
            runs.append((start, prev))
            start = i
    if check('two stretches of sound with the menu between', len(runs) == 2, f'{runs}'):
        med = lambda r: sorted(p[r[0] + 5:r[1] - 1])[(r[1] - r[0] - 6) // 2]
        full, half = med(runs[0]), med(runs[1])
        check('volume 5 is a quarter of 10', 0.2 * full < half < 0.3 * full, f'steady peaks {full} and {half}')
print('menu sound:', 'ok' if not bad else f'{bad} failed')
sys.exit(1 if bad else 0)
PY
[ $? -eq 0 ] && ok || fail=$((fail+1))

rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "menu: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
