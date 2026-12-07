#!/usr/bin/env python3
"""mkpack.py - the disk pack of RETRO OS: the program files of drive D1:.

    tools/mkpack.py -o build/games.pak games/ build/samples/ROCKS.XEX ...
    tools/mkpack.py -o new.pak --repack old.pak --carry build/os.img
    tools/mkpack.py list build/os.img            what is in a pack (or a disk image)
    tools/mkpack.py extract build/os.img DIR [NAME ...]

Directories are searched (not recursively) for files. Every file gets an
8.3 upper-case name, as on an Atari disk (GALAXY_RAIDERS.xex becomes
GALAXYRA.XEX); files whose names clash get a digit. The pack ends with free
space (--free, 2 MiB by default) where the running system saves files.

--repack PACK  takes all the files of an existing pack as inputs.
--carry IMAGE  keeps the files that were saved on that disk image or pack while
               it was running (a saved file replaces one of the same name).

The layout is described in kernel/pack.h: two tables (the one with the higher
generation counts), then the files, each starting on a 512-byte sector.
"""
import argparse, os, re, struct, sys, zlib

SECTOR = 512
TABLE_SECTORS = 9
MAX_FILES = 128
TABLE_BYTES = 32 + 32 * MAX_FILES
DATA_START = 2 * TABLE_SECTORS * SECTOR
MAX_PACK = 15 << 20
LOCKED, SAVED = 1, 2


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


# ---- the pack format ----------------------------------------------------------------

def table_crc(t):
    c = zlib.crc32(t[:20])
    c = zlib.crc32(bytes(4), c)
    return zlib.crc32(t[24:TABLE_BYTES], c)


def read_table(data, at, total_max):
    """The entries of the table at byte `at`, or None if it is not a good one."""
    t = data[at:at + TABLE_BYTES]
    if len(t) < TABLE_BYTES or t[:8] != b'RETROPAK' or t[14] != 2:
        return None
    gen, count, total, crc = struct.unpack('<IHxxII', t[8:24])
    if crc != table_crc(t) or count > MAX_FILES or total > total_max:
        return None
    entries = []
    for i in range(count):
        e = t[32 + 32 * i:64 + 32 * i]
        name = e[:12].rstrip(b'\0').decode('latin-1')
        off, size = struct.unpack('<II', e[12:20])
        if off < DATA_START or off % SECTOR or off + size > total:
            return None
        entries.append((name, off, size, e[20]))
    return gen, total, entries


def find_pack(data, must=True):
    """(start byte, entries, total) of the pack in a pack file or a disk image."""
    # a table starts a sector, and a pack starts with one of its two tables
    starts = {0}
    for s in range(1, len(data) // SECTOR):
        if data[s * SECTOR:s * SECTOR + 8] == b'RETROPAK':
            starts |= {s * SECTOR, (s - TABLE_SECTORS) * SECTOR}
    for start in sorted(starts, reverse=True):
        best = None
        for k in (0, 1):
            r = read_table(data, start + k * TABLE_SECTORS * SECTOR, len(data) - start) if start >= 0 else None
            # in a disk image the pack runs to the end
            if r and (start == 0 or start + r[1] == len(data)):
                if best is None or ((r[0] - best[0]) & 0xFFFFFFFF) < 0x80000000:
                    best = r
        if best:
            return start, best[2], best[1]
    if must:
        sys.exit('mkpack: no disk pack found')
    return None


def build(files, free=2 << 20):
    """files: list of (name, data, flags); returns the bytes of a pack."""
    files = sorted(files, key=lambda f: f[0])
    if len(files) > MAX_FILES:
        sys.exit(f"mkpack: at most {MAX_FILES} files fit on the disk")
    body, entries = bytearray(), []
    for name, data, flags in files:
        entries.append((name, DATA_START + len(body), len(data), flags))
        body += data + bytes((-len(data)) % SECTOR)
    total = DATA_START + len(body) + ((free + SECTOR - 1) // SECTOR) * SECTOR
    if total > MAX_PACK:
        sys.exit("mkpack: the disk pack is bigger than 15 MiB")
    t = bytearray(TABLE_BYTES)
    t[:8] = b'RETROPAK'
    struct.pack_into('<IHBBI', t, 8, 1, len(entries), 2, 0, total)
    for i, (name, off, size, flags) in enumerate(entries):
        t[32 + 32 * i:64 + 32 * i] = name.encode().ljust(12, b'\0') + struct.pack('<IIB', off, size, flags) + bytes(11)
    struct.pack_into('<I', t, 20, table_crc(t))
    out = bytearray(total)
    out[:TABLE_BYTES] = t
    out[DATA_START:DATA_START + len(body)] = body
    return bytes(out), entries


def files_of(path, must=True):
    data = open(path, 'rb').read()
    found = find_pack(data, must)
    if not found:
        return []
    start, entries, total = found
    return [(n, data[start + off:start + off + size], flags) for n, off, size, flags in entries]


# ---- commands -----------------------------------------------------------------------------

def cmd_list(path):
    for n, d, flags in files_of(path):
        print(f"  D1:{n:<12} {len(d):8d} bytes{'  saved' if flags & SAVED else ''}{'  locked' if flags & LOCKED else ''}")


def cmd_extract(path, outdir, names):
    os.makedirs(outdir, exist_ok=True)
    for n, d, flags in files_of(path):
        if not names or n in names:
            open(os.path.join(outdir, n), 'wb').write(d)


def cmd_build(args):
    files, taken = [], set()
    for inp in args.inputs:
        if os.path.isdir(inp):
            for f in sorted(os.listdir(inp)):
                p = os.path.join(inp, f)
                if os.path.isfile(p) and not f.startswith('.') and f.upper() != 'README.TXT':
                    files.append(p)
        elif os.path.isfile(inp):
            files.append(inp)
    items = []
    for p in files:
        with open(p, 'rb') as f:
            items.append((atari_name(p, taken), f.read(), 0))
    for repack in args.repack or []:
        items += files_of(repack)
    if args.carry and os.path.exists(args.carry):
        saved = {n: (n, d, fl) for n, d, fl in files_of(args.carry, False) if fl & SAVED}
        for n in saved:
            print(f"  carried over: D1:{n}")
        items = [i for i in items if i[0] not in saved] + list(saved.values())
    pack, entries = build(items, args.free)
    with open(args.output, 'wb') as f:
        f.write(pack)
    for name, off, size, flags in entries:
        print(f"  D1:{name:<12} {size:8d} bytes")


def main():
    a = sys.argv[1:]
    if a and a[0] == 'list' and len(a) == 2:
        return cmd_list(a[1])
    if a and a[0] == 'extract' and len(a) >= 3:
        return cmd_extract(a[1], a[2], a[3:])
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('inputs', nargs='*')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('--free', type=int, default=2 << 20, help='bytes of free space at the end (default 2 MiB)')
    ap.add_argument('--repack', action='append', help='take the files of this pack too')
    ap.add_argument('--carry', help='keep the files saved on this image or pack')
    cmd_build(ap.parse_args())


if __name__ == '__main__':
    main()
