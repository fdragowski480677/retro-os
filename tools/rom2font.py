#!/usr/bin/env python3
"""Use the character set from your own Atari OS ROM dump.

Usage: tools/rom2font.py ATARIXL.ROM font/atascii.txt && make

Accepts a 16 KiB XL/XE OS ROM ($C000-$FFFF, character set at offset
$2000) or a 10 KiB 400/800 OS ROM ($D800-$FFFF, offset $0800). RETRO OS
does not include any Atari ROM; this tool only reads a dump you supply.
"""
import sys

def main(rom_path, out_path):
    rom = open(rom_path, 'rb').read()
    offsets = {16384: 0x2000, 10240: 0x0800}
    if len(rom) not in offsets:
        sys.exit(f"{rom_path}: expected a 16384- or 10240-byte OS ROM, got {len(rom)} bytes")
    font = rom[offsets[len(rom)]:offsets[len(rom)] + 1024]
    with open(out_path, 'w') as f:
        f.write("# RETRO OS character set, taken from the OS ROM dump %s.\n" % rom_path)
        f.write("# 128 glyphs in Atari internal-code order, '#' = pixel on.\n")
        for i in range(128):
            a = i + 32 if i < 64 else i - 64 if i < 96 else i
            f.write(f"\nchar {i:3d}  ATASCII {a:3d}\n")
            for r in range(8):
                b = font[i * 8 + r]
                f.write(''.join('#' if b & (0x80 >> x) else '.' for x in range(8)) + '\n')
    print("wrote", out_path, "- run make to rebuild")

if __name__ == '__main__':
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
