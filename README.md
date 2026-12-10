# RETRO OS

An operating system for ordinary 32-bit PCs that behaves like an
**Atari 65XE**, the computer half of Poland had on the desk in the late 80s
and 90s. Switch it on and you get the blue screen, `READY`, and Atari BASIC
built in. The full-screen editor, the GRAPHICS modes, `POKE 710,0`, `SOUND`,
the RAM cassette and the Self Test all behave like the original.

It is written in C plus a little assembly and boots on a real PC (legacy
BIOS) or in QEMU. No Atari ROM code is used: the OS and BASIC are a new
implementation of their *behaviour*.

![READY](docs/boot.png)
![a BASIC session](docs/demo.png)
![GRAPHICS 7](docs/graphics.png)
![Self Test](docs/selftest.png)

---

## Quick start

Everything builds with the stock Linux toolchain (gcc, binutils, make,
python3). No cross compiler and no nasm are needed.

```sh
make            # -> build/os.img, a bootable 1 MiB disk image
make run        # boot it in QEMU
make run-sound  # ... with a Sound Blaster (make run-sound AUDIO=alsa etc.)
make test       # every check that runs on the host: CPU, chips, BASIC, disks, tapes, the menu, sound
make shots      # screenshots of demo sessions, no QEMU needed
```

`make run` needs QEMU:

```sh
sudo apt update && sudo apt install qemu-system-x86
```

To run it on a real PC, write `build/os.img` to a USB stick with `dd` and
boot in legacy BIOS (CSM) mode.

---

## It behaves like a 65XE

**Power on.** The blue screen with a black border appears, an empty line,
then `READY`. `? FRE(0)` answers **37902**, the number every 800XL/65XE
owner remembers, because BASIC's tables sit in memory exactly where Atari
BASIC puts them. The screen is at 40000 and the display list at 39968.

**Atari BASIC (revision C behaviour).**
- Every statement: `PRINT ? INPUT LET IF..THEN FOR..NEXT..STEP GOTO GOSUB
  RETURN ON..GOTO/GOSUB POP TRAP END STOP CONT RUN NEW CLR LIST ENTER LOAD
  SAVE CSAVE CLOAD DIM COM REM DATA READ RESTORE POKE DEG RAD GRAPHICS
  COLOR PLOT DRAWTO POSITION LOCATE SETCOLOR SOUND OPEN CLOSE GET PUT
  STATUS XIO NOTE POINT LPRINT BYE DOS`.
- Functions: `ABS ADR ASC ATN CHR$ CLOG COS EXP FRE INT LEN LOG PADDLE PEEK
  PTRIG RND SGN SIN SQR STICK STR$ STRIG USR VAL`.
- Lines are stored tokenized with Atari's own token values.
- Abbreviations follow Atari's table order (`PR.` = PRINT, `P.` = POINT,
  `GR.` = GRAPHICS), and LIST shows them in full with Atari spacing.
- Keywords must be in capitals. The computer starts in CAPS mode.
- A numbered line with a syntax error is kept as `10 ERROR-   ...` so you can
  fix it; running it gives `ERROR-   17`.
- Messages are the original ones: `ERROR-   11 AT LINE 20`,
  `STOPPED AT LINE 30`, and no `READY` after an error.
- Strings work the Atari way: `DIM A$(20)` first, substrings `A$(2,4)`,
  joining with `A$(LEN(A$)+1)=B$`.
- Typing mistakes create variables that stay until `NEW`, a real Atari BASIC
  quirk.

**Numbers.** The 6-byte BCD floating point format of the Atari math pack,
with the same chopping arithmetic and the same printed form: `? 1/3` shows
`0.3333333333`, `? 10/3` shows `3.33333333`, `? 0.001` shows `1.0E-03`.

**Screen editor.**
- Move the cursor anywhere and press RETURN on any line.
- A line can be up to 3 rows (120 characters) and the bell sounds near the
  end.
- When a line grows, the lines below are pushed down. Scrolling removes the
  whole top logical line.
