#!/usr/bin/env python3
"""qemu_matrix.py - test the real kernel on QEMU's PC hardware.

    tools/qemu_matrix.py [-j N] [-k] [NAME ...]

Boots build/os.img (and images made for a test) with several machines -
memory sizes, CPUs, sound cards - types into them through the QEMU
monitor, and checks what happened: text read straight out of the Atari
memory, the frame counter against the host's clock, the colours of a
screenshot, the pitch of what the sound card played. Without NAMEs it runs
every test; -k keeps the screenshots and recordings in build/qm/.
"""
import argparse, os, re, socket, struct, subprocess, sys, tempfile, threading, time, wave

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'build')
OUT = os.path.join(BUILD, 'qm')


def symbol(name):
    out = subprocess.run(['nm', os.path.join(BUILD, 'kernel.elf')], capture_output=True,
                         text=True, check=True).stdout
    return int(re.search(r'^([0-9a-f]+) \w ' + re.escape(name) + '$', out, re.M).group(1), 16)


def assemble(src, name, pack_files):
    """a test program from host/m/, put on its own disk pack and image"""
    os.makedirs(OUT, exist_ok=True)
    xex = os.path.join(OUT, name)
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/asm6502.py'),
                    os.path.join(ROOT, 'host/m', src), '-o', xex], check=True)
    pack_files.append(xex)


def make_image(files, tag):
    pak, img = os.path.join(OUT, tag + '.pak'), os.path.join(OUT, tag + '.img')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/mkpack.py'), '-o', pak] + files,
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['sh', os.path.join(ROOT, 'tools/mkimage.sh'), os.path.join(BUILD, 'kernel.bin'),
                    pak, img], check=True, stdout=subprocess.DEVNULL, cwd=ROOT)
    return img


class Qemu:
    """one QEMU, driven through its monitor"""
    KEYS = {' ': 'spc', '"': 'shift-apostrophe', ',': 'comma', '.': 'dot', ':': 'shift-semicolon',
            ';': 'semicolon', '=': 'equal', '-': 'minus', '+': 'shift-equal', '*': 'shift-8',
            '(': 'shift-9', ')': 'shift-0', '$': 'shift-4', '/': 'slash', '?': 'shift-slash'}

    def __init__(self, img, args=(), wav=None):
        self.tmp = tempfile.mkdtemp(prefix='retro-qm-')
        mon = os.path.join(self.tmp, 'mon')
        cmd = ['qemu-system-i386', '-drive', f'format=raw,file={img},snapshot=on',
               '-display', 'none', '-monitor', f'unix:{mon},server,nowait', '-no-reboot']
        if wav:
            cmd += ['-audiodev', f'wav,id=snd,path={wav}']
        self.proc = subprocess.Popen(cmd + list(args), stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE)
        for _ in range(200):
            if os.path.exists(mon):
                break
            time.sleep(0.05)
        self.s = socket.socket(socket.AF_UNIX)
        self.s.connect(mon)
        self._prompt()

    def _prompt(self):
        data = b''
        while not data.endswith(b'(qemu) '):
            chunk = self.s.recv(65536)
            if not chunk:
                raise RuntimeError('QEMU went away')
            data += chunk
        return data.decode(errors='replace')

    def cmd(self, c):
        self.s.sendall((c + '\n').encode())
        return self._prompt()

    def type(self, text):
        for ch in text:
            k = self.KEYS.get(ch) or (('shift-' + ch.lower()) if ch.isupper() else ch)
            if ch == '\n':
                k = 'ret'
            self.cmd(f'sendkey {k} 60')
            time.sleep(0.07)

    def mem(self, addr, n):
        out, data = '', []
        while len(data) < n:
            k = min(n - len(data), 256)
            out = self.cmd(f'xp /{k}xb 0x{addr + len(data):x}')
            data += [int(x, 16) for x in re.findall(r'0x([0-9a-f]{2})\b', out.split('\n', 1)[1])]
        return bytes(data[:n])

    def screen_text(self, vmem):
        """the GRAPHICS 0 screen at SAVMSC, as ASCII lines"""
        m = self.mem(vmem + 0x58, 2)
        scr = self.mem(vmem + (m[0] | m[1] << 8), 960)
        lines = []
        for r in range(24):
            row = ''
            for c in scr[r * 40:r * 40 + 40]:
                c &= 0x7F
                ch = c + 32 if c < 64 else c - 64 if c < 96 else c
                row += chr(ch) if 32 <= ch < 123 and ch != 96 else '?'
            lines.append(row.rstrip())
        return '\n'.join(lines)

    def shot(self, path):
        ppm = os.path.join(self.tmp, 's.ppm')
        self.cmd(f'screendump {ppm}')
        for _ in range(50):
            if os.path.exists(ppm) and os.path.getsize(ppm) > 15:
                break
            time.sleep(0.05)
        time.sleep(0.1)
        data = open(ppm, 'rb').read()
        parts = data.split(maxsplit=4)
        w, h = int(parts[1]), int(parts[2])
        pix = parts[4][:w * h * 3]
        if path:
            write_png(path, w, h, pix)
        return w, h, pix

    def close(self):
        try:
            self.s.sendall(b'quit\n')
            self.proc.wait(10)
        except Exception:
            self.proc.kill()


