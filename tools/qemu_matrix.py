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
import argparse, os, re, socket, struct, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BUILD = os.path.join(ROOT, 'build')
OUT = os.path.join(BUILD, 'qm')


def symbol(name, elf='kernel.elf'):
    out = subprocess.run(['nm', os.path.join(BUILD, elf)], capture_output=True,
                         text=True, check=True).stdout
    return int(re.search(r'^([0-9a-f]+) \w ' + re.escape(name) + '$', out, re.M).group(1), 16)


def assemble(src, name, pack_files):
    """a test program from host/m/, put on its own disk pack and image"""
    os.makedirs(OUT, exist_ok=True)
    xex = os.path.join(OUT, name)
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/asm6502.py'),
                    os.path.join(ROOT, 'host/m', src), '-o', xex], check=True)
    pack_files.append(xex)


def make_image(files, tag, boot_bpp=None):
    pak, img = os.path.join(OUT, tag + '.pak'), os.path.join(OUT, tag + '.img')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/mkpack.py'), '-o', pak, '--free', '0'] + files,
                   check=True, stdout=subprocess.DEVNULL)
    env = dict(os.environ)
    if boot_bpp:
        env['BOOT_BPP'] = str(boot_bpp)
    subprocess.run(['sh', os.path.join(ROOT, 'tools/mkimage.sh'), os.path.join(BUILD, 'kernel.bin'),
                    pak, img], check=True, stdout=subprocess.DEVNULL, cwd=ROOT, env=env)
    return img


class Qemu:
    """one QEMU, driven through its monitor"""
    KEYS = {' ': 'spc', '"': 'shift-apostrophe', ',': 'comma', '.': 'dot', ':': 'shift-semicolon',
            ';': 'semicolon', '=': 'equal', '-': 'minus', '+': 'shift-equal', '*': 'shift-8',
            '(': 'shift-9', ')': 'shift-0', '$': 'shift-4', '/': 'slash', '?': 'shift-slash'}

    def __init__(self, img, args=(), wav=None):
        self.tmp = tempfile.mkdtemp(prefix='retro-qm-')
        mon = os.path.join(self.tmp, 'mon')
        cmd = ['qemu-system-i386', '-display', 'none', '-monitor', f'unix:{mon},server,nowait',
               '-no-reboot']
        if img:                         # else the test brings its own disks
            cmd += ['-drive', f'format=raw,file={img},snapshot=on']
        self.proc = subprocess.Popen(cmd + list(args), stdout=subprocess.DEVNULL,
                                     stderr=subprocess.PIPE)
        for _ in range(200):
            if os.path.exists(mon):
                break
            time.sleep(0.05)
        self.s = socket.socket(socket.AF_UNIX)
        try:
            for _ in range(200):        # a loaded host starts QEMU slowly
                try:
                    self.s.connect(mon)
                    break
                except (ConnectionRefusedError, FileNotFoundError):
                    time.sleep(0.05)
            else:
                raise RuntimeError('QEMU did not open its monitor')
            self._prompt()
        except BaseException:           # nobody will call close() on a half-made object
            self.proc.kill()
            raise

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

class Skip(Exception):
    """a test that cannot say anything on this host right now"""


def need_quiet_host(what):
    """Frame rates need CPU time: with the host busy they measure the host.
    Say so, instead of failing (or passing) for the wrong reason."""
    load, cores = os.getloadavg()[0], os.cpu_count() or 1
    if load > cores / 2:
        raise Skip(f'{what}: the host is busy (load {load:.1f} on {cores} cores); '
                   f'run it again when it is quiet')


class Result:
    def __init__(self, name):
        self.name, self.ok, self.notes, self.skipped = name, True, [], None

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
    need_quiet_host('frame rate')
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


