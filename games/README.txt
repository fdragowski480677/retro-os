Put Atari program files here:

  binary files   .XEX .COM .EXE .OBJ
  disk images    .ATR .XFD (boot disks and data disks)
  cartridges     .CAR (many bank-switched kinds) and raw .ROM of 2K to 16K
  tapes          .CAS
  BASIC          .BAS (saved with SAVE) and .LST (saved with LIST)

"make" copies them onto the RETRO OS boot disk as drive D1:. In BASIC,
type DOS to see them and press a letter to run one. A digit 1-4 before the
letter puts a disk image in that drive instead (BASIC's D2: and so on then
use it); 0 empties the drives. A tape that is not a boot tape goes into the
cassette recorder: CLOAD loads from it. While a program runs, F5 is RESET
and Shift+F5 switches the computer off (back to BASIC).

What you save on D1: from BASIC (SAVE "D:NAME.BAS", OPEN #1,8,0,"D:...",
CSAVE, which makes TAPE001.CAS and so on) is written to the boot disk a
second later, and stays there: when "make" builds the disk again it carries
those files over into the new one. The pack has at least 2 MiB of room.

tools/mkpack.py list build/os.img shows the files on a disk image,
tools/mkpack.py extract build/os.img DIR gets them out.

Files in this folder are not part of the repository (see .gitignore).
