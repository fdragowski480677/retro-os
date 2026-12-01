# How the machine works

RETRO OS is one thing: a simulated Atari 65XE. A 6502, ANTIC, GTIA, POKEY
and PIA run cycle by cycle, 1 773 447 cycles a second, 312 scan lines of
114 cycles per frame. Everything the user sees, BASIC included, is drawn by
ANTIC and GTIA from the 64 KiB of Atari memory (`vmem`).

The operating system and BASIC are not 6502 code. Their entry points in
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
| `sio.c` | disk drives D1:-D4: and the serial bus | `pokey_serial_in()`, `sio_command_frame()` |
| `cart.c` | cartridges | `cart_read/write/control` |
| `machine.c` | bus, memory banking, time, frames | |
| `xos.c` | the OS: interrupts, CIO, SIO, booting, RESET | trap opcodes |
| `bparse/bexec/bexpr/blist/bmem.c`, `fp.c` | Atari BASIC and the math pack | CIO, `machine_spend()` |
| `editor.c`, `screen.c`, `keyboard.c`, `cio.c` | E: S: K: and friends | |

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

BASIC runs inside its trap at $A000 for ever. Each statement spends about
the time a real 65XE needs. RESET and cold start leave everything with a
longjmp to the top.
