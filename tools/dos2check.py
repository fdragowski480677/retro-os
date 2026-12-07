#!/usr/bin/env python3
"""dos2check.py - an independent reader and writer of Atari DOS 2.0/2.5 disks.

It shares no code with kernel/dos.c, so the tests can check what the D:
device wrote, and make disks for it to read.

    tools/dos2check.py check DISK.ATR           verify the file system, list the files
    tools/dos2check.py extract DISK.ATR DIR     write the files into DIR
    tools/dos2check.py make OUT.ATR [--ed] [--free N] FILE...   an SD (or ED) disk with these files;
                                                 --free fills it up with FILLER.DAT to N free sectors

check exits with 1 if anything is wrong. Disks are ATR (sectors of 128 bytes)
or XFD files. Layout: see the top of kernel/dos.c.
"""
import os
import struct
import sys

VTOC, VTOC2, DIR0 = 360, 1024, 361


class Disk:
    def __init__(self, data):
        if data[:2] == b'\x96\x02':
            self.paras = data[2] | data[3] << 8 | data[6] << 16
            self.secsize = data[4] | data[5] << 8
            self.body = bytearray(data[16:16 + self.paras * 16])
            self.header = bytearray(data[:16])
        else:
            self.secsize = 128
            self.body = bytearray(data)
            self.header = None
        if self.secsize != 128:
            raise SystemExit('only 128-byte sectors hold a DOS 2 file system')
        self.sectors = len(self.body) // 128

    def sector(self, n):
        return self.body[(n - 1) * 128:n * 128]

    def put(self, n, data):
        assert len(data) == 128
        self.body[(n - 1) * 128:n * 128] = data

    def file_bytes(self):
        return (bytes(self.header) if self.header else b'') + bytes(self.body)


