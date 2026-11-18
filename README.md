# RETRO OS

An educational operating system for 32-bit x86 PCs that looks and feels like
the **Atari XL/XE** computers that filled Polish homes in the late 80s and
90s: the blue screen, `READY`, a full-screen editor where you move the cursor
anywhere and press RETURN on any line, `POKE 710,0` turning the screen black,
`SOUND 0,121,10,8` playing middle C.

It boots on a real PC or in QEMU, and is written in C plus a little
assembly (about 2,600 lines including the tools and simulator, plus a font file).

![boot screen](docs/boot.png)
![a few commands](docs/demo.png)
![colour registers](docs/colors.png)

---

## Design

RETRO OS runs in 32-bit protected mode with flat memory. The BIOS is used
only by the 512-byte boot sector; after that the kernel programs the
hardware itself (interrupt controller, timer, keyboard controller, VGA) and
imitates the *behaviour* of the Atari OS on top of it.

---

## Quick start

Everything builds with the stock Linux toolchain (gcc, binutils, make,
python3). No cross compiler and no nasm are needed: the assembly is GNU `as`
in Intel syntax.

```sh
make            # -> build/os.img (bootable 1 MiB disk image)
make run        # boot it in QEMU
make run-sound  # ... with PC-speaker sound (key click, SOUND)
make test       # 23 automatic tests in the host simulator
make shots      # render screenshots into build/ without QEMU
```

QEMU is not installed yet on this machine:

```sh
sudo apt update && sudo apt install qemu-system-x86
```

On Windows, you can instead install QEMU for Windows and boot the same image:
`qemu-system-i386 -drive format=raw,file=\\wsl.localhost\<distro>\home\<you>\retro-os\build\os.img`

On a real PC: write `build/os.img` to a USB stick (`dd`) and boot it in
legacy BIOS/CSM mode.

---

## Using it

### Keys

| PC key | Atari meaning |
|---|---|
| arrows | move the cursor anywhere (it wraps around the edges) |
| Enter | RETURN: run the line **under the cursor** (go back up, edit an old command, press Enter) |
| Backspace | delete left |
| Delete / Insert | delete / insert a character (shifts the whole logical line) |
| Shift+Delete / Shift+Insert | delete / insert a whole line |
| Home | CLEAR screen |
| Caps Lock | CAPS on/off. The Atari starts in caps, and so does RETRO OS |
| F1 | the Atari "inverse" key: typed characters appear in inverse video |
| Ctrl+A ... Ctrl+Z, Ctrl+, Ctrl+. Ctrl+; | ATASCII graphics characters (box lines, ♥ ♦ ♠ ♣ ...) |
| Esc | the next control key is *shown* instead of done (e.g. Esc then ↑ prints an arrow) |

A logical line can span up to 3 screen rows (120 characters), like on the Atari.

### Commands

Abbreviations work the Atari way: `?` = PRINT, `PR.`, `SE.`, `SO.`, `GR.`
... (the *first* keyword in table order that starts with those letters).
Several statements can share a line with `:`. Lowercase is accepted.

| command | example |
|---|---|
| `PRINT` / `?` | `? "HELLO";6*7, $9C40, CHR$(125)` (`,` jumps to the next 10-column stop, `;` joins) |
| `POKE a,v` / `DPOKE a,v` | `POKE 710,0` |
| `SETCOLOR reg,hue,lum` | `SETCOLOR 2,0,0` black background, `SE.2,12,4` green |
| `SOUND voice,pitch,dist,vol` | `SOUND 0,121,10,8` = middle C. `END` or volume 0 stops it |
| `GRAPHICS 0` | clear the screen (other modes: `ERROR- 146` for now) |
| `CLS`, `REM`, `END`, `COLD` (reboot), `HELP` | |

Functions: `PEEK DPEEK FRE ABS ASC RAND`. Operators: `+ - * / ^ = <> < > <= >= NOT AND OR`.
Numbers are 32-bit integers (Atari BASIC used floating point, so `7/2` gives 3 here, not 3.5).

