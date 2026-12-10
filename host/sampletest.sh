#!/bin/sh
# host/sampletest.sh - the sample programs in samples/ start and do what
# they are meant to: the scroller scrolls, the game scores a round, the tune
# plays its first note. They are run from the F12 menu, so this tests that
# too. Usage: host/sampletest.sh [build/sim]
SIM=${1:-build/sim}
D=build/sm
OUT=$D/sampletest.$$
mkdir -p $D
pass=0 fail=0
ok() { pass=$((pass+1)); }
bad() { echo "FAIL: $1"; shift; for l in "$@"; do echo "  $l"; done; fail=$((fail+1)); }
for s in lights bumpers tune; do
    python3 tools/asm6502.py samples/$s.asm -o $D/$(echo $s | tr a-z A-Z).XEX || exit 1
done
python3 tools/mkpack.py -o $D/samples.pak $D/BUMPERS.XEX $D/LIGHTS.XEX $D/TUNE.XEX >/dev/null || exit 1
export RETRO_PACK=$D/samples.pak
B='{WAIT 100}'
# the pack, sorted: BUMPERS.XEX  LIGHTS.XEX  TUNE.XEX; the menu opens on the first
run() { timeout 120 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }; }

# the scroller: its first text line is different 20 frames later (a whole character per 4 frames)
run "$B{F12}{RET}l{RET}{WAIT 30}{SNAP}{WAIT 20}{SNAP}" || fail=$((fail+1))
a=$(head -1 $OUT.txt); b=$(head -1 $OUT-1.txt)
[ -n "$a" ] && [ "$a" != "$b" ] && ok || bad "the scroller's banner moves" "'$a'" "'$b'"
grep -q "SCROLLING\|RETRO OS\|LIGHTS\|CITY\|65XE\|HSCROL\|ROM" $OUT.txt && ok || bad "the scroller shows its text" "$(cat $OUT.txt)"
rm -f $OUT-*.txt $OUT-*.png

# the game: score line at the start, and a round is lost by driving out of the ring
run "$B{F12}{RET}{RET}{WAIT 20}" || fail=$((fail+1))
grep -q "PLAYER 1: 0  FIRE = BURST  PLAYER 2: 0" $OUT.txt && ok || bad "the game shows its score line" "$(cat $OUT.txt)"
run "$B{F12}{RET}{RET}{WAIT 20}{STICK 7}{WAIT 120}" || fail=$((fail+1))
grep -q "PLAYER 2: 1" $OUT.txt && ok || bad "player 1 drives out of the ring and player 2 scores" "$(cat $OUT.txt)"
run "$B{F12}{RET}{RET}{WAIT 20}{STICK 7}{WAIT 220}" || fail=$((fail+1))
grep -q "PLAYER 1: 0" $OUT.txt && ok || bad "after the pause the next round starts" "$(cat $OUT.txt)"

# the tune: the first note is E4, 329.6 Hz; then it goes on
python3 - "$SIM" "$D" <<'PY' && ok || fail=$((fail+1))
import os, subprocess, sys
sim, d = sys.argv[1:]
w = f'{d}/tune.wav'
subprocess.run([sim, '{WAIT 100}{F12}{RET}t{RET}{WAIT 150}', f'{d}/t.png'], env=dict(os.environ, RETRO_WAV=w),
               check=True, stdout=subprocess.DEVNULL, timeout=120)
raw = open(w, 'rb').read()[44:]
frame = 441                                         # samples in 1/50 s
peaks = [max(raw[i:i + frame]) - min(raw[i:i + frame]) for i in range(0, len(raw) - frame + 1, frame)]
loud = [i for i, p in enumerate(peaks) if p > 20 and i > 100]
if len(loud) < 60:
    print('FAIL: the tune is not playing:', len(loud), 'loud frames'); sys.exit(1)
a = loud[0]
seg = raw[(a + 1) * frame:(a + 9) * frame]          # the second to the ninth frame of the first note
import math
x = [v - 128 for v in seg]
best, hz = 0, 0
for f in range(100, 800, 4):                       # the strongest frequency in the note
    c = sum(x[i] * math.cos(2 * math.pi * f * i / 22050) for i in range(0, len(x), 2))
    s = sum(x[i] * math.sin(2 * math.pi * f * i / 22050) for i in range(0, len(x), 2))
    if c * c + s * s > best:
        best, hz = c * c + s * s, f
if abs(hz - 330) > 12:
    print(f'FAIL: the first note should be about 330 Hz, the strongest tone is {hz} Hz'); sys.exit(1)
PY
rm -f "$OUT.png" "$OUT.txt" "$OUT.err"
echo "samples: $pass passed, $fail failed"
[ "$fail" -eq 0 ]
