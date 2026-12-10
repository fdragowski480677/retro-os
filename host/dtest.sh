#!/bin/sh
# host/dtest.sh - the D: device on DOS 2 disks: BASIC (and a 6502 program)
# format, write, read, append, update, NOTE/POINT, rename, delete, lock and
# meet the DOS errors. Disks made by the simulator are verified, and disks
# for it to read are made, by tools/dos2check.py, which shares no code with
# the kernel. Usage: host/dtest.sh [build/sim]
SIM=${1:-build/sim}
D=build/dt
OUT=$D/dtest.$$
CHK="python3 tools/dos2check.py"
mkdir -p $D
pass=0 fail=0

run() {
    timeout 120 "$SIM" "$1" "$OUT.png" >/dev/null 2>"$OUT.err" || { echo "FAIL (sim crashed or hung): $1"; cat "$OUT.err"; return 1; }
}
show() { sed 's/^/  | /' "$OUT.txt" | grep -v '^  | *$' | tail -10; }
ok() { pass=$((pass+1)); }
bad() { echo "FAIL: $1"; shift; for l in "$@"; do echo "  $l"; done; fail=$((fail+1)); }
# check "script" "text on the screen"
check() {
    run "$1" || { fail=$((fail+1)); return; }
    if grep -qF -- "$2" "$OUT.txt"; then ok; else bad "$1" "expected: $2"; show; fi
}
# the disk saved at the end of the last run is a good DOS 2 disk with these files
disk_ok() {
    img=$1; shift
    if $CHK check $img > $OUT.chk 2>&1; then ok; else bad "$img is not a good disk" "$(head -5 $OUT.chk)"; fi
    for want in "$@"; do
        if grep -q -- "$want" $OUT.chk; then ok; else bad "$img: no line like '$want'" "$(cat $OUT.chk | head -8)"; fi
    done
}
# a file of a saved disk has exactly these bytes (python expression)
file_is() {
    rm -rf $D/x; $CHK extract $1 $D/x >/dev/null
    if python3 -c "import sys; sys.exit(open('$D/x/$2','rb').read() != ($3))" 2>/dev/null; then ok
    else bad "$1: $2 has the wrong contents"; fi
}

# a script: each argument is a line, typed with RETURN, then 40 frames to run
s() { for l in "$@"; do printf '%s{RET}{WAIT 40}' "$l"; done; }
# the same, with a long wait after the second line (a loop that runs for a while)
slong() { printf '%s{RET}{WAIT 40}%s{RET}{WAIT %s}' "$1" "$2" "$3"; }
FMT='XIO 254,#1,0,0,"D1:"'
S=$D/s1.atr

# ---- format, write, directory, read --------------------------------------------
export RETRO_D1=blank RETRO_D1_SAVE=$S
check "$(s "$FMT" 'DIM A$(40):OPEN #1,8,0,"D:HELLO.TXT":PRINT #1;"HELLO WORLD":CLOSE #1' \
    'OPEN #1,6,0,"D:*.*":FOR I=1 TO 2:INPUT #1,A$:PRINT A$:NEXT I:CLOSE #1')" "  HELLO   TXT 001"
grep -qF "706 FREE SECTORS" $OUT.txt && ok || bad "a blank DOS 2 disk has 707 free sectors, 706 after one file" "$(show)"
disk_ok $S "HELLO.TXT"
file_is $S HELLO.TXT "b'HELLO WORLD\\x9b'"
check "$(s "$FMT" 'DIM A$(40):OPEN #1,8,0,"D:A.TXT":PRINT #1;"ONE":CLOSE #1' \
    'OPEN #1,4,0,"D:A.TXT":INPUT #1,A$:PRINT "GOT ";A$:CLOSE #1')" "GOT ONE"

# ---- a file of several sectors, append, update, NOTE and POINT -----------------
check "$(s "$FMT" 'OPEN #1,8,0,"D:BIG.DAT":FOR I=1 TO 300:PUT #1,65+I-26*INT(I/26):NEXT I:CLOSE #1' \
    'OPEN #1,9,0,"D:BIG.DAT":FOR I=1 TO 5:PUT #1,48+I:NEXT I:CLOSE #1' \
    'OPEN #1,12,0,"D:BIG.DAT":FOR I=1 TO 130:GET #1,X:NEXT I:NOTE #1,S,B:PRINT "AT ";B:PUT #1,42:CLOSE #1' \
    'OPEN #1,4,0,"D:BIG.DAT":POINT #1,S,B:GET #1,X:PRINT "NOW ";X:CLOSE #1')" "NOW 42"
