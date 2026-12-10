#!/bin/sh
# host/ptest.sh - the writable disk pack: the power-failure test of kernel/pack.c
# (host/packtest.c) on a pack made by tools/mkpack.py, files saved in the
# simulator and found again in the next run, and mkpack's list, extract and
# carry-over. Usage: host/ptest.sh [build]
B=${1:-build}
SIM=$B/sim
D=$B/pt
OUT=$D/ptest.$$
mkdir -p $D
pass=0 fail=0
ok() { pass=$((pass+1)); }
bad() { echo "FAIL: $1"; shift; for l in "$@"; do echo "  $l"; done; fail=$((fail+1)); }

# the files packtest expects (see fill() in packtest.c)
python3 - <<PY || exit 1
for name, k, n in (("A.TXT", 0, 100), ("B.BIN", 1, 1500), ("C.DAT", 2, 3000)):
    open("$D/" + name, "wb").write(bytes((i * 31 + k * 7 + i // 251) & 255 for i in range(n)))
PY
python3 tools/mkpack.py -o $D/t.pak --free 65536 $D/A.TXT $D/B.BIN $D/C.DAT >/dev/null || exit 1
if $B/packtest $D/t.pak; then pass=$((pass+1)); else fail=$((fail+1)); fi

# ---- files saved in the simulator, and found again --------------------------------------
run() {
    timeout 120 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$' | tail -8; }
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then ok; else bad "$1" "expected: $2" "$(show)"; fi
}
s() { for l in "$@"; do printf '%s{RET}{WAIT 40}' "$l"; done; }
listing() { python3 tools/mkpack.py list "$1"; }
has() { if listing "$1" | grep -q -- "$2"; then ok; else bad "$1 should list '$2'" "$(listing $1)"; fi; }
hasnt() { if listing "$1" | grep -q -- "$2"; then bad "$1 should not list '$2'" "$(listing $1)"; else ok; fi; }

cp $D/t.pak $D/w.pak
export RETRO_PACK=$D/w.pak
SAVE='{WAIT 150}'
# without RETRO_PACK_SAVE the pack file is not touched
check "$(s '10 PRINT "KEPT"' 'SAVE "D:KEEP.BAS"')" "READY"
cmp -s $D/t.pak $D/w.pak && ok || bad "the pack file changed although RETRO_PACK_SAVE was not set"
export RETRO_PACK_SAVE=1
check "$(s '10 PRINT "KEPT"' 'SAVE "D:KEEP.BAS"')$SAVE" "READY"
has $D/w.pak "D1:KEEP.BAS .* saved"
hasnt $D/w.pak "D1:A.TXT .* saved"
check "$(s 'LOAD "D:KEEP.BAS"' RUN)" "KEPT"                          # a new run: the file is still there
python3 tools/mkpack.py extract $D/w.pak $D/x KEEP.BAS
[ "$(wc -c < $D/x/KEEP.BAS)" -gt 10 ] && ok || bad "extract: KEEP.BAS"
# the old files are untouched
python3 tools/mkpack.py extract $D/w.pak $D/x
cmp -s $D/x/B.BIN $D/B.BIN && cmp -s $D/x/C.DAT $D/C.DAT && ok || bad "the files mkpack made are damaged"

# the D: commands on the pack: write, append, update, rename, lock, delete, directory
check "$(s 'DIM A$(30)' 'OPEN #1,8,0,"D:N1.TXT":PRINT #1;"ONE":CLOSE #1' 'OPEN #1,9,0,"D:N1.TXT":PRINT #1;"TWO":CLOSE #1' \
    'OPEN #1,4,0,"D:N1.TXT":INPUT #1,A$:PRINT A$:INPUT #1,A$:PRINT A$:CLOSE #1')" "TWO"
check "$(s 'OPEN #1,8,0,"D:N2.TXT":PRINT #1;"ABCDEFGH":CLOSE #1' 'OPEN #1,12,0,"D:N2.TXT":PUT #1,88:PUT #1,89:CLOSE #1' \
    'DIM A$(30):OPEN #1,4,0,"D:N2.TXT":INPUT #1,A$:PRINT A$')" "XYCDEFGH"
check "$(s 'XIO 32,#1,0,0,"D:N2.TXT,M2.TXT"' 'XIO 35,#1,0,0,"D:M2.TXT"' 'OPEN #1,8,0,"D:M2.TXT"')$SAVE" "ERROR-   167"
has $D/w.pak "D1:M2.TXT"
hasnt $D/w.pak "D1:N2.TXT"
check "$(s 'XIO 33,#1,0,0,"D:M2.TXT"')" "ERROR-   167"
check "$(s 'XIO 36,#1,0,0,"D:M2.TXT"' 'XIO 33,#1,0,0,"D:N*.TXT"' 'OPEN #1,4,0,"D:N1.TXT"')$SAVE" "ERROR-   170"
hasnt $D/w.pak "D1:N1.TXT"
has $D/w.pak "D1:M2.TXT"
check "$(s 'DIM A$(40):OPEN #1,6,0,"D:*.*":FOR I=1 TO 6:INPUT #1,A$:PRINT A$:NEXT I')" "FREE SECTORS"
check "$(s 'OPEN #1,8,0,"D:BAD-NAME"')" "ERROR-   165"
check "$(s 'OPEN #1,4,0,"D:NOPE.TXT"')" "ERROR-   170"
check "$(s 'XIO 254,#1,0,0,"D1:"')" "ERROR-   144"
# a file that does not fit
check "$(s 'OPEN #1,8,0,"D:BIG.DAT"' 'DIM A$(255):A$="X":A$(255)="X":A$(2)=A$')$(printf '%s{RET}{WAIT 2400}' 'FOR I=1 TO 400:PRINT #1;A$:NEXT I:CLOSE #1')" "ERROR-   162"
cp $D/t.pak $D/w.pak

# ---- mkpack: images, carrying over what was saved ------------------------------------------------
python3 - <<PY
import os
kernel = b'\x00' * 2000 + b'RETROPAK' + os.urandom(7000) + b'RETROPAK' + bytes(100)
kernel += bytes(-len(kernel) % 512)
pack = open("$D/w.pak", "rb").read()
open("$D/fake.img", "wb").write(b'\x55' * 512 + bytes(2048) + kernel + pack)
PY
has $D/fake.img "D1:B.BIN *1500"
RETRO_PACK_SAVE=1 RETRO_PACK=$D/w.pak $SIM "$(s 'OPEN #1,8,0,"D:MINE.TXT":PRINT #1;"MINE":CLOSE #1')$SAVE" $OUT.png >/dev/null
python3 - <<PY
import os
kernel = b'\x00' * 3000 + b'RETROPAK' + bytes(100)
kernel += bytes(-len(kernel) % 512)
open("$D/fake.img", "wb").write(b'\x55' * 512 + bytes(2048) + kernel + open("$D/w.pak", "rb").read())
PY
has $D/fake.img "D1:MINE.TXT .* saved"
# a new image: new build files, old saved files carried over
echo "new version" > $D/B.BIN
python3 tools/mkpack.py -o $D/n.pak --carry $D/fake.img $D/A.TXT $D/B.BIN >/dev/null
has $D/n.pak "D1:MINE.TXT .* saved"
has $D/n.pak "D1:B.BIN *12"
hasnt $D/n.pak "D1:C.DAT"                                  # a file mkpack had made is not carried over
python3 tools/mkpack.py -o $D/n2.pak --repack $D/t.pak --carry $D/fake.img >/dev/null
has $D/n2.pak "D1:C.DAT"
has $D/n2.pak "D1:MINE.TXT"
unset RETRO_PACK RETRO_PACK_SAVE

echo "ptest: $pass passed, $fail failed"
[ $fail = 0 ]