def write_png(path, w, h, pix):
    import zlib
    raw = b''.join(b'\0' + pix[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def colours(pix):
    """share of the screen in each colour, most common first"""
    counts = {}
    for i in range(0, len(pix), 3 * 7):         # every 7th pixel is plenty
        c = pix[i:i + 3]
        counts[c] = counts.get(c, 0) + 1
    total = sum(counts.values())
    return sorted(((n / total, tuple(c)) for c, n in counts.items()), reverse=True)


def frame_rates(q, vmem, windows, seconds):
    """RTCLOK ($12-$14) against the host's monotonic clock, in windows"""
    def read():
        t0 = time.monotonic()
        b = q.mem(vmem + 0x12, 3)
        return (t0 + time.monotonic()) / 2, b[0] << 16 | b[1] << 8 | b[2]
    rates, (t1, f1) = [], read()
    for _ in range(windows):
        time.sleep(seconds)
        t2, f2 = read()
        rates.append((f2 - f1) / (t2 - t1))
        t1, f1 = t2, f2
    return rates


# ---- the tests --------------------------------------------------------------

class Result:
    def __init__(self, name):
        self.name, self.ok, self.notes = name, True, []

    def check(self, what, ok, detail=''):
        if not ok:
            self.ok = False
        self.notes.append(('ok   ' if ok else 'FAIL ') + what + (f' ({detail})' if detail else ''))


def t_boot(r, keep):
    """boots to READY and takes typing (timer and keyboard interrupts)"""
    vmem = symbol('vmem')
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '64'])
    try:
        time.sleep(6)
        q.type('? 6*7\n')
        time.sleep(1.5)
        text = q.screen_text(vmem)
        r.check('READY on the screen', 'READY' in text)
        r.check('BASIC answered ? 6*7', '42' in text, text.replace('\n', '|')[:120])
        if keep:
            q.shot(os.path.join(OUT, 'boot.png'))
    finally:
        q.close()


def speed(r, keep, cpu, label):
    files = []
    assemble('clock.asm', 'CLOCK.XEX', files)
    img = make_image(files, 'clock')
    vmem = symbol('vmem')
    q = Qemu(img, ['-m', '64', '-cpu', cpu])
    try:
        time.sleep(6)
        q.type('DOS\n')
        time.sleep(2)
        q.type('a')
        time.sleep(3)
        # The host is shared: a window may lose frames to other work, but
        # pacing shows in the best ones, and none may run fast. One frame
        # in a 10 s window is 0.1 frames a second.
        fps = frame_rates(q, vmem, 4, 10)
        shown = ' '.join(f'{f:.2f}' for f in fps)
        r.check(f'{label}: reaches 49.86 frames a second', abs(max(fps) - 49.861) < 0.15, shown)
        r.check(f'{label}: never faster', max(fps) < 49.861 + 0.15, shown)
    finally:
        q.close()


def t_speed_pit(r, keep):
    """frame pacing from the PIT (no invariant TSC)"""
    speed(r, keep, 'qemu32', 'PIT clock')


def t_speed_tsc(r, keep):
    """frame pacing from the time stamp counter"""
    speed(r, keep, 'max,+invtsc', 'TSC clock')


def t_low_memory(r, keep):
    """too little RAM: a message, not a crash"""
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '16'])
    try:
        time.sleep(5)
        w, h, pix = q.shot(os.path.join(OUT, 'lowmem.png') if keep else None)
        c = colours(pix)
        red = sum(s for s, rgb in c if rgb == (160, 24, 24))
        white = sum(s for s, rgb in c if rgb == (255, 255, 255))
        r.check('16 MB: red message screen', red > 0.8, f'{red:.0%} red')
        r.check('16 MB: text on it', white > 0.003, f'{white:.2%} white')
    finally:
        q.close()
    vmem = symbol('vmem')
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '24'])
    try:
        time.sleep(6)
        r.check('24 MB: boots to READY', 'READY' in q.screen_text(vmem))
    finally:
        q.close()


def t_panic(r, keep):
    """a CPU exception: the panic screen is readable (QEMU injects an NMI)"""
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '64'])
    try:
        time.sleep(5)
        q.cmd('nmi')
        time.sleep(1)
        w, h, pix = q.shot(os.path.join(OUT, 'panic.png') if keep else None)
        c = colours(pix)
        red = sum(s for s, rgb in c if rgb == (160, 24, 24))
        white = sum(s for s, rgb in c if rgb == (255, 255, 255))
        r.check('panic screen is red', red > 0.8, f'{red:.0%}')
        r.check('panic text is there', white > 0.005, f'{white:.2%}')
    finally:
        q.close()


TESTS = [t_boot, t_speed_pit, t_speed_tsc, t_low_memory, t_panic]


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('names', nargs='*')
    ap.add_argument('-j', type=int, default=3, help='tests at the same time (default 3)')
    ap.add_argument('-k', action='store_true', help='keep screenshots and recordings')
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    tests = [t for t in TESTS if not args.names or t.__name__[2:] in args.names]
    results, lock = [], threading.Lock()

    def run(t):
        r = Result(t.__name__[2:])
        try:
            t(r, args.k)
        except Exception as e:
            r.check('ran to the end', False, repr(e))
        with lock:
            results.append(r)
            print(f"{'ok  ' if r.ok else 'FAIL'} {r.name}: {t.__doc__.strip()}")
            for n in r.notes:
                print('       ' + n)

    # timing tests one at a time, so that tests don't slow each other down
    alone = [t for t in tests if t.__name__.startswith('t_speed')]
    pending = [t for t in tests if t not in alone]
    while pending:
        batch, pending = pending[:args.j], pending[args.j:]
        threads = [threading.Thread(target=run, args=(t,)) for t in batch]
        for th in threads:
            th.start()
        for th in threads:
            th.join()
    for t in alone:
        run(t)
    bad = sum(not r.ok for r in results)
    print(f'qemu: {len(results) - bad} passed, {bad} failed')
    sys.exit(bad != 0)


if __name__ == '__main__':
    main()
