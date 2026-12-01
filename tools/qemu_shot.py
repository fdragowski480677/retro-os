#!/usr/bin/env python3
"""qemu_shot.py - boot RETRO OS in QEMU without a window, type keys, save
screenshots. For testing the real kernel (VESA, PS/2 keyboard, timer,
boot loader) the way host/sim.c tests the rest.

    tools/qemu_shot.py build/os.img out 'wait 3' 'type DOS' 'key ret' \\
                       'wait 2' 'shot menu' 'type a' 'wait 4' 'shot game'

Steps:  wait SECONDS | type TEXT | key NAME[-NAME] (QEMU names: ret, f5,
        shift-f5, left, ctrl_r ...) | hold NAME SECONDS | shot NAME
Screenshots go to OUT-NAME.png. With $QEMU_WAV set, a Sound Blaster is
added and what it plays is recorded to that file.
"""
import os, socket, struct, subprocess, sys, tempfile, time, zlib

KEYMAP = {' ': 'spc', '\n': 'ret', ',': 'comma', '.': 'dot', '/': 'slash', '-': 'minus',
          '=': 'equal', ';': 'semicolon', "'": 'apostrophe', '"': 'shift-apostrophe',
          ':': 'shift-semicolon', '$': 'shift-4', '(': 'shift-9', ')': 'shift-0',
          '+': 'shift-equal', '*': 'shift-8', '?': 'shift-slash', '!': 'shift-1',
          '#': 'shift-3', '<': 'shift-comma', '>': 'shift-dot'}


def png_from_ppm(ppm, out):
    parts = ppm.split(maxsplit=4)
    w, h = int(parts[1]), int(parts[2])
    data = parts[4]
    raw = b''.join(b'\0' + data[y * w * 3:(y + 1) * w * 3] for y in range(h))
    def chunk(t, d):
        return struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xFFFFFFFF)
    with open(out, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', w, h, 8, 2, 0, 0, 0))
                + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    img, out, steps = sys.argv[1], sys.argv[2], sys.argv[3:]
    tmp = tempfile.mkdtemp(prefix='retro-qemu-')
    mon = os.path.join(tmp, 'mon')
    sound = []
    if os.environ.get('QEMU_WAV'):
        sound = ['-audiodev', f"wav,id=s,path={os.environ['QEMU_WAV']}", '-device', 'sb16,audiodev=s']
    qemu = subprocess.Popen(['qemu-system-i386', '-drive', f'format=raw,file={img}',
                             '-display', 'none', '-monitor', f'unix:{mon},server,nowait',
                             '-no-reboot', '-m', '64'] + sound,
                            stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
    for _ in range(100):
        if os.path.exists(mon):
            break
        time.sleep(0.05)
    s = socket.socket(socket.AF_UNIX)
    s.connect(mon)
    s.settimeout(0.3)

    def cmd(c):
        s.sendall((c + '\n').encode())
        time.sleep(0.05)
        try:
            while s.recv(65536):
                pass
        except socket.timeout:
            pass

    cmd('')
    try:
        for step in steps:
            verb, _, arg = step.partition(' ')
            if verb == 'wait':
                time.sleep(float(arg))
            elif verb == 'type':
                for ch in arg:
                    k = KEYMAP.get(ch)
                    if not k:
                        k = ('shift-' + ch.lower()) if ch.isupper() else ch
                    cmd(f'sendkey {k} 60')
                    time.sleep(0.06)
            elif verb == 'key':
                cmd(f'sendkey {arg} 80')
                time.sleep(0.1)
            elif verb == 'hold':
                name, secs = arg.split()
                cmd(f'sendkey {name} {int(float(secs) * 1000)}')
                time.sleep(float(secs) + 0.1)
            elif verb == 'shot':
                ppm = os.path.join(tmp, 'shot.ppm')
                cmd(f'screendump {ppm}')
                time.sleep(0.3)
                with open(ppm, 'rb') as f:
                    png_from_ppm(f.read(), f'{out}-{arg}.png')
                print(f'qemu_shot: wrote {out}-{arg}.png')
            else:
                sys.exit(f'qemu_shot: unknown step {step}')
    finally:
        cmd('quit')
        try:
            qemu.wait(5)
        except subprocess.TimeoutExpired:
            qemu.kill()


if __name__ == '__main__':
    main()
