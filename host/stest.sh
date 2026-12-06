#!/bin/sh
# host/stest.sh - what BASIC and 6502 programs sound like: the simulator
# records to a .wav file, and the pitch is measured.  Usage: stest.sh [build/sim]
SIM=${1:-build/sim}
D=build/mt
mkdir -p $D
python3 tools/asm6502.py host/m/sound.asm -o $D/SOUND.XEX || exit 1
python3 tools/asm6502.py host/m/speaker.asm -o $D/SPEAKER.XEX || exit 1
python3 tools/mkpack.py -o $D/sound.pak $D/SOUND.XEX $D/SPEAKER.XEX >/dev/null || exit 1
exec python3 - "$SIM" $D <<'PY'
import os, subprocess, sys, wave
sim, d = sys.argv[1:]
bad = n = 0
def rec(keys, pack=''):
    w = f'{d}/out.wav'
    env = dict(os.environ, RETRO_WAV=w)
    if pack: env['RETRO_PACK'] = pack
    subprocess.run([sim, keys, f'{d}/snd.png'], env=env, check=True, stdout=subprocess.DEVNULL)
    return wave.open(w).readframes(10**9)
def hz(s):
    c = up = 0
    for b in s:
        if not up and b > 133: up = 1; c += 1
        elif up and b < 123: up = 0
    return c * 22050 / len(s)
def check(what, got, want):
    global bad, n
    n += 1
    if abs(got - want) > 5:
        bad += 1; print(f'FAIL: {what}: {got:.0f} Hz, expected {want}')
s = rec('SOUND 0,121,10,8{RET}{WAIT 100}'); check('SOUND 0,121,10,8', hz(s[-22050:]), 260)
s = rec('SOUND 0,121,10,8{RET}{WAIT 20}END{RET}{WAIT 100}'); check('END silences', hz(s[-22050:]), 0)
s = rec('SOUND 0,121,10,8:SOUND 1,60,10,8:SOUND 0,0,0,0{RET}{WAIT 100}'); check('second voice', hz(s[-22050:]), 519)
s = rec('POKE 53761,168:POKE 53760,60{RET}{WAIT 100}'); check('POKE AUDF1', hz(s[-22050:]), 519)
s = rec('DOS{RET}A{WAIT 120}', f'{d}/sound.pak'); check('6502, second tone', hz(s[-11025:]), 519)
# the first tone lasted 50 frames: find its samples by measuring 1/10 s windows
win = [hz(s[i:i+2205]) for i in range(0, len(s)-2205, 2205)]
check('6502, first tone lasts 1 s (windows x 4)', 4*sum(abs(h-260) < 25 for h in win), 40)
s = rec('DOS{RET}A{WAIT 60}{COLD}{WAIT 100}', f'{d}/sound.pak'); check('leaving the program silences', hz(s[-22050:]), 0)
s = rec('DOS{RET}B{WAIT 100}', f'{d}/sound.pak'); check('console speaker', hz(s[-22050:]), 486)
print(f'sound: {n-bad} passed, {bad} failed')
sys.exit(bad != 0)
PY
