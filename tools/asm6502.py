#!/usr/bin/env python3
"""asm6502.py - a small two-pass 6502 assembler for RETRO OS's sample and
test programs. Writes Atari binary files (.XEX) or raw images.

    tools/asm6502.py prog.asm -o prog.xex            # binary file
    tools/asm6502.py cart.asm -o cart.rom -f raw     # raw image (cartridge)
    tools/asm6502.py boot.asm -o boot.atr -f atr     # boot disk image
    tools/asm6502.py cart.asm -o cart.car -f car     # cartridge (8K/16K)

Syntax
    label:  LDA #<msg        ; comment          .label: a local label
    NAME = $D40A                                 constants
    .org $2000      start a segment at an address
    .byte 1, 2, "text"      .word lab, $1234     .ds 10 [, fill]
    .screen "TEXT"  bytes as screen (internal) codes
    .align 256      .include "file.asm"    .incbin "file"
    .init lab       call lab once this segment is loaded (INITAD)
    .run lab        start address of the program (RUNAD)
Numbers: 123 $7B %01111011 'A'. Operators: + - * / % & | ^ << >> ~,
<x (low byte), >x (high byte), * alone is the current address.
"""
import argparse, os, re, sys

OPS = {
    'ADC': dict(imm=0x69, zp=0x65, zpx=0x75, abs=0x6D, abx=0x7D, aby=0x79, izx=0x61, izy=0x71),
    'AND': dict(imm=0x29, zp=0x25, zpx=0x35, abs=0x2D, abx=0x3D, aby=0x39, izx=0x21, izy=0x31),
    'ASL': dict(acc=0x0A, zp=0x06, zpx=0x16, abs=0x0E, abx=0x1E),
    'BCC': dict(rel=0x90), 'BCS': dict(rel=0xB0), 'BEQ': dict(rel=0xF0), 'BMI': dict(rel=0x30),
    'BNE': dict(rel=0xD0), 'BPL': dict(rel=0x10), 'BVC': dict(rel=0x50), 'BVS': dict(rel=0x70),
    'BIT': dict(zp=0x24, abs=0x2C),
    'BRK': dict(imp=0x00),
    'CLC': dict(imp=0x18), 'CLD': dict(imp=0xD8), 'CLI': dict(imp=0x58), 'CLV': dict(imp=0xB8),
    'CMP': dict(imm=0xC9, zp=0xC5, zpx=0xD5, abs=0xCD, abx=0xDD, aby=0xD9, izx=0xC1, izy=0xD1),
    'CPX': dict(imm=0xE0, zp=0xE4, abs=0xEC),
    'CPY': dict(imm=0xC0, zp=0xC4, abs=0xCC),
    'DEC': dict(zp=0xC6, zpx=0xD6, abs=0xCE, abx=0xDE),
    'DEX': dict(imp=0xCA), 'DEY': dict(imp=0x88),
    'EOR': dict(imm=0x49, zp=0x45, zpx=0x55, abs=0x4D, abx=0x5D, aby=0x59, izx=0x41, izy=0x51),
    'INC': dict(zp=0xE6, zpx=0xF6, abs=0xEE, abx=0xFE),
    'INX': dict(imp=0xE8), 'INY': dict(imp=0xC8),
    'JMP': dict(abs=0x4C, ind=0x6C),
    'JSR': dict(abs=0x20),
    'LDA': dict(imm=0xA9, zp=0xA5, zpx=0xB5, abs=0xAD, abx=0xBD, aby=0xB9, izx=0xA1, izy=0xB1),
    'LDX': dict(imm=0xA2, zp=0xA6, zpy=0xB6, abs=0xAE, aby=0xBE),
    'LDY': dict(imm=0xA0, zp=0xA4, zpx=0xB4, abs=0xAC, abx=0xBC),
    'LSR': dict(acc=0x4A, zp=0x46, zpx=0x56, abs=0x4E, abx=0x5E),
    'NOP': dict(imp=0xEA),
    'ORA': dict(imm=0x09, zp=0x05, zpx=0x15, abs=0x0D, abx=0x1D, aby=0x19, izx=0x01, izy=0x11),
    'PHA': dict(imp=0x48), 'PHP': dict(imp=0x08), 'PLA': dict(imp=0x68), 'PLP': dict(imp=0x28),
    'ROL': dict(acc=0x2A, zp=0x26, zpx=0x36, abs=0x2E, abx=0x3E),
    'ROR': dict(acc=0x6A, zp=0x66, zpx=0x76, abs=0x6E, abx=0x7E),
    'RTI': dict(imp=0x40), 'RTS': dict(imp=0x60),
    'SBC': dict(imm=0xE9, zp=0xE5, zpx=0xF5, abs=0xED, abx=0xFD, aby=0xF9, izx=0xE1, izy=0xF1),
    'SEC': dict(imp=0x38), 'SED': dict(imp=0xF8), 'SEI': dict(imp=0x78),
    'STA': dict(zp=0x85, zpx=0x95, abs=0x8D, abx=0x9D, aby=0x99, izx=0x81, izy=0x91),
    'STX': dict(zp=0x86, zpy=0x96, abs=0x8E),
    'STY': dict(zp=0x84, zpx=0x94, abs=0x8C),
    'TAX': dict(imp=0xAA), 'TAY': dict(imp=0xA8), 'TSX': dict(imp=0xBA),
    'TXA': dict(imp=0x8A), 'TXS': dict(imp=0x9A), 'TYA': dict(imp=0x98),
    # undocumented, but used by real programs
    'LAX': dict(zp=0xA7, zpy=0xB7, abs=0xAF, aby=0xBF, izx=0xA3, izy=0xB3),
    'SAX': dict(zp=0x87, zpy=0x97, abs=0x8F, izx=0x83),
    'DCP': dict(zp=0xC7, zpx=0xD7, abs=0xCF, abx=0xDF, aby=0xDB, izx=0xC3, izy=0xD3),
    'ISC': dict(zp=0xE7, zpx=0xF7, abs=0xEF, abx=0xFF, aby=0xFB, izx=0xE3, izy=0xF3),
    'SLO': dict(zp=0x07, zpx=0x17, abs=0x0F, abx=0x1F, aby=0x1B, izx=0x03, izy=0x13),
    'RLA': dict(zp=0x27, zpx=0x37, abs=0x2F, abx=0x3F, aby=0x3B, izx=0x23, izy=0x33),
    'SRE': dict(zp=0x47, zpx=0x57, abs=0x4F, abx=0x5F, aby=0x5B, izx=0x43, izy=0x53),
    'RRA': dict(zp=0x67, zpx=0x77, abs=0x6F, abx=0x7F, aby=0x7B, izx=0x63, izy=0x73),
    'ANC': dict(imm=0x0B), 'ALR': dict(imm=0x4B), 'ARR': dict(imm=0x6B), 'SBX': dict(imm=0xCB),
}
SIZE = dict(imp=1, acc=1, imm=2, zp=2, zpx=2, zpy=2, izx=2, izy=2, rel=2, abs=3, abx=3, aby=3, ind=3)


