#!/bin/sh
# host/ctest.sh - the cassette recorder: CSAVE and CLOAD through a .CAS tape,
# the tape file CSAVE leaves in the disk pack (checked by host/cas.py, which
# shares no code with the kernel), a tape made elsewhere, errors, the boot
# from tape with START, SIOV's cassette device, and a program that reads the
# tape's bytes from POKEY in real time. Usage: host/ctest.sh [build/sim]
SIM=${1:-build/sim}
D=build/ct
OUT=$D/ctest.$$
CAS="python3 host/cas.py"
mkdir -p $D
pass=0 fail=0
ok() { pass=$((pass+1)); }
bad() { echo "FAIL: $1"; shift; for l in "$@"; do echo "  $l"; done; fail=$((fail+1)); }
run() {
    timeout 120 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$' | tail -8; }
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then ok; else bad "$1" "expected: $2" "$(show)"; fi
}
s() { for l in "$@"; do printf '%s{RET}{WAIT 40}' "$l"; done; }

python3 tools/asm6502.py host/m/tapebits.asm -o $D/TAPEBITS.XEX || exit 1
python3 tools/asm6502.py host/m/tapesio.asm -o $D/TAPESIO.XEX || exit 1
python3 tools/asm6502.py host/m/boot.asm -o $D/BOOT.ATR -f atr || exit 1
python3 tools/mkpack.py -o $D/prog.pak --free 65536 $D/TAPEBITS.XEX $D/TAPESIO.XEX >/dev/null || exit 1

# ---- CSAVE, and the tape it leaves in the pack -------------------------------------------
cp $D/prog.pak $D/w.pak
export RETRO_PACK=$D/w.pak RETRO_PACK_SAVE=1
check "$(s '10 PRINT "TAPE OK"' 'CSAVE' '' 'SAVE "D:T.BAS"' NEW 'CLOAD' '' RUN){WAIT 150}" "TAPE OK"
python3 tools/mkpack.py list $D/w.pak | grep -q 'TAPE001.CAS .* saved' && ok || bad "CSAVE leaves TAPE001.CAS in the pack" "$(python3 tools/mkpack.py list $D/w.pak)"
rm -rf $D/x; python3 tools/mkpack.py extract $D/w.pak $D/x
# (SAVE and CSAVE both put the line that is being executed after the program, and
# the pointers in the first 14 bytes follow from it: compare the program itself)
if $CAS check $D/x/TAPE001.CAS $D/x/T.BAS 14 30 && $CAS check $D/x/TAPE001.CAS $D/x/T.BAS 0 12; then ok; else bad "the tape holds what SAVE puts in a file"; fi
$CAS records $D/x/TAPE001.CAS | head -2 | grep -q 'gap  3000 ms  control F[CA]' && ok || bad "the first record follows a long silence" "$($CAS records $D/x/TAPE001.CAS)"
$CAS records $D/x/TAPE001.CAS | tail -1 | grep -q 'control FE' && ok || bad "the tape ends with an end record"
unset RETRO_PACK RETRO_PACK_SAVE

# ---- CLOAD from a tape made elsewhere ------------------------------------------------------
$CAS make $D/t.cas $D/x/T.BAS
export RETRO_CAS=$D/t.cas
check "$(s CLOAD '' RUN)" "TAPE OK"
# a longer program: several records and a short one at the end
python3 - <<'PY'
lines = ''.join('%d REM %s\n' % (10 * i, 'X' * 30) for i in range(1, 30))
open('build/ct/long.txt', 'w').write(lines + '999 PRINT "LONG DONE"\n')
PY
check "$(printf 'ENTER "D:LONG.TXT"{RET}{WAIT 5}')" "READY" 2>/dev/null
unset RETRO_CAS
# the long one: typed in as lines, saved by CSAVE, read back from a second tape
LONG=$(python3 -c "print('{RET}'.join('%d REM %s' % (10*i, 'X'*30) for i in range(1, 30)))")
export RETRO_PACK=$D/w.pak RETRO_PACK_SAVE=1
check "${LONG}{RET}{WAIT 100}$(s '999 PRINT "LONG DONE"' 'CSAVE' '' 'SAVE "D:LONG.BAS"' NEW 'CLOAD' '' RUN){WAIT 150}" "LONG DONE"
rm -rf $D/x; python3 tools/mkpack.py extract $D/w.pak $D/x
if $CAS check $D/x/TAPE002.CAS $D/x/LONG.BAS 14 1000 && $CAS check $D/x/TAPE002.CAS $D/x/LONG.BAS 0 12; then ok; else bad "a tape of several records holds the file"; fi
[ $($CAS records $D/x/TAPE002.CAS | wc -l) -ge 10 ] && ok || bad "the long program takes several records" "$($CAS records $D/x/TAPE002.CAS)"
unset RETRO_PACK RETRO_PACK_SAVE
export RETRO_CAS=$D/x/TAPE002.CAS
check "$(s CLOAD '' 'LIST 999')" "999 PRINT"
check "$(s CLOAD '' 'DIM A$(3)' 'OPEN #1,4,0,"C:"' 'GET #1,X:PRINT "BYTE ";X' 'CLOSE #1')" "BYTE"
unset RETRO_CAS

