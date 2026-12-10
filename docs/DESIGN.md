# How the machine works

RETRO OS is one thing: a simulated Atari 65XE. A 6502, ANTIC, GTIA, POKEY
and PIA run cycle by cycle, 1 773 447 cycles a second, 312 scan lines of
114 cycles per frame. Everything the user sees, BASIC included, is drawn by
ANTIC and GTIA from the 64 KiB of Atari memory (`vmem`).

There is one machine and nothing else: BASIC runs on it as well as every
program from the disk. `machine_main()` switches it on and steps the CPU for
ever. The operating system and BASIC are not 6502 code. Their entry points in
"ROM" ($C000-$FFFF, $A000-$BFFF) are tiny stubs holding a trap opcode
(`$02 nn`), and the work is done in C. While C code runs, machine time goes
on: interrupts are taken, display lists are followed, sound plays.

## Modules

| file | what | talks to the rest through |
|---|---|---|
| `cpu6502.c` | 6502C, one bus access per cycle | `cpu_read`/`cpu_write`, `cpu_irq`, `cpu_nmi` |
| `antic.c` | display list, DMA, NMI, WSYNC, scrolling | `antic_cycle()` once per cycle |
| `gtia.c` | colours, players/missiles, priority, collisions, CONSOL | line buffer -> `video_machine_line()` |
| `pokey.c` | timers, IRQ, keyboard, paddles, random, serial port | events, `sound_poke()` |
| `pokeysnd.c` | sound samples from POKEY register writes | `pokeysnd_render()` |
| `pia.c` | joysticks, banking (PORTB), SIO control lines | `sio_line_*()` |
| `sio.c` | disk drives D1:-D4: (ATR/XFD images) and the serial bus | `pokey_serial_in()`, `sio_command_frame()`, `sio_byte_out()` |
| `dos.c` | the D: device: DOS 2.0/2.5 files on a mounted disk, or the pack on D1: | CIO's device table, `disk_read/write` |
| `pack.c`, `blk.h` | the pack of files on the boot disk, saved back lazily | `blk_write()`, `pack_service()` |
| `tape.c` | the cassette recorder: .CAS tapes, C:, the bit stream | `pokey_serial_in()`, `EV_TAPE` |
| `cart.c` | cartridges, one table of types | `cart_read/write/control` |
| `filekind.c` | what kind of program a file is | `file_kind()` |
| `machine.c` | bus, memory banking, time, frames | |
| `xos.c` | the OS: reset, interrupts, CIO, SIO, booting | trap opcodes |
| `bparse/bexec/bexpr/blist/bmem.c`, `fp.c` | Atari BASIC and the math pack | CIO, `bus_read()`, `machine_spend()` |
| `editor.c`, `screen.c`, `keyboard.c`, `cio.c` | the handlers E: S: K: P: C: and CIO calls from C | CIO's device tables |
| `display.c`, `memmap.c` | GRAPHICS modes (display list, screen memory); the RAM | |
| `menu.c` | the F12 menu | `kbd_menu_key()`, `video_machine_line()` |

## Time

`mach_clock` counts machine cycles since power-on and wraps; compare with
`(int32_t)(a - b)`. `mach_schedule(ev, when, fn)` calls `fn` at the start
of cycle `when`, before that cycle's bus access. A chip never polls.

The CPU drives the clock. Each of its bus accesses first calls
`machine_cycle()`, which advances the beam one cycle, lets ANTIC do its DMA
and runs due events, and repeats while the cycle is not the CPU's:

    read:   do machine_cycle(); while (ANTIC took it || RDY is low);
    write:  do machine_cycle(); while (ANTIC took it);