- Tab stops every 8 columns (Shift+Tab sets one, Ctrl+Tab clears one), and
  inverse video with the Atari key.

**GRAPHICS 0-15** with the real resolutions, colour rules, 4-line text
window (+16 removes it, +32 keeps the screen), `PLOT`/`DRAWTO`, the Atari
fill (`XIO 18`) and `PRINT #6` in the big text modes. Screen memory and the
display list are allocated below RAMTOP like the OS does, so `POKE 106`
tricks and `FRE(0)` per mode work. Redefined character sets work: copy
the ROM font from 57344, change it, `POKE 756`.

**Devices.**
- `E:` screen editor, `S:` screen, `K:` keyboard.
- `C:` is the cassette recorder, with real `.CAS` tape images. `CSAVE` and
  `CLOAD` work with the beep-and-press-a-key prompts; a tape you record is
  kept on the boot disk as `TAPE001.CAS` and so on.
- `P:` has no printer attached, so `LPRINT` gives `ERROR-   138` after the
  timeout.
- `D:` and `D1:`-`D4:` are disks (see *Running Atari programs*). `D1:` with
  no disk image in the drive is the file area of the boot disk, which you
  can read and write; a mounted `.ATR`/`.XFD` image holds a DOS 2.0/2.5 file
  system. A missing file gives `ERROR-   170`, a write protected disk
  `ERROR-   144`.
- `DOS` opens the disk menu, or the Self Test if the disk is empty. `BYE`
  opens the Self Test.

**Self Test.** SELECT chooses a test, START runs it, RESET returns to BASIC
with your program still there.

### Running Atari programs

Put programs in `games/` and run `make`: they become drive `D1:` of the
boot disk. Type `DOS` (or press F12) and pick one to run. Four small
original programs are included, with their sources in `samples/`: `METEORS`
(a shooter), `BUMPERS` (a game for two players: steer with joystick 0, and
joystick 1 on W A S D after Scroll Lock), `LIGHTS` (a scroller with fine
scrolling and display list interrupts) and `TUNE` (three voices of POKEY).

| file | what |
|---|---|
| `.XEX .COM .EXE .OBJ` | binary files |
| `.ATR .XFD` | disk images: boot disks, DOS disks and data disks |
| `.CAR .ROM` | cartridges: 2K to 16K and many bank-switched kinds |
| `.CAS` | cassette tapes (a boot tape starts, others go into the recorder for `CLOAD`) |
| `.BAS .LST` | BASIC programs (SAVEd / LISTed) |

They run on the same machine BASIC runs on, a 6502 with ANTIC, GTIA, POKEY
and PIA: display lists and their interrupts, player/missile graphics and
collisions, fine scrolling, POKEY timers. The program is a medium put into
the machine, which is then switched off and on. With no BASIC (a `.XEX`, or
a `.ATR` started with a plain letter) it boots like on a real 65XE; start an
`.ATR` with SHIFT and a letter and a DOS disk boots to `READY`, where `DOS`
goes to its menu. F5 is RESET, Shift+F5 (or the end of the program) brings
BASIC back with your program still there.

What you save on `D1:` from BASIC (`SAVE "D:NAME.BAS"`, `CSAVE`, files you
write) is written back to the boot disk a second later and survives a
restart. `tools/mkpack.py list build/os.img` shows the files on an image.

`tools/asm6502.py` assembles your own programs. Files in `games/` are not
part of the repository.

### The F12 menu

F12 stops the machine and draws a menu over its picture; the machine goes on
exactly where it stopped when you close it with F12 (Esc goes back a page).
Sound is muted while it is open.

- **Programs and disks**: the files on the boot disk with their kind and
  size; Enter runs one (Shift+Enter starts a DOS disk with BASIC), a letter
  jumps to the next file that starts with it, 1-4 puts a disk image in that
  drive. BASIC programs are typed into BASIC for you.
- **Disk drives** D1:-D4:: put a disk in or take it out, P write protects it,
  B makes a blank formatted disk, S saves a disk into the boot disk.