def analyse(path):
    """windows of 0.25 s of a recording: (loudness, rising crossings a second)"""
    # QEMU leaves the sizes in the header at 0 when it is stopped: read the
    # format from it, and the samples from the end of the header to the end
    data = open(path, 'rb').read()
    if data[:4] != b'RIFF' or data[8:16] != b'WAVEfmt ':
        raise RuntimeError('not a WAVE file')
    ch, rate, width = struct.unpack('<H I 6x H', data[22:36])
    width //= 8
    raw = data[44:]
    raw = raw[:len(raw) // 2 * 2]
    if width != 2:
        raise RuntimeError(f'unexpected sample width {width}')
    if not raw:
        raise RuntimeError('the recording is empty: the card played nothing')
    s = struct.unpack(f'<{len(raw) // 2}h', raw)
    mono = [sum(s[i:i + ch]) // ch for i in range(0, len(s) - ch + 1, ch)]
    win, out = rate // 4, []
    for a in range(0, len(mono) - win + 1, win):
        part = mono[a:a + win]
        loud = max(part) - min(part)
        mid, up, n = (max(part) + min(part)) // 2, False, 0
        for v in part:
            if not up and v > mid + loud // 4:
                up, n = True, n + 1
            elif up and v < mid - loud // 4:
                up = False
        out.append((loud, n * 4))
    return out


def sound(r, keep, name, devices, machine_args=()):
    """BASIC plays 260 Hz for 8 s, then END: pitch, no gaps, silence"""
    vmem = symbol('vmem')
    wav = os.path.join(OUT, f'{name}.wav')
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '64'] + list(machine_args) + list(devices), wav=wav)
    try:
        time.sleep(6)
        q.type('SOUND 0,121,10,8\n')
        time.sleep(8)
        q.type('END\n')
        time.sleep(3)
    finally:
        q.close()
    try:
        win = analyse(wav)
    except Exception as e:
        r.check('recording', False, repr(e))
        return
    # Typing makes key clicks, which are loud too: the tone is what has the
    # right pitch. It must run on without a gap, and END must stop it.
    tone = [i for i, (l, hz) in enumerate(win) if l > 4000 and abs(hz - 260) <= 8]
    r.check('there is a 260 Hz tone', len(tone) >= 20, f'{len(tone)} of {len(win)} windows of 0.25 s')
    if len(tone) < 20:
        r.check('pitches heard', False, str([hz for l, hz in win if l > 4000][:12]))
        return
    # runs of windows with the right pitch; typing END clicks into the end
    runs, start = [], tone[0]
    for prev, i in zip(tone, tone[1:] + [None]):
        if i != prev + 1:
            runs.append((start, prev))
            start = i
    best = max(runs, key=lambda x: x[1] - x[0])
    length = best[1] - best[0] + 1
    r.check('one tone, no gaps', length >= 24 and sum(b - a + 1 for a, b in runs) - length <= 2,
            f'runs of windows {runs}')
    r.check('it lasts about 7 s', 24 <= length <= 40, f'{length / 4:.2f} s')
    tail = win[-4:]
    r.check('END silences it', all(l <= 4000 for l, _ in tail), f'last second: {[l for l, _ in tail]}')
    if not keep:
        os.remove(wav)


def t_sound_hda(r, keep):
    """Intel HD Audio plays BASIC's SOUND"""
    sound(r, keep, 'hda', ['-audiodev', 'wav,id=snd,path=' + os.path.join(OUT, 'hda.wav'),
                           '-device', 'intel-hda', '-device', 'hda-duplex,audiodev=snd'])


def t_sound_hda_ich9(r, keep):
    """HD Audio, ICH9 controller with an output-only codec"""
    sound(r, keep, 'hda9', ['-audiodev', 'wav,id=snd,path=' + os.path.join(OUT, 'hda9.wav'),
                            '-device', 'ich9-intel-hda', '-device', 'hda-output,audiodev=snd'])


def t_sound_ac97(r, keep):
    """AC'97 plays BASIC's SOUND"""
    sound(r, keep, 'ac97', ['-audiodev', 'wav,id=snd,path=' + os.path.join(OUT, 'ac97.wav'),
                            '-device', 'AC97,audiodev=snd'])


def t_sound_sb16(r, keep):
    """Sound Blaster 16 plays BASIC's SOUND (16-bit stereo)"""
    sound(r, keep, 'sb16', ['-audiodev', 'wav,id=snd,path=' + os.path.join(OUT, 'sb16.wav'),
                            '-device', 'sb16,audiodev=snd'])


def t_sound_sb8(r, keep):
    """a Sound Blaster 2.0 plays BASIC's SOUND (8-bit mono)"""
    sound(r, keep, 'sb8', ['-audiodev', 'wav,id=snd,path=' + os.path.join(OUT, 'sb8.wav'),
                           '-device', 'sb16,audiodev=snd,version=0x0201'])


def keys_program(tag, src='pads.asm', name='PADS.XEX'):
    files = []
    assemble(src, name, files)
    return make_image(files, tag)


