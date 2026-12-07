#!/bin/sh
# mkimage.sh KERNEL.BIN PACK OUT.IMG - a bootable disk image:
#   LBA 0           the boot sector (boot/boot.S)
#   LBA 1-4         stage 2 of the boot loader (boot/stage2.S), 2 KiB
#   then            the kernel, padded to whole sectors
#   then            the disk pack
# Work files go next to OUT. Environment: BOOT_BPP forces a colour depth
# (8, 15, 16, 24, 32), BOOT_SCALE limits how many times the picture is
# enlarged (default 3); both for trying out video cards.
set -e
kernel=$1 pack=$2 out=$3
CC=${CC:-gcc}
LD=${LD:-ld}
STAGE2_SECTORS=4
ks=$(( ($(stat -c %s "$kernel") + 511) / 512 ))
ps=$(( ($(stat -c %s "$pack") + 511) / 512 ))
echo "  kernel: $ks sectors, disk pack: $ps sectors"
$CC -m32 -Iboot -DSTAGE2_SECTORS=$STAGE2_SECTORS -c boot/boot.S -o "$out.boot.o"
$LD -m elf_i386 -Ttext 0x7C00 --oformat binary -e start -o "$out.boot.bin" "$out.boot.o"
test "$(stat -c %s "$out.boot.bin")" -eq 512 || { echo "boot sector is not 512 bytes"; exit 1; }
$CC -m32 -Iboot -DKERNEL_SECTORS=$ks -DPACK_SECTORS=$ps -DCFG_BPP=${BOOT_BPP:-0} \
    -DCFG_MAXSCALE=${BOOT_SCALE:-3} -c boot/stage2.S -o "$out.stage2.o"
$LD -m elf_i386 -Ttext 0x7E00 --oformat binary -e stage2 -o "$out.stage2.bin" "$out.stage2.o"
size=$(stat -c %s "$out.stage2.bin")
test "$size" -le $((STAGE2_SECTORS * 512)) || { echo "stage 2 is $size bytes: more than $((STAGE2_SECTORS * 512))"; exit 1; }
truncate -s $((STAGE2_SECTORS * 512)) "$out.stage2.bin"
cp "$kernel" "$out.kernel.pad"
truncate -s %512 "$out.kernel.pad"
cat "$out.boot.bin" "$out.stage2.bin" "$out.kernel.pad" "$pack" > "$out"
truncate -s '>1M' "$out"