Errors look like Atari BASIC. A syntax error repeats your line with the
offending spot in inverse video (`ERROR-  PRNT 1`); other errors print a number: `ERROR-  11`
(division by zero), `ERROR-  3` (value out of range), `ERROR-  146` (not implemented).
As on the Atari, a line is fully syntax-checked *before* any of it runs.

### The Atari memory map

`PEEK`/`POKE` work on a 64 KiB *virtual* Atari memory, separate from the
kernel's real memory. The addresses below behave like on a real XL/XE, so
tricks from *Bajtek* or *Tajemnice Atari* work:

| address | name | what it does |
|---|---|---|
| 18-20 | RTCLOK | jiffy clock, +1 every 1/50 s (PAL) - `? PEEK(20)` |
| 77 | ATRACT | attract mode: after ~11 min without a key the colours start cycling (saves the CRT) |
| 82 / 83 | LMARGN / RMARGN | margins. Default 2 and 39; `POKE 82,0` uses all 40 columns |
| 84 / 85 | ROWCRS / COLCRS | cursor position, POKE-able |
| 88-89 | SAVMSC | address of screen memory (40000) |
| 694 | INVFLG | 128 = inverse typing (what F1 toggles) |
| 702 | SHFLOK | 64 = CAPS, 0 = lower case |
| 708-712 | COLOR0-4 | colour shadow registers: 709 text luminance, 710 background, 712 border |
| 731 | NOCLIK | 1 = no key click |
| 752 | CRSINH | 1 = hide the cursor |
| 40000-40959 | screen | 40×24 bytes in Atari *internal* code - `POKE 40000,33` puts an `A` top-left |

---

## How it works

### Boot, step by step (`boot/boot.S`)

```
BIOS loads sector 0 to 0x7C00, 16-bit real mode
 ├─ int 10h  AX=0013h   VGA mode 13h: 320x200, 256 colours
 ├─ int 15h  AX=E801h   how much RAM? -> saved at 0x500 (bootinfo)
 ├─ int 13h  AH=42h     read the kernel (LBA 1..N) to 0x10000
 ├─ port 0x92           enable the A20 line
 ├─ lgdt, CR0.PE=1      protected mode, flat 4 GiB code/data segments
 └─ jmp 0x10000         kernel/entry.S: clear .bss, call kmain()
```

Physical memory layout:

```
0x00000  real-mode interrupt table + BIOS data
0x00500  bootinfo (memory size from the BIOS)
0x07C00  boot sector
0x10000  kernel: .text .rodata .data .bss (incl. the 64 KiB virtual Atari memory)
0x90000  kernel stack (grows down)
0xA0000  VGA framebuffer, 320x200 bytes, one byte per pixel
```

### Screen: ANTIC mode 2 on a VGA card

40 columns × 24 rows of 8×8 characters = 320×192 pixels, which fits the VGA's
320×200 with a 4-pixel border top and bottom. Text is drawn with pixel
values 128-130, and the VGA palette (DAC) entries 128-130 play the part of
the Atari's colour registers. So `POKE 710,x` recolours the whole screen
with three port writes and no redraw, the same way GTIA works. Palette
entries 0-127 already hold the full 128-colour Atari palette for future
graphics modes.

### Source tour - what each file teaches

| file | concept |
|---|---|
| `boot/boot.S` | the boot process, BIOS services, real → protected mode, the GDT |
| `kernel/entry.S`, `kernel/linker.ld` | how C gets started without an OS: stack, .bss, linker scripts |
| `kernel/idt.c`, `kernel/isr.S` | interrupts and exceptions, the IDT, remapping the 8259 PIC |
| `kernel/timer.c` | the 8254 PIT: 1000 Hz ticks and a 50 Hz "vertical blank" |
| `kernel/keyboard.c` | PS/2 scan codes → ATASCII, modifier keys, keyboard LEDs |
| `kernel/video.c` | VGA mode 13h, the DAC palette, drawing a bitmap font |
| `kernel/editor.c` | the Atari screen editor: cursor, logical lines, control codes |
| `kernel/shell.c` | a recursive-descent parser: the seed of a BASIC interpreter |
| `kernel/memmap.c` | the virtual Atari memory map, attract mode |
| `kernel/sound.c` | PC speaker via PIT channel 2, POKEY pitch → Hz |
| `font/atascii.txt` | the font as editable ASCII art. Draw your own; `make` converts it |
| `tools/mkpalette.py` | how the 16 hues × 8 luminances Atari palette is built |
| `host/sim.c` | testing kernel code on the host: fake framebuffer, scripted keys |