def t_joysticks(r, keep):
    """keypad joystick, arrow keys, second joystick on WASD with Scroll Lock"""
    vmem = symbol('vmem')
    q = Qemu(keys_program('pads'), ['-m', '64'])
    try:
        time.sleep(6)
        q.type('DOS\n')
        time.sleep(2)
        q.type('a')
        time.sleep(3)

        def seen(keys, text):
            """hold keys for a moment; the program prints each change"""
            q.cmd(f'sendkey {keys} 600')
            time.sleep(1.4)
            shown = q.screen_text(vmem)
            ok = text in shown
            r.check(f'{keys}: {text}', ok, '' if ok else shown.replace('\n', '|')[-90:])
            return shown

        seen('kp_8', 'S0 0E')
        seen('kp_2', 'S0 0D')
        seen('kp_4', 'S0 0B')
        seen('kp_6', 'S0 07')
        seen('kp_7', 'S0 0A')               # up + left
        seen('kp_3', 'S0 05')               # down + right
        seen('up', 'S0 0E')                 # the arrow keys too
        seen('kp_0', 'T0 00')
        seen('kp_enter', 'T0 00')
        seen('alt', 'T0 00')
        before = q.screen_text(vmem)
        q.cmd('sendkey w 600')
        time.sleep(1.2)
        r.check('W does nothing before Scroll Lock', 'S1 0E' not in q.screen_text(vmem))
        q.cmd('sendkey scroll_lock 100')
        time.sleep(0.5)
        seen('w', 'S1 0E')
        seen('s', 'S1 0D')
        seen('a', 'S1 0B')
        seen('d', 'S1 07')
        seen('shift', 'T1 00')
        q.cmd('sendkey scroll_lock 100')
        time.sleep(0.5)
        q.cmd('sendkey w 600')
        time.sleep(1.2)
        shown = q.screen_text(vmem)
        r.check('W does nothing after Scroll Lock again', shown.count('S1 0E') <= 1, shown.replace('\n', '|')[-60:])
        if keep:
            q.shot(os.path.join(OUT, 'joysticks.png'))
    finally:
        q.close()


def t_pause_turbo_menu(r, keep):
    """F9 stops the machine, F10 makes it faster while held"""
    need_quiet_host('pause, turbo and the frame rate')
    vmem = symbol('vmem')
    q = Qemu(keys_program('clk', 'clock.asm', 'CLOCK.XEX'), ['-m', '64'])
    try:
        time.sleep(6)
        q.type('DOS\n')
        time.sleep(2)
        q.type('a')
        time.sleep(3)

        def frames():
            b = q.mem(vmem + 0x12, 3)
            return b[0] << 16 | b[1] << 8 | b[2]

        normal = frame_rates(q, vmem, 1, 3)[0]
        r.check('normal speed first', abs(normal - 49.86) < 1.5, f'{normal:.2f}')
        q.cmd('sendkey f9 100')
        time.sleep(1.0)
        f1 = frames()
        time.sleep(2.0)
        f2 = frames()
        r.check('F9: the clock stands still', f2 - f1 <= 1, f'{f2 - f1} frames in 2 s')
        q.cmd('sendkey f9 100')
        time.sleep(0.5)
        f1 = frames()
        time.sleep(2.0)
        f2 = frames()
        r.check('F9 again: it goes on', 90 <= f2 - f1 <= 110, f'{f2 - f1} frames in 2 s')
        t1, f1 = time.monotonic(), frames()
        q.cmd('sendkey f10 3500')
        time.sleep(3.0)
        t2, f2 = time.monotonic(), frames()
        fast = (f2 - f1) / (t2 - t1)
        r.check('F10 held: much faster', fast > 1.5 * normal, f'{fast:.0f} frames a second')
        time.sleep(1.5)
        slow = frame_rates(q, vmem, 1, 3)[0]
        r.check('F10 released: normal again', abs(slow - 49.86) < 1.5, f'{slow:.2f}')
    finally:
        q.close()


BLK_CHECKS = ['the boot disk is found', 'sector 0 has the boot signature',
              'the first kernel sector is the kernel in memory', 'a write is refused before blk_allow',
              '... and changed nothing', '64 sectors written and read back',
              '200 sectors (more than one command)', 'writes outside the range are refused',
              'a write that starts outside is refused', 'one read of 200 = two of 100',
              'a read beyond the disk fails', 'LBA48 above 128 GiB',
              'the disk pack is where the boot loader says']