# ---- errors -------------------------------------------------------------------------------------
check "$(s CLOAD '')" "ERROR-   138"                                     # no tape in the recorder
python3 - <<PY
cas = bytearray(open("$D/t.cas", "rb").read())
cas[8 + 8 + 8 + 20] ^= 0xFF                                              # a byte of the first record
open("$D/bad.cas", "wb").write(cas)
PY
export RETRO_CAS=$D/bad.cas
check "$(s CLOAD '')" "ERROR-   143"                                     # a damaged record
unset RETRO_CAS

# ---- boot from tape ---------------------------------------------------------------------------------
$CAS boot $D/boot.cas $D/BOOT.ATR
export RETRO_CAS=$D/boot.cas
check "{COLD START+OPTION}{WAIT 60}" "BOOTED, DOSINI CALLS: 01"
check "{COLD}{WAIT 60}" "READY"                                          # without START: BASIC
check "{COLD START+OPTION}{WAIT 60}{RESET}{WAIT 60}" "BOOTED, DOSINI CALLS: 02"   # RESET calls CASINI again
unset RETRO_CAS
check "{COLD START}{WAIT 60}" "READY"                                    # START but no tape: BASIC

# ---- programs that use the recorder themselves --------------------------------------------------------
python3 - <<PY
import sys
sys.path.insert(0, 'host')
import cas
data = bytes((i * 5 + i // 128) & 255 for i in range(128 * 3))          # known bytes, a different set in each record
open("$D/bits.cas", "wb").write(cas.make(data, gap=50, first_gap=50))
PY
export RETRO_PACK=$D/prog.pak
export RETRO_CAS=$D/bits.cas
# the menu: A TAPEBITS.XEX  B TAPESIO.XEX
check 'DOS{RET}A{WAIT 200}' "55 55 FC 00 05 0A 0F 14 19 1E"
grep -qE 'SPAN 0[89]' $OUT.txt && ok || bad "ten bytes at 600 baud take 8 or 9 frames" "$(show)"
check 'DOS{RET}B{WAIT 100}' "ST 01 DATA 00057B"
grep -q 'ST 01 DATA 8186FC' $OUT.txt && ok || bad "the second record is the next on the tape" "$(show)"
unset RETRO_PACK RETRO_CAS

# ---- tapes in the disk menu: a boot tape runs, any other is put in the recorder ----------------
cp $D/boot.cas $D/BOOT.CAS; cp $D/t.cas $D/DATA.CAS
python3 tools/mkpack.py -o $D/tapes.pak $D/BOOT.CAS $D/DATA.CAS >/dev/null || exit 1
export RETRO_PACK=$D/tapes.pak
# the menu: A BOOT.CAS  B DATA.CAS
check 'DOS{RET}' "A  BOOT     CAS  CASSETTE TAPE"
check 'DOS{RET}A{WAIT 80}' "BOOTED, DOSINI CALLS: 01"
check "DOS{RET}B{WAIT 10}" "TAPE IN THE RECORDER. USE CLOAD."
check "DOS{RET}B{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s CLOAD '' RUN)" "TAPE OK"
unset RETRO_PACK

echo "ctest: $pass passed, $fail failed"
[ $fail = 0 ]
