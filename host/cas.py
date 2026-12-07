#!/usr/bin/env python3
"""cas.py - .CAS tapes for the tests, written and checked without the kernel's code.

    host/cas.py make OUT.CAS [--gap MS] FILE        FILE as a tape of records (a data tape)
    host/cas.py boot OUT.CAS BOOT.ATR               the boot sectors of an ATR as a boot tape
    host/cas.py check IN.CAS FILE [FROM TO]         is the tape a good recording of FILE (or of its bytes FROM to TO)?
    host/cas.py records IN.CAS                      one line per record
"""
import struct
import sys


def record(ctrl, data):
    """55 55, control, 128 data bytes, checksum. A short record ($FA) has at
    most 127 bytes of data and its length in the last one."""
    data = data.ljust(128, b'\0')
    body = bytes([0x55, 0x55, ctrl]) + data
    s = 0
    for b in body:
        s += b
        s = (s & 0xFF) + (s >> 8)
    return body + bytes([s])


def chunk(cid, aux, data=b''):
    return cid + struct.pack('<HH', len(data), aux) + data


def make(payload, gap=250, first_gap=3000):
    out = chunk(b'FUJI', 0) + chunk(b'baud', 600)
    blocks = [payload[i:i + 128] for i in range(0, len(payload), 128)]
    for i, b in enumerate(blocks):
        if len(b) == 128:
            r = record(0xFC, b)
        else:                       # the last, short record: its length is in its last byte
            r = record(0xFA, b.ljust(127, b'\0') + bytes([len(b)]))
        out += chunk(b'data', first_gap if i == 0 else gap, r)
    return out + chunk(b'data', gap, record(0xFE, b''))        # the end record


def parse(cas):
    """[(gap_ms, record bytes)], and the baud rate"""
    assert cas[:4] == b'FUJI', 'no FUJI header'
    at, baud, recs = 0, 600, []
    while at < len(cas):
        cid, n, aux = cas[at:at + 4], *struct.unpack('<HH', cas[at + 4:at + 8])
        body = cas[at + 8:at + 8 + n]
        assert len(body) == n, 'truncated chunk'
        if cid == b'baud':
            baud = aux
        elif cid == b'data':
            recs.append((aux, body))
        at += 8 + n
    return recs, baud


def payload_of(cas):
    recs, baud = parse(cas)
    assert baud == 600, f'baud {baud}'
    out, ended = b'', False
    for gap, r in recs:
        assert len(r) == 132 and r[:2] == b'\x55\x55', 'bad record framing'
        s = 0
        for b in r[:131]:
            s += b
            s = (s & 0xFF) + (s >> 8)
        assert s == r[131], 'bad checksum'
        assert not ended, 'data after the end record'
        if r[2] == 0xFC:
            out += r[3:131]
        elif r[2] == 0xFA:
            out += r[3:3 + r[130]]    # the last data byte says how many
        elif r[2] == 0xFE:
            ended = True
        else:
            raise AssertionError(f'control byte {r[2]:02X}')
    assert ended, 'no end record'
    return out


def main():
    a = sys.argv[1:]
    if len(a) >= 3 and a[0] == 'make':
        gap = int(a[a.index('--gap') + 1]) if '--gap' in a else 250
        names = [x for i, x in enumerate(a[2:], 2) if x != '--gap' and a[i - 1] != '--gap']
        open(a[1], 'wb').write(make(open(names[0], 'rb').read(), gap))
    elif len(a) == 3 and a[0] == 'boot':
        atr = open(a[2], 'rb').read()[16:]
        n = atr[1] or 256
        recs = [record(0xFC, atr[128 * i:128 * i + 128]) for i in range(n)]
        out = chunk(b'FUJI', 0) + chunk(b'baud', 600)
        for i, r in enumerate(recs):
            out += chunk(b'data', 2000 if i == 0 else 100, r)
        out += chunk(b'data', 100, record(0xFE, b''))
        open(a[1], 'wb').write(out)
    elif len(a) in (3, 5) and a[0] == 'check':
        got = payload_of(open(a[1], 'rb').read())
        want = open(a[2], 'rb').read()
        if len(a) == 5:
            got, want = got[int(a[3]):int(a[4])], want[int(a[3]):int(a[4])]
        if got != want:
            print(f'payload differs: {len(got)} bytes on the tape, {len(want)} in the file')
            sys.exit(1)
    elif len(a) == 2 and a[0] == 'records':
        recs, baud = parse(open(a[1], 'rb').read())
        print(f'baud {baud}')
        for gap, r in recs:
            print(f'gap {gap:5d} ms  control {r[2]:02X}  last data byte {r[130]:02X}')
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == '__main__':
    main()