grep -qF "AT 5" $OUT.txt && ok || bad "NOTE after 130 bytes is byte 5 of the second sector" "$(show)"
disk_ok $S "BIG.DAT *305"
file_is $S BIG.DAT "bytes([65+i-26*(i//26) for i in range(1,131)])+b'*'+bytes([65+i-26*(i//26) for i in range(132,301)])+b'12345'"

# ---- BASIC programs: SAVE, LOAD, LIST, ENTER ------------------------------------
check "$(s "$FMT" '10 PRINT "FROM DISK"' 'SAVE "D:P.BAS"' NEW 'LOAD "D:P.BAS"' RUN)" "FROM DISK"
disk_ok $S "P.BAS"
export RETRO_D1=$S
check "$(s 'LOAD "D1:P.BAS"' RUN)" "FROM DISK"                       # the disk survives a power cycle
check "$(s 'LOAD "D:P.BAS"' 'LIST "D:P.LST"' NEW 'ENTER "D:P.LST"' RUN)" "FROM DISK"

# ---- disks made elsewhere: single and enhanced density ----------------------------
python3 -c "
import random
random.seed(5)
open('$D/h.txt','wb').write(b'HELLO FROM PYTHON\x9b')
open('$D/r.bin','wb').write(bytes(random.randrange(256) for _ in range(1000)))
open('$D/l.dat','wb').write(bytes(i*7 & 255 for i in range(20000)))
open('$D/rsum','w').write(str(sum(open('$D/r.bin','rb').read())))
open('$D/lsum','w').write(str(sum(open('$D/l.dat','rb').read())))
"
RSUM=$(cat $D/rsum); LSUM=$(cat $D/lsum)
GETALL='T=0:FOR I=1 TO 99999:GET #1,X:T=T+X:NEXT I'
for kind in "" "--ed"; do
    $CHK make $D/py.atr $kind $D/h.txt $D/r.bin $D/l.dat
    export RETRO_D1=$D/py.atr
    check "$(s 'OPEN #1,6,0,"D:*.*":DIM A$(40):FOR I=1 TO 4:INPUT #1,A$:PRINT A$:NEXT I:CLOSE #1')" "  L       DAT 160"
    [ -z "$kind" ] && FREE=$((707-1-8-160)) || FREE=$((1010-1-8-160))
    grep -qF "$FREE FREE SECTORS" $OUT.txt && ok || bad "free sectors of a python disk ($kind): $FREE" "$(show)"
    check "$(s 'DIM A$(40):OPEN #1,4,0,"D:H.TXT":INPUT #1,A$:PRINT A$:CLOSE #1')" "HELLO FROM PYTHON"
    check "$(slong 'OPEN #1,4,0,"D:R.BIN"' "$GETALL" 400)$(s 'PRINT "SUM ";T')" "SUM $RSUM"
    check "$(slong 'OPEN #1,4,0,"D:L.DAT"' "$GETALL" 9000)$(s 'PRINT "SUM ";T')" "SUM $LSUM"
done

# ---- rename, delete, lock, unlock, wildcards ----------------------------------------
export RETRO_D1=blank RETRO_D1_SAVE=$S
# (a BASIC line holds at most 120 characters)
MK1='OPEN #1,8,0,"D:A.TXT":PRINT #1;"AAA":CLOSE #1'
MK2='OPEN #1,8,0,"D:B.TXT":PRINT #1;"BBB":CLOSE #1'
MK3='OPEN #1,8,0,"D:C.DAT":PRINT #1;"CCC":CLOSE #1'
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 35,#1,0,0,"D:A.TXT"' 'OPEN #1,8,0,"D:A.TXT"')" "ERROR-   167"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 35,#1,0,0,"D:A.TXT"' 'XIO 33,#1,0,0,"D:A.TXT"')" "ERROR-   167"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 35,#1,0,0,"D:A.TXT"' 'DIM A$(40):OPEN #1,6,0,"D:*.*":INPUT #1,A$:PRINT A$:CLOSE #1')" "* A       TXT 001"
disk_ok $S "\\* A.TXT"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 35,#1,0,0,"D:A.TXT"' 'XIO 36,#1,0,0,"D:A.TXT"' 'XIO 33,#1,0,0,"D:A.TXT"' 'OPEN #1,4,0,"D:A.TXT"')" "ERROR-   170"
disk_ok $S "B.TXT" "C.DAT" "705 free"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 33,#1,0,0,"D:*.TXT"' 'OPEN #1,4,0,"D:B.TXT"')" "ERROR-   170"
disk_ok $S "C.DAT" "706 free"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 32,#1,0,0,"D:C.DAT,D.BAK"' 'XIO 32,#1,0,0,"D:D.BAK,*.OLD"' 'DIM A$(40):OPEN #1,4,0,"D:D.OLD":INPUT #1,A$:PRINT "READ ";A$')" "READ CCC"
disk_ok $S "A.TXT" "B.TXT" "D.OLD"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 32,#1,0,0,"D:C.DAT,A.TXT"')" "ERROR-   165"      # the new name is taken
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'XIO 33,#1,0,0,"D:NOPE.*"')" "ERROR-   170"
file_is $S A.TXT "b'AAA\\x9b'"