def blk_image():
    """boot disk for the disk-driver test kernel: boot sector, that kernel, an empty pack"""
    subprocess.run(['make', '-s', os.path.join('build', 'blktest.bin')], check=True, cwd=ROOT)
    os.makedirs(OUT, exist_ok=True)
    pak, img = os.path.join(OUT, 'empty.pak'), os.path.join(OUT, 'blk.img')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/mkpack.py'), '-o', pak, '--free', '0'],
                   check=True, stdout=subprocess.DEVNULL)
    subprocess.run(['sh', os.path.join(ROOT, 'tools/mkimage.sh'), os.path.join(BUILD, 'blktest.bin'),
                    pak, img], check=True, stdout=subprocess.DEVNULL, cwd=ROOT)
    return img


def blk_run(r, args, expect_big):
    done, results = symbol('blktest_done', 'blktest.elf'), symbol('blktest_result', 'blktest.elf')
    q = Qemu(None, ['-m', '32'] + args)
    try:
        for _ in range(60):
            time.sleep(0.5)
            if q.mem(done, 1)[0]:
                break
        res = q.mem(results, len(BLK_CHECKS))
        r.check('the test kernel finished', q.mem(done, 1)[0] == 1)
        for n, name in enumerate(BLK_CHECKS):
            if n == 11 and not expect_big:
                r.check(name + ' (skipped: the disk is small)', res[n] == 3, f'result {res[n]}')
            else:
                r.check(name, res[n] == 1, f'result {res[n]}')
    finally:
        q.close()


def t_ata_plain(r, keep):
    """the disk driver on a plain IDE disk: finding it, reading, writing only where allowed"""
    img = blk_image()
    blk_run(r, ['-drive', f'format=raw,file={img},snapshot=on'], False)


def t_ata_decoy(r, keep):
    """the boot disk is the secondary slave; a disk with another sector 0 is first"""
    img = blk_image()
    decoy = os.path.join(OUT, 'decoy.img')
    with open(decoy, 'wb') as f:
        f.truncate(4 << 20)
    blk_run(r, ['-drive', f'format=raw,file={decoy},if=none,id=d0,snapshot=on',
                '-device', 'ide-hd,drive=d0,bus=ide.0,unit=0',
                '-drive', f'format=raw,file={img},if=none,id=d1,snapshot=on',
                '-device', 'ide-hd,drive=d1,bus=ide.1,unit=1,bootindex=1'], False)


def t_ata_lba48(r, keep):
    """a 130 GiB disk: sectors above 2^28 need 48-bit addresses"""
    img = blk_image()
    big = os.path.join(OUT, 'big.img')
    with open(img, 'rb') as src, open(big, 'wb') as dst:
        dst.write(src.read())
        dst.truncate(130 << 30)         # sparse: costs no space
    try:
        blk_run(r, ['-drive', f'format=raw,file={big},snapshot=on'], True)
    finally:
        os.remove(big)


def atari_rgb(color):
    """what the palette generator makes of an Atari colour byte (0-255)"""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import mkpalette
    return mkpalette.atari_rgb(color >> 4, (color & 15) / 2.0)


def share(pix, rgb, tolerance):
    """the part of the screen within tolerance of a colour"""
    return sum(s for s, c in colours(pix) if all(abs(a - b) <= tolerance for a, b in zip(c, rgb)))


def video(r, keep, bpp, tolerance, expect_vga=False, label=None):
    """BASIC and then a 6502 game, with the boot loader made to use one colour depth"""
    label = label or f'{bpp} bits'
    game = os.path.join(OUT, 'METEORS.XEX')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/asm6502.py'),
                    os.path.join(ROOT, 'samples/meteors.asm'), '-o', game], check=True)
    img = make_image([game], f'video{bpp}', bpp)
    q = Qemu(img, ['-m', '64'])
    try:
        time.sleep(6)
        w, h, pix = q.shot(os.path.join(OUT, f'video-{bpp}-basic.png') if keep else None)
        if expect_vga:
            # (QEMU shows mode 13h's 320 x 200 doubled)
            r.check(f'{label}: the VGA mode, 320 x 200', (w, h) in ((320, 200), (640, 400)), f'{w}x{h}')
        else:
            r.check(f'{label}: the picture fits three times over', w >= 1152 and h >= 720, f'{w}x{h}')
        blue = share(pix, atari_rgb(0x94), tolerance)
        r.check(f'{label}: BASIC is the right blue', blue > 0.3, f'{blue:.0%} within {tolerance}')
        q.type('DOS\n')
        time.sleep(2)
        q.type('a')
        time.sleep(3)
        w, h, pix = q.shot(os.path.join(OUT, f'video-{bpp}-game.png') if keep else None)
        ground = share(pix, atari_rgb(0xC4), tolerance)
        r.check(f'{label}: the game\'s ground is the right green', ground > 0.004, f'{ground:.2%} within {tolerance}')
        black = share(pix, (0, 0, 0), tolerance)
        r.check(f'{label}: and its sky is black', black > 0.5, f'{black:.0%}')
    finally:
        q.close()


