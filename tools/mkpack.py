#!/usr/bin/env python3
"""mkpack.py - put program files on the RETRO OS boot disk.

    tools/mkpack.py -o build/games.pak games/ build/samples/ROCKS.XEX ...

Directories are searched (not recursively) for files. Every file gets an
8.3 upper-case name, as on an Atari disk (GALAXY_RAIDERS.xex becomes
GALAXYRA.XEX); files whose names clash get a digit. Layout (pack.h):
"RETROPAK", u16 count, 6 bytes reserved, count * 32-byte entries
(name[12], u32 offset, u32 size, 12 reserved), then the file data, each
file starting on a 16-byte boundary.
"""
import argparse, os, re, struct, sys

MAX_FILES = 128


def atari_name(path, taken):
    base = os.path.basename(path)
    stem, _, ext = base.rpartition('.') if '.' in base else (base, '', '')
    clean = lambda s, n: re.sub(r'[^A-Z0-9]', '', s.upper())[:n]
    stem, ext = clean(stem, 8) or 'FILE', clean(ext, 3)
    name = f"{stem}.{ext}" if ext else stem
    n = 1
    while name in taken:
        tag = str(n)
        s = stem[:8 - len(tag)] + tag
        name = f"{s}.{ext}" if ext else s
        n += 1
    taken.add(name)
    return name


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('inputs', nargs='*')
    ap.add_argument('-o', '--output', required=True)
    args = ap.parse_args()

    files = []
    for inp in args.inputs:
        if os.path.isdir(inp):
            for f in sorted(os.listdir(inp)):
                p = os.path.join(inp, f)
                if os.path.isfile(p) and not f.startswith('.') and f.upper() != 'README.TXT':
                    files.append(p)
        elif os.path.isfile(inp):
            files.append(inp)
    if len(files) > MAX_FILES:
        sys.exit(f"mkpack: at most {MAX_FILES} files fit on the disk")

    taken, entries = set(), []
    for p in files:
        with open(p, 'rb') as f:
            entries.append((atari_name(p, taken), f.read()))
    entries.sort(key=lambda e: e[0])

    out = bytearray(b'RETROPAK' + struct.pack('<H', len(entries)) + bytes(6))
    off = 16 + 32 * len(entries)
    table, blob = bytearray(), bytearray()
    for name, data in entries:
        pad = (-(off + len(blob))) % 16
        blob += bytes(pad)
        table += name.encode().ljust(12, b'\0') + struct.pack('<II', off + len(blob), len(data)) + bytes(12)
        blob += data
    out += table + blob
    if len(out) > 15 << 20:
        sys.exit("mkpack: the disk pack is bigger than 15 MiB")
    with open(args.output, 'wb') as f:
        f.write(out)
    for name, data in entries:
        print(f"  D1:{name:<12} {len(data):8d} bytes")


if __name__ == '__main__':
    main()