# ---- the errors of DOS 2 ------------------------------------------------------------------
check "$(s "$FMT" 'OPEN #1,4,0,"D:NOPE.TXT"')" "ERROR-   170"
check "$(s "$FMT" 'OPEN #1,4,0,"D:"')" "ERROR-   165"
check "$(s "$FMT" 'OPEN #1,8,0,"D:BAD-NAME.TXT"')" "ERROR-   165"
check "$(s "$FMT" 'OPEN #1,8,0,"D:*.TXT"')" "ERROR-   165"
check "$(s "$FMT" 'OPEN #1,8,0,"D:TOOLONGNAME.TXT"')" "ERROR-   165"
check "$(s "$FMT" 'OPEN #1,4,0,"D3:A.TXT"')" "ERROR-   138"                    # no disk in D3:
check "$(s "$FMT" 'OPEN #1,4,0,"D9:A.TXT"')" "ERROR-   160"
check "$(s "$FMT" 'OPEN #1,12,0,"D:NOPE.TXT"')" "ERROR-   170"
check "$(s "$FMT" 'OPEN #1,4,0,"D:A.TXT"' 'OPEN #2,8,0,"D:B.TXT"' 'PRINT "TWO OPEN"' 'CLOSE #2')" "TWO OPEN"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'OPEN #1,4,0,"D:A.TXT"' 'STATUS #1,E:PRINT "ST ";E;" ";PEEK(746)')" "ST 1 16"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'OPEN #1,4,0,"D:A.TXT"' 'POINT #1,500,0')" "ERROR-   171"
check "$(s "$FMT" "$MK1" "$MK2" "$MK3" 'OPEN #1,4,0,"D:A.TXT"' 'OPEN #2,4,0,"D:B.TXT"' 'DIM A$(9):INPUT #1,A$:PRINT A$:INPUT #2,A$:PRINT A$')" "BBB"
# the 65th file does not fit in the directory
check "$(slong "$FMT" 'DIM A$(12):FOR I=1 TO 65:A$="D:F":A$(4)=STR$(I):OPEN #1,8,0,A$:CLOSE #1:NEXT I' 600)" "ERROR-   169"
disk_ok $S "F64"
# a full disk
$CHK make $D/full.atr --free 1 $D/h.txt
export RETRO_D1=$D/full.atr
check "$(slong 'DIM A$(1)' 'OPEN #1,8,0,"D:MORE.DAT":FOR I=1 TO 200:PUT #1,65:NEXT I' 100)$(s 'CLOSE #1')" "ERROR-   162"
disk_ok $S "MORE.DAT" "0 free"
file_is $S MORE.DAT "b'A'*125"
# a write protected disk can be read, not written
python3 -c "
d = bytearray(open('$D/full.atr', 'rb').read()); d[15] = 0x10; open('$D/prot.atr', 'wb').write(d)"
export RETRO_D1=$D/prot.atr
check "$(s 'OPEN #1,8,0,"D:X.TXT"')" "ERROR-   144"
check "$(s 'XIO 33,#1,0,0,"D:H.TXT"')" "ERROR-   144"
check "$(s 'DIM A$(30):OPEN #1,4,0,"D:H.TXT":INPUT #1,A$:PRINT A$')" "HELLO FROM PYTHON"

# ---- two drives: copy a file from D1: to D2: ---------------------------------------------------
$CHK make $D/py.atr $D/h.txt $D/r.bin
export RETRO_D1=$D/py.atr RETRO_D2=blank RETRO_D2_SAVE=$D/s2.atr
check "$(slong 'XIO 254,#1,0,0,"D2:"' '10 TRAP 100:OPEN #1,4,0,"D1:R.BIN":OPEN #2,8,0,"D2:COPY.BIN"' 5)$(slong '20 GET #1,X:PUT #2,X:GOTO 20' '100 CLOSE #1:CLOSE #2:PRINT "COPIED"' 5)$(slong RUN '' 400)" "COPIED"
disk_ok $D/s2.atr "COPY.BIN *1000" "699 free"
file_is $D/s2.atr COPY.BIN "open('$D/r.bin','rb').read()"
unset RETRO_D2 RETRO_D2_SAVE