- **Cassette** and **Cartridge**: put in, take out, rewind.
- **Settings**: PAL or NTSC, volume, joystick 1 on W A S D, swapping the
  joysticks, BASIC on or off (a cold start).
- RESET, cold start, leave the program, close.

### Sound

With a sound card (Intel HD Audio, AC'97, or a Sound Blaster 2.0 or newer;
the first one found is used) POKEY is synthesized in full: four
voices at once, the polynomial-counter distortions, 16-bit joined channels,
the 15 kHz and 1.79 MHz clocks, high-pass filters and volume-only samples.
This works for `SOUND`, `POKE` and 6502 programs. While a program runs,
samples are made scan line by scan line, so changes within a frame are heard.

Without a card the PC speaker plays one voice: the loudest channel, with
noise imitated by wobbling the pitch.

### Keys

| PC | Atari |
|---|---|
| arrows | cursor keys (Ctrl+- = + *), and joystick 0 for `STICK(0)` |
| Right Ctrl or Left Alt | joystick fire button (`STRIG(0)`) |
| numeric keypad 8 4 6 2 and 7 9 1 3 | joystick 0, with the diagonals |
| keypad 0, keypad Enter | joystick 0 fire (keypad Enter is RETURN in BASIC) |
| Scroll Lock | joystick 1 on W A S D, Left Shift fires (the Scroll Lock LED shows it) |
| Enter, Backspace, Tab, Esc | RETURN, DELETE BACK S, TAB, ESC |
| Home | CLEAR |
| Insert / Shift+Insert | insert character / insert line |
| Delete / Shift+Delete | delete character / delete line |
| Caps Lock | CAPS (switches caps on/off, as on the XL/XE) |
| ` or F1 | the Atari key (inverse video) |
| F2 F3 F4 | START SELECT OPTION (`PEEK(53279)`) |
| F5 / Shift+F5 | RESET (program kept) / switch off and on |
| F6 | HELP |
| F7 or Pause | BREAK |
| F9 | pause (again, or RESET, to go on) |
| F10 | run without waiting for the next frame, while held |
| F12 | the menu: programs and disks, drives D1-D4, cassette, cartridge, settings (PAL/NTSC, volume, joysticks, BASIC on/off), RESET, cold start |
| Ctrl+letter, Ctrl+, . ; | graphics characters, as on the Atari |
| Ctrl+1 / Ctrl+2 / Ctrl+3 | stop/start output / bell / end of file |

Keys are mapped by the character they type, so Shift+2 gives `@` even though
the Atari has `@` on Shift+8. `PEEK(764)` returns real Atari key codes.

### Handy addresses (as on the real 65XE)

| address | what |
|---|---|
| 18-20 | jiffy clock, 50 per second (PAL) |
| 77 | attract mode: after ~11 minutes without a key the colours cycle |
| 82 / 83 | left / right margin (`POKE 82,0` for 40 columns) |
| 84 / 85 | cursor row / column |
| 88-89 | screen memory |
| 106 | RAMTOP, top of free memory (pages) |
| 195 / 186-187 | last error number / line, for `TRAP` handlers |
| 201 | PRINT comma tab width |
| 559 | `POKE 559,0` switches the screen off (faster programs) |
| 560-561 | display list |
| 702 | 64 = caps, 0 = lower case |
| 708-712 | colour registers (`SETCOLOR 0-4`) |
| 752 | 1 = hide the cursor |
| 755 / 756 | character mode / character set page (224 = ROM font) |
| 764 | last key code (255 = none) |
| 53279 | START/SELECT/OPTION |
| 53760-53768 | POKEY sound registers |
| 53770 | random number |
| 57344 | the character set |

`X=USR(58487)` is a cold start and `X=USR(58484)` a warm start, the way
magazine listings did it. `USR(address, a, b ...)` runs your machine code,
with the arguments on the stack as Atari BASIC pushes them (the count on
top, then each argument's high and low byte), and the result in `$D4/$D5`.
Hold OPTION while switching on (Shift+F5) and BASIC stays off.

### What is different from a real 65XE

- BASIC itself is not 6502 code: it runs in C inside a trap at the start of
  its ROM. It spends the time a statement would take from a table of costs
  (`kernel/bcost.c`), so timing loops are close to the original but not
  exact.
- Full sound needs a sound card: Intel HD Audio, AC'97 or a Sound Blaster;
  without one, the PC speaker plays one voice.
- There is no real DOS on the boot disk: the `D:` handler is built in. It
  reads and writes DOS 2.0/2.5 disk images, but programs that bring their own
  disk operating system must boot it from an `.ATR`.
- The disks and tape are images in memory, written to the boot disk a
  second after the last change; a PC with no ATA disk (only AHCI or USB)
  keeps nothing across a restart.

---

## How it works

```
BIOS loads sector 0 to 0x7C00 (16-bit real mode)
 └─ boot sector: int 13h 42h loads stage 2 (2 KiB, LBA 1-4) to 0x7E00
     └─ stage 2:
         ├─ int 15h  E801h   memory size              -> bootinfo at 0x500
         ├─ int 13h  42h     load the kernel           -> 0x10000, then the disk pack -> 1 MiB
         ├─ int 10h  4F00h/4F01h/4F02h   VESA: the best mode (see below), or VGA 320x200
         ├─ A20, GDT, CR0.PE  32-bit protected mode
         └─ kernel: interrupts, timer (1000 Hz), keyboard, sound card, then the
            65XE is switched on: the 6502 starts at the reset vector, the OS
            cold start runs and starts BASIC like a cartridge
