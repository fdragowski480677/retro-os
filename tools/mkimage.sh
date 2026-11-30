#!/bin/sh
# mkimage.sh KERNEL.BIN PACK OUT.IMG - a bootable disk image: the boot
# sector (told how many sectors the kernel and the pack take), the kernel
# padded to whole sectors, then the disk pack. Work files go next to OUT.
set -e
kernel=$1 pack=$2 out=$3
CC=${CC:-gcc}
LD=${LD:-ld}
ks=$(( ($(stat -c %s "$kernel") + 511) / 512 ))
ps=$(( ($(stat -c %s "$pack") + 511) / 512 ))
echo "  kernel: $ks sectors, disk pack: $ps sectors"
$CC -m32 -Iboot -DKERNEL_SECTORS=$ks -DPACK_SECTORS=$ps -c boot/boot.S -o "$out.boot.o"
$LD -m elf_i386 -Ttext 0x7C00 --oformat binary -e start -o "$out.boot.bin" "$out.boot.o"
test "$(stat -c %s "$out.boot.bin")" -eq 512 || { echo "boot sector is not 512 bytes"; exit 1; }
cp "$kernel" "$out.kernel.pad"
truncate -s %512 "$out.kernel.pad"
cat "$out.boot.bin" "$out.kernel.pad" "$pack" > "$out"
truncate -s '>1M' "$out"