class AsmError(Exception):
    pass


def screen_code(c):
    c = ord(c) & 0x7F
    return c + 64 if c < 32 else c - 32 if c < 96 else c


class Expr:
    """Recursive-descent expression evaluator. Unknown labels raise
    KeyError in pass 1 (the caller then assumes a 16-bit value)."""
    TOK = re.compile(r"\s*(?:(\$[0-9A-Fa-f]+)|(%[01]+)|(\d+)|('(?:\\.|[^'])')|([A-Za-z_.@][\w.@]*)|(<<|>>|[-+*/%&|^~<>()]))")

    def __init__(self, text, asm):
        self.asm = asm
        self.toks = []
        pos = 0
        text = text.strip()
        while pos < len(text):
            m = self.TOK.match(text, pos)
            if not m or m.end() == pos:
                raise AsmError(f"bad expression: {text}")
            pos = m.end()
            self.toks.append(m.groups())
        self.i = 0

    def peek(self):
        return self.toks[self.i] if self.i < len(self.toks) else None

    def op(self):
        t = self.peek()
        return t[5] if t else None

    def value(self):
        v = self.binary(0)
        if self.i != len(self.toks):
            raise AsmError("junk after expression")
        return v

    LEVELS = [['|'], ['^'], ['&'], ['<<', '>>'], ['+', '-'], ['*', '/', '%']]

    def binary(self, level):
        if level == len(self.LEVELS):
            return self.unary()
        v = self.binary(level + 1)
        while self.op() in self.LEVELS[level]:
            o = self.op()
            self.i += 1
            w = self.binary(level + 1)
            v = {'|': v | w, '^': v ^ w, '&': v & w, '<<': v << w, '>>': v >> w,
                 '+': v + w, '-': v - w, '*': v * w,
                 '/': v // w if w else 0, '%': v % w if w else 0}[o]
        return v

    def unary(self):
        o = self.op()
        if o in ('-', '~', '<', '>'):
            self.i += 1
            v = self.unary()
            return {'-': -v, '~': ~v, '<': v & 0xFF, '>': (v >> 8) & 0xFF}[o]
        if o == '(':
            self.i += 1
            v = self.binary(0)
            if self.op() != ')':
                raise AsmError("missing )")
            self.i += 1
            return v
        if o == '*':                         # current address
            self.i += 1
            return self.asm.pc
        t = self.peek()
        if not t:
            raise AsmError("missing value")
        self.i += 1
        hexv, binv, dec, ch, name, _ = t
        if hexv: return int(hexv[1:], 16)
        if binv: return int(binv[1:], 2)
        if dec: return int(dec)
        if ch:
            body = ch[1:-1]
            return ord(body[-1])
        if name:
            return self.asm.lookup(name)
        raise AsmError("bad value")


class Assembler:
    def __init__(self):
        self.symbols = {}
        self.sizes = {}          # (file, line) -> instruction size chosen in pass 1
        self.scope = ''

    def lookup(self, name):
        key = self.mangle(name)
        if key in self.symbols:
            return self.symbols[key]
        if self.pass_no == 2:
            raise AsmError(f"unknown label: {name}")
        raise KeyError(name)

    def mangle(self, name):
        return self.scope + name if name[0] in '.@' else name

    def eval(self, text):
        return Expr(text, self).value()

    def try_eval(self, text):
        try:
            return self.eval(text), True
        except KeyError:
            return 0, False

    # ---- output ----
    def emit(self, *bs):
        if self.pc is None:
            raise AsmError("no .org yet")
        for b in bs:
            if self.pass_no == 2:
                if not -128 <= b <= 255:
                    raise AsmError(f"byte out of range: {b}")
                self.seg.append(b & 0xFF)
            self.pc += 1

    def new_segment(self, addr):
        self.pc = addr
        if self.pass_no == 2:
            self.seg = bytearray()
            self.segments.append((addr, self.seg))

    # ---- one line ----
    def line(self, text, where):
        text = re.sub(r";.*$", "", text) if '"' not in text and "'" not in text else self.strip_comment(text)
        if not text.strip():
            return
        m = re.match(r"^\s*([A-Za-z_.@][\w.@]*)\s*=\s*(.+)$", text)
        if m:
            name, expr = m.groups()
            v, ok = self.try_eval(expr)
            if ok or self.pass_no == 1:
                self.symbols[self.mangle(name)] = v
            return
        m = re.match(r"^\s*([A-Za-z_.@][\w.@]*):(.*)$", text)
        if m:
            name, text = m.groups()
            if name[0] not in '.@':
                self.scope = name
            key = self.mangle(name)
            if self.pass_no == 1 and key in self.symbols and key not in self.redefinable:
                raise AsmError(f"label defined twice: {name}")
            self.symbols[key] = self.pc
            self.redefinable.discard(key)
            if not text.strip():
                return
        parts = text.strip().split(None, 1)
        word = parts[0]
        arg = parts[1].strip() if len(parts) > 1 else ''
        if word.startswith('.'):
            self.directive(word.lower(), arg, where)
        else:
            self.instruction(word.upper(), arg, where)

    @staticmethod
    def strip_comment(text):
        out, q = [], None
        for c in text:
            if q:
                out.append(c)
                if c == q:
                    q = None
            elif c in '"\'':
                q = c
                out.append(c)
            elif c == ';':
                break
            else:
                out.append(c)
        return ''.join(out)

    @staticmethod
    def split_args(arg):
        out, cur, q = [], '', None
        for c in arg:
            if q:
                cur += c
                if c == q:
                    q = None
            elif c in '"':
                q = c
                cur += c
            elif c == ',':
                out.append(cur.strip())
                cur = ''
            else:
                cur += c
        if cur.strip():
            out.append(cur.strip())
        return out

    def value_or_zero(self, text):
        v, ok = self.try_eval(text)
        return v

    def directive(self, d, arg, where):
        if d == '.org':
            self.new_segment(self.eval(arg))
        elif d in ('.byte', '.db', '.text'):
            for a in self.split_args(arg):
                if a.startswith('"'):
                    for c in a[1:-1]:
                        self.emit(ord(c))
                else:
                    self.emit(self.value_or_zero(a) if self.pass_no == 1 else self.eval(a))
        elif d == '.screen':
            for a in self.split_args(arg):
                if a.startswith('"'):
                    for c in a[1:-1]:
                        self.emit(screen_code(c))
                else:
                    self.emit(self.value_or_zero(a) if self.pass_no == 1 else self.eval(a))
        elif d in ('.word', '.dw'):
            for a in self.split_args(arg):
                v = self.value_or_zero(a) if self.pass_no == 1 else self.eval(a)
                self.emit(v & 0xFF, (v >> 8) & 0xFF)
        elif d == '.ds':
            a = self.split_args(arg)
            n = self.eval(a[0])
            fill = self.eval(a[1]) if len(a) > 1 else 0
            for _ in range(n):
                self.emit(fill)
        elif d == '.align':
            a = self.split_args(arg)
            n = self.eval(a[0])
            fill = self.eval(a[1]) if len(a) > 1 else 0
            while self.pc % n:
                self.emit(fill)
        elif d == '.include':
            self.source(os.path.join(os.path.dirname(where[0]), arg.strip('"')))
        elif d == '.incbin':
            with open(os.path.join(os.path.dirname(where[0]), arg.strip('"')), 'rb') as f:
                for b in f.read():
                    self.emit(b)
        elif d == '.init':
            v = self.value_or_zero(arg) if self.pass_no == 1 else self.eval(arg)
            if self.pass_no == 2:
                pc = self.pc
                self.segments.append((0x2E2, bytearray([v & 0xFF, v >> 8])))
                self.seg = bytearray()
                self.segments.append((pc, self.seg))
        elif d == '.run':
            self.run = arg
        else:
            raise AsmError(f"unknown directive {d}")

    def instruction(self, mn, arg, where):
        if mn not in OPS:
            raise AsmError(f"unknown instruction {mn}")
        modes = OPS[mn]
        a = arg.strip()
        expr = None
        if a == '' or (a.upper() == 'A' and 'acc' in modes):
            mode = 'acc' if 'acc' in modes else 'imp'
        elif a.startswith('#'):
            mode, expr = 'imm', a[1:]
        elif re.match(r"^\(.*,\s*[Xx]\s*\)$", a):
            mode, expr = 'izx', re.sub(r",\s*[Xx]\s*\)$", "", a[1:])
        elif re.match(r"^\(.*\)\s*,\s*[Yy]$", a):
            mode, expr = 'izy', re.sub(r"\)\s*,\s*[Yy]$", "", a[1:])
        elif mn == 'JMP' and a.startswith('(') and a.endswith(')'):
            mode, expr = 'ind', a[1:-1]
        else:
            idx = None
            m = re.match(r"^(.*?),\s*([XxYy])$", a)
            if m:
                a, idx = m.group(1), m.group(2).upper()
            expr = a
            if 'rel' in modes:
                mode = 'rel'
            else:
                key = where
                v, known = self.try_eval(a)
                zp_mode = {None: 'zp', 'X': 'zpx', 'Y': 'zpy'}[idx]
                abs_mode = {None: 'abs', 'X': 'abx', 'Y': 'aby'}[idx]
                if self.pass_no == 1:
                    forced_abs = a.startswith('!')
                    use_zp = known and 0 <= v < 256 and zp_mode in modes and not forced_abs
                    if not use_zp and abs_mode not in modes:
                        use_zp = zp_mode in modes
                    self.sizes[key] = zp_mode if use_zp else abs_mode
                mode = self.sizes[key]
                if expr.startswith('!'):
                    expr = expr[1:]
        if mode not in modes:
            raise AsmError(f"{mn} can't use that addressing mode")
        op = modes[mode]
        size = SIZE[mode]
        if self.pass_no == 1:
            self.emit(*([0] * size))
            return
        if size == 1:
            self.emit(op)
            return
        v = self.eval(expr)
        if mode == 'rel':
            off = v - (self.pc + 2)
            if not -128 <= off <= 127:
                raise AsmError(f"branch too far ({off})")
            self.emit(op, off & 0xFF)
        elif size == 2:
            if not -128 <= v <= 255:
                raise AsmError(f"value too big for one byte: {v}")
            self.emit(op, v & 0xFF)
        else:
            self.emit(op, v & 0xFF, (v >> 8) & 0xFF)

    def source(self, path):
        with open(path) as f:
            for n, text in enumerate(f, 1):
                try:
                    self.line(text.rstrip('\n'), (path, n))
                except AsmError as e:
                    raise AsmError(f"{path}:{n}: {e}") from None

    def assemble(self, path):
        for self.pass_no in (1, 2):
            self.pc = None
            self.scope = ''
            self.segments = []
            self.seg = None
            self.run = None
            self.redefinable = set(self.symbols) if self.pass_no == 2 else set()
            self.source(path)
        segs = [(a, bytes(s)) for a, s in self.segments if s]
        if self.run:
            v = self.eval(self.run)
            segs.append((0x2E0, bytes([v & 0xFF, v >> 8])))
        return segs


def write_xex(segs):
    out = bytearray(b'\xff\xff')
    for addr, data in segs:
        out += bytes([addr & 0xFF, addr >> 8, (addr + len(data) - 1) & 0xFF, (addr + len(data) - 1) >> 8])
        out += data
    return bytes(out)


def write_raw(segs):
    lo = min(a for a, _ in segs)
    hi = max(a + len(d) for a, d in segs)
    img = bytearray(hi - lo)
    for a, d in segs:
        img[a - lo:a - lo + len(d)] = d
    return bytes(img)


def write_atr(segs, sectors=720):
    """A single-density boot disk: the image (with the boot header at its
    start) fills sectors 1, 2, 3 ..."""
    img = write_raw(segs)
    nsec = (len(img) + 127) // 128
    img = bytearray(img + bytes(nsec * 128 - len(img)))
    img[1] = nsec                            # boot sector count
    sectors = max(sectors, nsec)
    data = bytes(img) + bytes(sectors * 128 - len(img))
    paras = len(data) // 16
    head = bytes([0x96, 0x02, paras & 0xFF, (paras >> 8) & 0xFF, 128, 0, (paras >> 16) & 0xFF]) + bytes(9)
    return head + data


def write_car(segs):
    """A .CAR file: "CART", type (1 = 8K, 2 = 16K), checksum, the ROM."""
    img = write_raw(segs)
    kind = {8192: 1, 16384: 2}.get(len(img))
    if not kind:
        raise AsmError(f"a cartridge must be 8K or 16K, not {len(img)} bytes")
    return b'CART' + kind.to_bytes(4, 'big') + (sum(img) & 0xFFFFFFFF).to_bytes(4, 'big') + bytes(4) + img


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('source')
    ap.add_argument('-o', '--output', required=True)
    ap.add_argument('-f', '--format', choices=('xex', 'raw', 'atr', 'car'), default='xex')
    ap.add_argument('-s', '--symbols', help='write label values to this file')
    args = ap.parse_args()
    asm = Assembler()
    try:
        segs = asm.assemble(args.source)
    except AsmError as e:
        sys.exit(f"asm6502: {e}")
    try:
        out = {'xex': write_xex, 'raw': write_raw, 'atr': write_atr, 'car': write_car}[args.format](segs)
    except AsmError as e:
        sys.exit(f"asm6502: {e}")
    with open(args.output, 'wb') as f:
        f.write(out)
    if args.symbols:
        with open(args.symbols, 'w') as f:
            for k, v in sorted(asm.symbols.items()):
                f.write(f"{k} = ${v & 0xFFFF:04X}\n")


if __name__ == '__main__':
    main()
