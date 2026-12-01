#!/usr/bin/env python3
"""mpixels.py - check pixels of the simulator's screenshot of the machine.

    host/mpixels.py shot.png build/gen/palette.c < list

The list has groups of three: colour clock (with .5 for its right hi-res
pixel), scan line, Atari colour in hex. The picture's first pixel is colour
clock 32 of line 8, every hi-res pixel is 2 x 2 screen pixels."""
import re, struct, sys, zlib

png = open(sys.argv[1], 'rb').read()
assert png[:8] == b'\x89PNG\r\n\x1a\n'
w, h = struct.unpack('>II', png[16:24])
data, i = b'', 8
while i < len(png):
    n, kind = struct.unpack('>I4s', png[i:i + 8])
    if kind == b'IDAT':
        data += png[i + 8:i + 8 + n]
    i += n + 12
raw = zlib.decompress(data)

text = open(sys.argv[2]).read()
text = text[text.index('atari_palette256'):]
rgb = [tuple(int(v, 0) for v in m) for m in
       re.findall(r'\{\s*(\w+),\s*(\w+),\s*(\w+)\s*\}', text)]
six = lambda c: (c >> 2) << 2 | c >> 6              # what a VGA DAC keeps
colors = [tuple(map(six, c)) for c in rgb]

words = ' '.join(l for l in sys.stdin if not l.startswith('#')).split()
bad = 0
for cc, line, want in zip(words[0::3], words[1::3], words[2::3]):
    x = (w - 768) // 2 + int((float(cc) - 32) * 4)
    y = (h - 480) // 2 + (int(line) - 8) * 2
    at = y * (1 + 3 * w) + 1 + 3 * x
    got = tuple(raw[at:at + 3])
    if got != colors[int(want, 16)]:
        bad += 1
        near = [f'{c:02X}' for c, v in enumerate(colors) if v == got]
        print(f'FAIL: colour clock {cc}, line {line}: {"/".join(near) or got}, expected {want}')
sys.exit(bad != 0)