# ---- enhanced density, made and formatted here ------------------------------------------------------
export RETRO_D1=blank:ed RETRO_D1_SAVE=$S
check "$(slong "$FMT" 'OPEN #1,8,0,"D:BIG.DAT":FOR I=1 TO 2000:PUT #1,I-256*INT(I/256):NEXT I:CLOSE #1' 1500)$(s 'DIM A$(40):OPEN #1,6,0,"D:*.*":INPUT #1,A$:INPUT #1,A$:PRINT A$')" "994 FREE SECTORS"
disk_ok $S "BIG.DAT *2000" "994 free"
file_is $S BIG.DAT "bytes(i%256 for i in range(1,2001))"
export RETRO_D1=$S
check "$(slong 'OPEN #1,4,0,"D:BIG.DAT"' 'FOR I=1 TO 1500:GET #1,X:NEXT I:PRINT "X ";X' 300)" "X 220"
unset RETRO_D1 RETRO_D1_SAVE

# ---- a 6502 program uses D2: through CIO ---------------------------------------------------------
python3 tools/asm6502.py host/m/dcio.asm -o $D/DCIO.XEX || exit 1
python3 tools/mkpack.py -o $D/dcio.pak $D/DCIO.XEX >/dev/null || exit 1
export RETRO_PACK=$D/dcio.pak RETRO_D2=blank RETRO_D2_SAVE=$D/d2.atr
run 'DOS{RET}A{WAIT 100}' || fail=$((fail+1))
for want in "HELLO FROM THE 6502" "NOTE 000414" "DONE"; do
    grep -qF "$want" $OUT.txt && ok || bad "the 6502 program shows '$want'" "$(show)"
done
[ "$(grep -c '^  ST 01' $OUT.txt)" = 9 ] && ok || bad "nine CIO calls succeed (ST 01) and the last, a missing file, gives ST AA" "$(show)"
grep -qF "ST AA" $OUT.txt && ok || bad "a missing file is error 170 (AA)" "$(show)"
disk_ok $D/d2.atr "OUT.DAT *20"
file_is $D/d2.atr OUT.DAT "b'HELLO FROM THE 6502\\x9b'"
unset RETRO_PACK RETRO_D2 RETRO_D2_SAVE

# ---- disk images in the pack: mounted from the menu, saved with the pack ---------------------------
$CHK make $D/PY.ATR $D/h.txt $D/r.bin
python3 tools/mkpack.py -o $D/img.pak --free 65536 $D/PY.ATR >/dev/null || exit 1
export RETRO_PACK=$D/img.pak
check 'DOS{RET}' "A  PY       ATR  BOOT DISK"
NEWFILE='OPEN #1,8,0,"D2:NEW.TXT":PRINT #1;"WRITTEN HERE":CLOSE #1'
check "DOS{RET}2A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'DIM A$(40):OPEN #1,6,0,"D2:*.*":INPUT #1,A$:PRINT A$:INPUT #1,A$:PRINT A$')" "  R       BIN 008"
check "DOS{RET}2A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'OPEN #1,4,0,"D1:H.TXT"')" "READY"                 # D1: is still the pack
check "DOS{RET}2A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'OPEN #1,4,0,"D1:NOPE.TXT"')" "ERROR-   170"
check "DOS{RET}2A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'OPEN #1,4,0,"D3:H.TXT"')" "ERROR-   138"
export RETRO_PACK_SAVE=1
check "DOS{RET}2A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s "$NEWFILE")"'{WAIT 150}' "READY"
rm -rf $D/xp; python3 tools/mkpack.py extract $D/img.pak $D/xp PY.ATR
$CHK check $D/xp/PY.ATR > $OUT.chk 2>&1 && ok || bad "the disk image in the pack after writing" "$(head -3 $OUT.chk)"
grep -q 'NEW.TXT' $OUT.chk && ok || bad "a file written to a mounted disk is saved with the pack" "$(cat $OUT.chk)"
file_is $D/xp/PY.ATR NEW.TXT "b'WRITTEN HERE\\x9b'"
file_is $D/xp/PY.ATR H.TXT "b'HELLO FROM PYTHON\\x9b'"
# 0 empties the drives, D2: has nothing again; and with the disk in D1: the pack's files are hidden
check "DOS{RET}2A{WAIT 10}x{WAIT 10}0{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'OPEN #1,4,0,"D2:H.TXT"')" "ERROR-   138"
check "DOS{RET}1A{WAIT 10}x{WAIT 10}{RET}{WAIT 10}$(s 'OPEN #1,4,0,"D:NEW.TXT"')" "READY"
unset RETRO_PACK RETRO_PACK_SAVE

echo "dtest: $pass passed, $fail failed"
[ $fail = 0 ]