def t_video_auto(r, keep):
    """the best mode the card has: three times over, 8 bits"""
    files = []
    game = os.path.join(OUT, 'METEORS.XEX')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/asm6502.py'),
                    os.path.join(ROOT, 'samples/meteors.asm'), '-o', game], check=True)
    img = make_image([game], 'videoauto')
    q = Qemu(img, ['-m', '64'])
    try:
        time.sleep(6)
        w, h, pix = q.shot(os.path.join(OUT, 'video-auto.png') if keep else None)
        r.check('three times over: at least 1152 x 720', w >= 1152 and h >= 720, f'{w}x{h}')
        r.check('the smallest such mode: 1152 x 864 on this card', (w, h) == (1152, 864), f'{w}x{h}')
        blue = share(pix, atari_rgb(0x94), 4)
        r.check('8 bits: the right blue (6 bits a colour)', blue > 0.3, f'{blue:.0%}')
    finally:
        q.close()


def t_video_vga(r, keep):
    """no VESA mode that will do: VGA mode 13h"""
    video(r, keep, 7, 4, expect_vga=True, label='VGA fallback')


def t_video_8(r, keep):
    """forced to 8 bits a pixel"""
    video(r, keep, 8, 4)               # the DAC has 6 bits a colour


def t_video_15(r, keep):
    """forced to 15 bits (5-5-5)"""
    video(r, keep, 15, 12)


def t_video_16(r, keep):
    """forced to 16 bits (5-6-5)"""
    video(r, keep, 16, 12)


def t_video_24(r, keep):
    """forced to 24 bits"""
    video(r, keep, 24, 2)


def t_video_32(r, keep):
    """forced to 32 bits"""
    video(r, keep, 32, 2)


def menu_rows(q):
    """the text of the F12 menu, read from the menu's own grid in guest memory"""
    raw = q.mem(symbol('chr'), 25 * 40)
    return [raw[i * 40:(i + 1) * 40].decode('ascii', 'replace').rstrip() for i in range(25)]


def menu_key(q, name, wait=0.3):
    q.cmd(f'sendkey {name} 80')
    time.sleep(wait)


def t_menu(r, keep):
    """F12 opens the menu over the picture and stops the machine; keys steer it; Esc and F12 close it; a program starts from it"""
    need_quiet_host('the menu')
    game = os.path.join(OUT, 'METEORS.XEX')
    subprocess.run([sys.executable, os.path.join(ROOT, 'tools/asm6502.py'),
                    os.path.join(ROOT, 'samples/meteors.asm'), '-o', game], check=True)
    vmem = symbol('vmem')
    q = Qemu(make_image([game], 'menu'), ['-m', '64'])
    try:
        time.sleep(6)
        bar = atari_rgb(0x36)                       # the menu's title bar
        w, h, pix = q.shot(None)
        r.check('no title bar before F12', share(pix, bar, 12) < 0.001)
        menu_key(q, 'f12', 1.2)
        w, h, pix = q.shot(os.path.join(OUT, 'menu-open.png') if keep else None)
        r.check('F12: the menu is drawn over the picture', share(pix, bar, 12) > 0.005, f'{share(pix, bar, 12):.2%}')
        rows = menu_rows(q)
        r.check('its main page is there', any('PROGRAMS AND DISKS' in x for x in rows), str(rows[1:6]))
        t1 = q.mem(vmem + 0x12, 3)
        time.sleep(2)
        r.check('the machine stands still behind it', q.mem(vmem + 0x12, 3) == t1)
        menu_key(q, 'ret')
        rows = menu_rows(q)
        r.check('Enter opens the program list', any('METEORS.XEX' in x for x in rows), str(rows[1:5]))
        menu_key(q, 'esc')
        r.check('Esc goes back to the main page', any('COLD START' in x for x in rows) or
                any('COLD START' in x for x in menu_rows(q)))
        menu_key(q, 'f12', 0.8)
        w, h, pix = q.shot(None)
        r.check('F12 closes it', share(pix, bar, 12) < 0.001 and share(pix, atari_rgb(0x94), 4) > 0.3)
        q.type('? 6*7\n')
        time.sleep(1.5)
        r.check('and BASIC goes on where it was', '42' in q.screen_text(vmem))
        t1 = q.mem(vmem + 0x12, 3)
        time.sleep(1)
        r.check('the clock runs again', q.mem(vmem + 0x12, 3) != t1)
        menu_key(q, 'f12', 1.0)                     # run the game from the menu
        menu_key(q, 'ret')
        menu_key(q, 'ret', 3.5)
        w, h, pix = q.shot(os.path.join(OUT, 'menu-run.png') if keep else None)
        r.check('a program started from the menu runs', share(pix, atari_rgb(0xC4), 4) > 0.004,
                f'{share(pix, atari_rgb(0xC4), 4):.2%} game green')
        menu_key(q, 'f12', 1.0)
        rows = menu_rows(q)
        r.check('while it runs the menu offers to leave it', any('LEAVE THE PROGRAM' in x for x in rows))
    finally:
        q.close()