### Testing without QEMU

The screen editor, shell, font and palette code don't touch hardware
directly, so they also compile as a normal Linux program (`host/sim.c`
supplies a fake framebuffer, fake VGA ports and a scripted keyboard):

```sh
build/sim 'SETCOLOR 2,0,0{RET}? 2+2{RET}' shot.png   # -> shot.png + shot.txt
build/sim @host/demo.txt shot.png
```

`host/test.sh` uses the text dump to check results. Add a line there for
every new command.

### Debugging with gdb

```sh
make debug                        # QEMU starts paused, waiting for gdb
gdb build/kernel.elf -ex 'target remote :1234' -ex 'break kmain' -ex continue
```

A CPU exception paints the screen red and shows the exception name and EIP.
Look up the address with `addr2line -e build/kernel.elf 0x<EIP>`.

---

## Roadmap: suggested next milestones

Each milestone teaches one new OS topic:

1. **Atari BASIC programs**: variables, `10 PRINT "HI"`, `LIST`, `RUN`,
   `GOTO`, `FOR/NEXT`, `IF`. Needs a memory allocator (`kmalloc`), which is
   your first heap.
2. **Editor polish**: BREAK key (Pause), the warning bell near 120 characters,
   F2-F4 as START/SELECT/OPTION (CONSOL at 53279).
3. **Graphics modes**: `GRAPHICS 3/5/7/8` with `PLOT`, `DRAWTO`, `COLOR`,
   `POSITION`, `LOCATE`, and the 4-line text window at the bottom. Covers
   framebuffer graphics and line drawing.
4. **A disk**: ATA PIO driver, then read real **Atari `.ATR` disk images**
   with the DOS 2 file system (VTOC at sector 360, directory 361-368).
   `DIR`, `LOAD "D:GAME.BAS"`, and a `DOS` command with the DOS 2.5 menu.
5. **CIO, the Atari device layer**: IOCB channels #0-#7 and devices `E: K: S: D: P:`.
   `OPEN #1,4,0,"D:FILE"` is a driver interface, the Atari version of Unix's VFS.
6. **Real sound**: a Sound Blaster 16 driver (`-device sb16` in QEMU) with a
   4-voice POKEY-style mixer, so `SOUND` gets all 4 voices and distortion.
7. **User programs**: ring 3, paging, system calls, loading programs from disk.

## Further reading

- OSDev wiki: <https://wiki.osdev.org> - *Bare Bones*, *Interrupts*, *8259 PIC*, *PIT*, *PS/2 Keyboard*, *VGA Hardware*
- *Mapping the Atari* (Ian Chadwick): every memory location of the Atari OS - <https://www.atariarchives.org/mapping/>
- *De Re Atari*: how ANTIC, GTIA and POKEY work - <https://www.atariarchives.org/dere/>
- Atariki, the Polish Atari wiki: <https://atariki.krap.pl>
- Altirra Hardware Reference Manual (Avery Lee): the most precise Atari hardware description

## Credits

- Letters, digits and punctuation in `font/atascii.txt` come from
  [font8x8](https://github.com/dhepper/font8x8) by Daniel Hepper (public
  domain). The ATASCII graphics characters were drawn for this project.
- No Atari ROM code or data is used. The palette is an approximation
  generated by `tools/mkpalette.py`. Atari is a trademark of its owners; this
  is an unaffiliated hobby project.