So an instruction that makes the right accesses in the right order
(including the 6502's dummy reads and writes) has the right timing, and
every register write lands on the right cycle.

### WSYNC

A write in cycle N lets the CPU have cycle N+1 and pulls RDY low from N+2
until cycle 105. Modelled as a two-stage pipeline, so that a write in cycle
104 waits for the next line, and the two writes of `INC WSYNC` behave as on
the real machine.

### Interrupts

The 6502 looks at its interrupt lines before the last cycle of each
instruction. ANTIC pulls NMI in cycle 8; NMIST changes in cycle 7. A taken
branch that does not cross a page, CLI/SEI/PLP, and an NMI overtaking an
IRQ or BRK have their special cases.

## ANTIC

Each cycle of a line, in order of priority:

| cycle | |
|---|---|
| 0 | missile DMA |
| 1 | display list instruction |
| 2-5 | player DMA |
| 6, 7 | LMS or jump address |
| 25, 29 ... 57 | memory refresh (moved to the next free cycle if taken) |
| playfield | driven by the DMA clock |

The DMA clock is the chip's own mechanism: a ring of 2, 4 or 8 bits (by
mode), with taps at +0 (character names), +2 (bitmap data) and +3 (character
data). A bit is injected at the playfield's start position and removed at
its stop position. Nothing else decides when the playfield is fetched, so
the odd cases (DMACTL or HSCROL changed in mid-line, the mode 8/9 scrolling
bug) come out right by themselves. Fetches after cycle 105 do not stop the
CPU: they read whatever is on the bus.

A bitmap byte fetched in cycle F appears at colour clock 2(F+4), character
data at 2(F+3); HSCROL bit 0 delays the picture by one colour clock. Colour
clock numbers are the HPOS numbers: the normal playfield is 48-207.

## GTIA

ANTIC writes the playfield of a line into an array with one entry per
colour clock. GTIA draws lazily: before a register write takes effect, the
line is drawn up to the beam. Players and missiles are shift registers
started when the beam reaches HPOS, so moving or resizing them in mid-line
works. Priority uses the enable equations of the chip (bad PRIOR settings
OR colours together).

The finished picture is 384 x 240 hi-res pixels (colour clocks 32-223,
lines 8-247), in Atari colours.

## The OS and C code

`cpu_trap(n)` is reached by the opcode `$02 nn`, in ROM or in a copy of the
ROM in RAM. C code called that way may:

* return at once: the stub's RTS follows;
* put the PC somewhere else (`JMP`-like: interrupt dispatch, booting);
* for a K: or E: read with no key yet, set the PC back to the trap, so the
  program's interrupts keep running and it is tried again;
* take its time: `machine_spend(n)` lets n CPU cycles pass with the CPU
  parked in ROM, interrupts included; `machine_call(addr)` runs a 6502
  subroutine to its RTS (USR(), handlers in HATABS, DOS).

## Power on, RESET and the OS

`machine_main()` clears the RAM, builds the ROM images (`xos_power_on()`),
resets the chips and the CPU. The CPU starts at the address in $FFFC, a trap,
and the OS takes over like the XL/XE one does:

* warm or cold is decided by the power-up bytes PUPBT1-3 (and COLDST, which
  is set until a start is done). A cold start clears the RAM, sets RAMSIZ and
  BASICF (BASIC is off if OPTION is held down or the medium says so), then
  both initialise the OS variables, the device table in HATABS, the IOCBs
  (E: on #0, which opens GRAPHICS 0), PORTB and the interrupt enables;
* then the boot sequence: a cartridge's init, a boot disk, a binary file, and
  at last the cartridge's start address. BASIC is a cartridge: its ROM at
  $A000 under PORTB bit 1 has the trap at its start and the vectors at
  $BFFA ($A000), $BFFC (0), $BFFD (4) and $BFFE (an RTS), so the same code
  starts it;
* BASIC's C code runs inside that trap, on the C stack of the main loop. A
  `JMP $A000` from deeper in (a USR routine, an interrupt) leaves all the
  nested C code first (`machine_rerun()`), so the C stack does not grow.

RESET (F5) and switching off and on (Shift+F5) are looked at once a frame and
leave all C code by `longjmp` to the main loop, from wherever it is. RESET
resets the chips and the CPU; the OS starts warm and BASIC keeps its program.
Off and on clears the RAM first. A medium (a program from the disk menu) is
put in with `machine_run()`: BASIC's RAM is saved, the machine is switched
off and on, the OS boots the medium; when the program goes back to DOS or
Shift+F5 is pressed, the RAM is put back and the OS starts warm.

## CIO, from C too

The IOCBs are in memory at $0340 and CIO is the OS ROM's: `cio_open()`,
`cio_get()`, `cio_put()`... fill an IOCB like a program, put 16 * n in X and
call CIOV with `machine_call()`; the status is Y. The handlers E: S: K: P: C:
are C behind the device tables (so are D: and the 6502 handlers programs add
to HATABS, which CIO calls like any other). A K: or E: read with no key
sets the PC back on the handler's trap after letting some cycles pass, so
the interrupts go on, and the handler is tried again: that is the only way
of waiting for a key.

## Disks, tapes, cartridges

**The SIO bus.** `sio.c` answers in two ways that run the same drive
commands. SIOV (`sio_command_frame()`) is the whole transaction at once. A
program that drives POKEY itself gets the real protocol: the command line
(PIA CB2, `sio_line_command()`), a 5-byte frame arriving through
`sio_byte_out()`, then ACK or NAK, an optional data frame each way, a
complete or error byte, scheduled with `mach_schedule(EV_SIO ...)` and sent
with `pokey_serial_in()` at 19200 baud (as fast as the command was sent, for a
high speed command) with the pauses of a real drive. Without a mounted
image D1: is the pack: it answers status commands and has no sectors.

**D:** is one handler (`dos.c`) behind the device table. On a mounted image
it is a DOS 2 file system (sector 360 VTOC, 361-368 directory, files as
chains with 125 data bytes and a 3-byte link); the VTOC is written at every
change so a disk is consistent between two calls. On D1: without an image it
is the pack. A file written to the pack is made in memory and put in the
pack when it is closed.

**The pack** (layout in `pack.h`) lives in RAM at 1 MiB and is written back
to the boot disk through `blk.h`, only inside its own LBA range, a second
after the last change, 64 sectors a frame: first the sectors of new file
data (always into space no valid table uses), then the other of two
CRC-checked tables with generation + 1. Space freed is not reused before the
disk has the table that frees it. `host/packtest.c` cuts the power after
every sector of a two-round job and checks the pack is the old or the new one.

**Tapes.** `tape.c` keeps a tape as a .CAS file: records with the silence
before each. The C: device and SIOV device $60 take whole records at once;
START at power on boots the first record; with the motor on, POKEY gets the
bytes of the records as 600 baud frames in real time.

## The F12 menu

F12 is noticed by the PS/2 interrupt (`kbd_take_menu()`), and `frame_end()`
in machine.c calls `menu_run()`. The menu is modal and runs inside the frame
loop, so the machine stands still: no cycle passes while it is open. It reads
its keys from a ring of its own in keyboard.c (`kbd_menu_key()`); the program
sees none of them, and what was held when it opened counts as released.

It is a 40 x 25 grid of characters in the middle of the picture, the part
every screen shows. After every key `compose()` makes the grid from scratch
from the current page, and `draw()` renders the rows that changed over a
dimmed copy of what the picture showed (`video_machine_save()`), line by line
through `video_machine_line()`, so any colour depth and screen size work.
Closing it writes the saved picture back. While it is open the sound is
muted (`audio_set_paused()`); the volume is a setting of audio.c.

Actions that start something else (a program, RESET, a cold start) leave the
menu first, then jump through the machine's usual `machine_run()` /
`machine_reset()`. In the host simulator the keys come from the script (`{F12}`,
`{UP}`, `{RET}`, letters ...) and the text dump is the menu's own grid, so
nothing waits for a person.

## Pictures and PEEK/POKE

ANTIC and GTIA draw everything. `GRAPHICS` (the S: handler, `display.c`)
only builds a display list and screen memory below RAMTOP and sets the OS
variables; the vertical blank copies the shadow registers (colours,
SDMCTL, SDLSTL, CHBAS, GPRIOR ...) to the chips. `PEEK` and `POKE` are
`bus_read()` and `bus_write()`: ROM, the hardware registers and the
cartridge behave as they do for the 6502. The vertical blank, the timers,
key repeat, attract mode, the joysticks, BREAK and the other interrupts are
the OS ROM's 6502 code with traps for the work.

## BASIC on the machine

After every statement BASIC spends machine time with `machine_spend()`
(`statement_cycles()` in bexec.c says how many; one flat figure for now).
`USR(addr, a, b ...)` is `machine_call_with()`: the arguments are pushed as
Atari BASIC does, the count on top and then each argument's high and low
byte, first to last, above the return address; the result is in FR0
($D4/$D5). Machine code that never returns is left by RESET.