def bit(v1, v2, s):
    """Is sector s marked free in the VTOC(s)?"""
    if s < 720:
        return v1[10 + s // 8] >> (7 - s % 8) & 1
    return v2[(s - 48) // 8] >> (7 - (s - 48) % 8) & 1


def read_dir(d):
    entries = []
    for i in range(64):
        sec = d.sector(DIR0 + i // 8)
        entries.append(bytes(sec[16 * (i % 8):16 * (i % 8) + 16]))
    return entries


def name_of(e):
    base = e[5:13].decode('latin-1').rstrip(' ')
    ext = e[13:16].decode('latin-1').rstrip(' ')
    return base + ('.' + ext if ext else '')


def read_chain(d, start, fid, problems, name):
    """The sectors of a file and its data; problems get what is wrong."""
    sectors, data, s = [], b'', start
    while s:
        if not 1 <= s <= d.sectors or s in sectors:
            problems.append(f'{name}: bad link to sector {s}')
            break
        sectors.append(s)
        sec = d.sector(s)
        if sec[125] >> 2 != fid:
            problems.append(f'{name}: sector {s} belongs to file {sec[125] >> 2}, not {fid}')
        n = sec[127] & 0x7F
        if n > 125:
            problems.append(f'{name}: sector {s} claims {n} data bytes')
            n = 125
        data += bytes(sec[:n])
        s = (sec[125] & 3) << 8 | sec[126]
    return sectors, data


def check(d):
    """Returns (problems, files) where files maps name -> (data, locked)."""
    problems, files = [], {}
    ed = d.sectors > 720
    v1 = d.sector(VTOC)
    v2 = d.sector(VTOC2) if ed else bytes(128)
    if v1[0] != 2:
        problems.append(f'VTOC code is {v1[0]}, not 2')
    used = {1, 2, 3, VTOC, *range(DIR0, DIR0 + 8)}
    if ed:
        used |= {VTOC2, 720}
    top = min(d.sectors, 1023 if ed else 719)
    owner = {}
    for i, e in enumerate(read_dir(d)):
        flag = e[0]
        if flag == 0 or flag & 0x80:
            continue
        name = name_of(e)
        if not flag & 0x40:
            problems.append(f'entry {i}: flags {flag:02X}')
        if flag & 1:
            problems.append(f'{name}: still open for output')
        if name in files:
            problems.append(f'{name}: twice in the directory')
        count, start = e[1] | e[2] << 8, e[3] | e[4] << 8
        sectors, data = read_chain(d, start, i, problems, name)
        if len(sectors) != count:
            problems.append(f'{name}: directory says {count} sectors, the chain has {len(sectors)}')
        for s in sectors:
            if s in owner or s in used:
                problems.append(f'{name}: sector {s} is also used by {owner.get(s, "the system")}')
            owner[s] = name
        files[name] = (data, bool(flag & 0x20))
    taken = used | set(owner)
    free_lo = free_hi = 0
    for s in range(1, top + 1):
        is_free = bit(v1, v2, s)
        if is_free and s in taken:
            problems.append(f'sector {s} is in use but marked free')
        if not is_free and s not in taken:
            problems.append(f'sector {s} is marked used but nothing uses it')
        if is_free:
            if s < 720:
                free_lo += 1
            else:
                free_hi += 1
    if (v1[3] | v1[4] << 8) != free_lo:
        problems.append(f'VTOC says {v1[3] | v1[4] << 8} free sectors, the bitmap has {free_lo}')
    if ed and (v2[122] | v2[123] << 8) != free_hi:
        problems.append(f'VTOC2 says {v2[122] | v2[123] << 8} free sectors above 719, the bitmap has {free_hi}')
    return problems, files


def make(files, ed=False):
    """A disk with these files (name -> bytes). Sectors are handed out from 369
    upwards and wrap round to 4, unlike the lowest-first order of kernel/dos.c."""
    total = 1040 if ed else 720
    body = bytearray(total * 128)
    d = Disk(b'\x96\x02' + struct.pack('<H', len(body) // 16) + struct.pack('<H', 128) + bytes([len(body) // 16 >> 16]) + bytes(9) + bytes(body))
    top = 1023 if ed else 719
    reserved = {1, 2, 3, VTOC, *range(DIR0, DIR0 + 8)} | ({VTOC2, 720} if ed else set())
    freel = [s for s in list(range(369, top + 1)) + list(range(4, 360)) if s not in reserved]
    d.put(1, bytes([0, 1, 0, 7, 0x77, 0xE4, 0x38, 0x60]) + bytes(120))
    dirsecs = [bytearray(128) for _ in range(8)]
    for fid, (name, data) in enumerate(sorted(files.items())):
        chunks = [data[i:i + 125] for i in range(0, len(data), 125)] or [b'']
        secs = [freel.pop(0) for _ in chunks]
        for k, chunk in enumerate(chunks):
            nxt = secs[k + 1] if k + 1 < len(secs) else 0
            d.put(secs[k], chunk.ljust(125, b'\0') + bytes([fid << 2 | nxt >> 8, nxt & 255, len(chunk)]))
        base, _, ext = name.partition('.')
        e = bytes([0x42]) + struct.pack('<HH', len(secs), secs[0]) + base.ljust(8).encode() + ext.ljust(3).encode()
        dirsecs[fid // 8][16 * (fid % 8):16 * (fid % 8) + 16] = e
    for i, sec in enumerate(dirsecs):
        d.put(DIR0 + i, bytes(sec))
    freeset = set(freel)
    v1, v2 = bytearray(128), bytearray(128)
    v1[0] = 2
    for s in freeset:
        if s < 720:
            v1[10 + s // 8] |= 0x80 >> (s % 8)
        if ed and s >= 48:
            v2[(s - 48) // 8] |= 0x80 >> ((s - 48) % 8)
    lo = sum(1 for s in freeset if s < 720)
    hi = sum(1 for s in freeset if s >= 720)
    v1[1:3] = struct.pack('<H', (1010 if ed else 707))
    v1[3:5] = struct.pack('<H', lo)
    if ed:
        v2[122:124] = struct.pack('<H', hi)
    d.put(VTOC, bytes(v1))
    if ed:
        d.put(VTOC2, bytes(v2))
    return d


def main():
    a = sys.argv[1:]
    if len(a) >= 2 and a[0] in ('check', 'extract'):
        d = Disk(open(a[1], 'rb').read())
        problems, files = check(d)
        for p in problems[:10]:
            print('PROBLEM:', p)
        if len(problems) > 10:
            print(f'... and {len(problems) - 10} more')
        if a[0] == 'check':
            for n, (data, locked) in sorted(files.items()):
                print(f'{"*" if locked else " "} {n:<12} {len(data):6d}')
            free = sum(1 for s in range(1, min(d.sectors, 1023 if d.sectors > 720 else 719) + 1)
                       if bit(d.sector(VTOC), d.sector(VTOC2) if d.sectors > 720 else bytes(128), s))
            print(f'{free} free sectors')
        else:
            os.makedirs(a[2], exist_ok=True)
            for n, (data, _) in files.items():
                open(os.path.join(a[2], n), 'wb').write(data)
        sys.exit(1 if problems else 0)
    if len(a) >= 2 and a[0] == 'make':
        ed = '--ed' in a
        free = int(a[a.index('--free') + 1]) if '--free' in a else None
        names = [x for i, x in enumerate(a[2:], 2) if x != '--ed' and a[i - 1] != '--free' and x != '--free']
        files = {os.path.basename(p).upper(): open(p, 'rb').read() for p in names}
        if free is not None:
            used = sum(max(1, -(-len(v) // 125)) for v in files.values())
            files['FILLER.DAT'] = bytes(125 * ((1010 if ed else 707) - used - free))
        d = make(files, ed)
        open(a[1], 'wb').write(d.file_bytes())
        return
    print(__doc__)
    sys.exit(2)


if __name__ == '__main__':
    main()