def t_menu_sound(r, keep):
    """the menu mutes the sound card while it is open, and its volume setting changes the loudness"""
    need_quiet_host('menu sound')
    wav = os.path.join(OUT, 'menu.wav')
    q = Qemu(os.path.join(BUILD, 'os.img'), ['-m', '64', '-audiodev', f'wav,id=snd,path={wav}',
                                             '-device', 'sb16,audiodev=snd'])
    try:
        time.sleep(6)
        q.type('SOUND 0,121,10,8\n')
        time.sleep(3)
        menu_key(q, 'f12', 3.0)                     # open for 3 s: silence
        for k in ['down'] * 4 + ['ret', 'down'] + ['left'] * 5:
            menu_key(q, k)
        menu_key(q, 'f12', 3.5)                     # the tone again, at volume 5
    finally:
        q.close()
    win = analyse(wav)
    tone = [i for i, (l, hz) in enumerate(win) if l > 600 and abs(hz - 260) <= 8]
    runs, start = [], tone[0] if tone else 0
    for prev, i in zip(tone, tone[1:] + [None]):
        if i is None or i - prev > 3:               # a gap of three windows or more ends a stretch
            runs.append((start, prev))
            start = i
    r.check('a tone, silence, the tone again', len(runs) == 2, f'stretches {runs}')
    if len(runs) != 2:
        return
    gap = runs[1][0] - runs[0][1] - 1
    r.check('the menu was silent for most of its 3 s', gap >= 8, f'{gap} quiet windows of 0.25 s')
    med = lambda a, b: sorted(win[i][0] for i in range(a, b + 1))[(b - a) // 2]
    first, second = med(runs[0][0] + 1, runs[0][1] - 1), med(runs[1][0] + 1, runs[1][1] - 1)
    r.check('volume 5 is a quarter of 10', 0.15 * first < second < 0.35 * first, f'loudness {first} and {second}')
    if not keep:
        os.remove(wav)


TESTS = [t_boot, t_menu, t_menu_sound, t_video_auto, t_video_vga, t_video_8, t_video_15, t_video_16, t_video_24, t_video_32, t_ata_plain, t_ata_decoy, t_ata_lba48, t_joysticks, t_pause_turbo_menu, t_speed_pit, t_speed_tsc, t_low_memory, t_panic,
         t_sound_hda, t_sound_hda_ich9, t_sound_ac97, t_sound_sb16, t_sound_sb8]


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
        except Skip as e:
            r.skipped = str(e)
        except Exception as e:
            r.check('ran to the end', False, repr(e))
        with lock:
            results.append(r)
            if r.skipped:
                print(f"SKIP {r.name}: {r.skipped}")
                return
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
    skipped = sum(1 for r in results if r.skipped)
    bad = sum(not r.ok for r in results if not r.skipped)
    print(f'qemu: {len(results) - bad - skipped} passed, {bad} failed, {skipped} skipped (host busy)')
    sys.exit(1 if bad else 3 if skipped else 0)


if __name__ == '__main__':
    main()