```

The disk is: sector 0 the boot sector, 4 sectors of stage 2, the kernel, the
disk pack. Stage 2 tells the kernel where the pack is (`bootinfo.pack_lba`).

Stage 2 asks the video card for every mode and takes the one in which the
picture fits the most times over (at most 3x), with a linear frame buffer
and 8, 15, 16, 24 or 32 bits a pixel; of equals it prefers 8 bits (the
Atari palette goes through the VGA palette, no conversion) and then the
smaller screen. `BOOT_BPP=16 make` (and `BOOT_SCALE=2`) force a depth or limit
the size, for cards that misbehave. Without VESA it uses VGA mode 13h. Direct
colour has no palette: the picture is converted as it is written.

There is one machine, and BASIC runs on it as well as the programs from the
disk. The Atari's 64 KiB RAM is an array in the kernel (`vmem`); programs see
it, the BASIC and OS ROM and the hardware registers at the real addresses,
and `PEEK` and `POKE` go through the same bus as the 6502. ANTIC and GTIA
draw the picture, 2x or 3x on the screen with the border colour around it,
like a TV picture; BASIC's `GRAPHICS` only builds a display list and screen
memory, and the vertical blank (in the OS ROM, run by the 6502) copies the
colour and display list shadow registers to the chips.
docs/DESIGN.md has the details.

| file | what it is |
|---|---|
| `boot/boot.S`, `stage2.S` | boot sector, and the loader it starts: BIOS calls, kernel and pack, VESA mode, protected mode |
| `kernel/atari.h`, `memmap.c` | the 65XE memory map and the RAM |
| `kernel/display.c` | GRAPHICS 0-15: display lists and screen memory |
| `kernel/editor.c` | E:, the screen editor |
| `kernel/screen.c` | S:, PLOT/DRAWTO/fill/LOCATE |
| `kernel/keyboard.c` | PC keys -> Atari key codes, K: |
| `kernel/cio.c` | CIO calls from C, and the handlers E: S: K: P: C: |
| `kernel/sound.c` | POKEY registers: sends them to the synthesizer or the PC speaker |
| `kernel/pokeysnd.c` | POKEY sound synthesis |
| `kernel/audio.c` `hda.c` `ac97.c` `sb.c` `pci.c` | sound cards: Intel HD Audio, AC'97, Sound Blaster (and the PCI bus) |
| `kernel/blk.h` `ata.c` | the boot disk through ATA, written only where allowed |
| `kernel/cpu6502.c` `machine.c` `antic.c` `gtia.c` `pokey.c` `pia.c` | the 6502 machine: CPU, bus, ANTIC, GTIA, POKEY, PIA |
| `kernel/xos.c` | the OS ROM: reset, CIO, SIO, interrupts, booting |
| `kernel/sio.c` `dos.c` `tape.c` `cart.c` | disk drives, the D: device, the cassette recorder, cartridges |
| `kernel/pack.c` `filekind.c` `diskmenu.c` | the files on the boot disk (drive D1:), what kind each is, the `DOS` menu |
| `kernel/menu.c` | the F12 menu |
| `kernel/fp.c` | the BCD floating point package |
| `kernel/bparse.c` `blist.c` `bexpr.c` `bexec.c` `bmem.c` `bcost.c` | Atari BASIC, and what its statements cost in time |
| `kernel/selftest.c` | the Self Test |
| `kernel/kmain.c` `idt.c` `isr.S` `timer.c` `kjmp.S` | power on, PC interrupts, timer, setjmp |
| `font/atascii.txt` | the character set as editable ASCII art |
| `tools/asm6502.py`, `mkpack.py`, `mkimage.sh`, `qemu_shot.py` | assembler, disk pack and disk image builders, QEMU screenshots |
| `tools/qemu_matrix.py` | tests of the real kernel on QEMU's PC hardware: cards, disks, video modes, keys |
| `host/sim.c`, `host/*.sh` | run and test everything on Linux, without QEMU |

### Testing without QEMU

```sh
build/sim '10 ? "HI"{RET}RUN{RET}' shot.png     # -> shot.png + shot.txt
build/sim @host/demo.txt shot.png
```

The simulator types a script of keys (`{RET}`, `{BREAK}`, `{RESET}`,
`{START}`, `{WAIT 50}`, ...) into the real OS and BASIC code. `host/test.sh`
checks the text on the screen afterwards; `host/mtest.sh` does the same for
6502 programs, and `host/utest.sh` for BASIC programs that use the hardware
(`USR`, players, display lists and interrupts, handlers in `HATABS`),
`host/dtest.sh` for the disk drives and `D:`, `host/ctest.sh` for the cassette,
`host/menutest.sh` for the F12 menu and `host/sampletest.sh` for the sample
programs. With `RETRO_WAV=out.wav` set, the simulator records the
sound, and `host/stest.sh` measures its pitch. `host/sndtest.c` checks the
synthesizer alone.

`tools/qemu_shot.py` boots the real kernel in QEMU, types keys and takes
screenshots; `QEMU_WAV=out.wav` records its Sound Blaster.

`make qemu-test` (`tools/qemu_matrix.py`) tests what only the real kernel
can show: timing, every sound card (the recording is checked for pitch, gaps
and silence), the disk driver on three kinds of disk, each colour depth, the
keypad and second joystick, pause, speed-up, a panic, too little memory.

`make cputest` runs Klaus Dormann's 6502 functional test, which you need to
download first (see the Makefile).

### Debugging

```sh
make debug                        # QEMU starts paused, waiting for gdb
gdb build/kernel.elf -ex 'target remote :1234' -ex 'break kmain' -ex continue
```

---

## Credits

- The character set in `font/atascii.txt` is the AltirraOS font by Avery
  Lee, used under its permissive licence; the notice is kept in the file.
  `tools/rom2font.py` can use the font from your own Atari ROM dump instead.
- The AltirraOS and Altirra BASIC sources (same permissive licence) were a
  reference for exact behaviour: message texts, token values, number
  formatting, editor rules. The code here is a new implementation in C.
- Atari, 65XE and the Atari logo are trademarks of their owners. This is
  an unaffiliated hobby project.

## Licence

RETRO OS is released under the MIT licence (see `LICENSE`). The character
set in `font/atascii.txt` keeps its own notice, given in that file.
