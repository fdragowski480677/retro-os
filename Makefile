# RETRO OS - build with the normal Linux gcc/binutils (no cross compiler needed).
#
#   make            build build/os.img (a bootable hard-disk image), with the
#                   program files from games/ and samples/ as disk D1:
#   make run        boot it in QEMU
#   make run-sound  ... with a Sound Blaster (AUDIO=alsa, sdl... picks the driver)
#   make debug      QEMU waits for gdb on :1234 (see README)
#   make sim        build the host simulator (no QEMU needed)
#   make shots      render screenshots of a few demo sessions into build/
#   make test       floating point, BASIC, 6502 machine, BASIC on the hardware and sound tests
#   make qemu-test  the real kernel on QEMU's PC hardware (tools/qemu_matrix.py)
#   make cputest    the 6502 functional test (needs build/ext/6502_functional_test.bin)
#   make clean

CC      := gcc
LD      := ld
OBJCOPY := objcopy
PYTHON  := python3
QEMU    := qemu-system-i386
AUDIO   := pa

BUILD := build

CFLAGS := -m32 -std=gnu11 -O2 -g -Wall -Wextra \
          -ffreestanding -fno-builtin -fno-pie -fno-pic -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fcf-protection=none \
          -mgeneral-regs-only -Iboot -Ikernel -MMD -MP
ASFLAGS := -m32 -Iboot -Ikernel -MMD -MP

KERNEL_C   := $(wildcard kernel/*.c)
KERNEL_S   := kernel/entry.S kernel/isr.S kernel/kjmp.S
GEN_C      := $(BUILD)/gen/font.c $(BUILD)/gen/palette.c
KERNEL_OBJ := $(patsubst kernel/%.S,$(BUILD)/kernel/%.o,$(KERNEL_S)) \
              $(patsubst kernel/%.c,$(BUILD)/kernel/%.o,$(KERNEL_C)) \
              $(patsubst $(BUILD)/gen/%.c,$(BUILD)/kernel/gen_%.o,$(GEN_C))

# The simulator runs everything except the code that talks to real hardware.
HW_C    := kernel/kmain.c kernel/idt.c kernel/timer.c kernel/pci.c kernel/audio.c \
           kernel/hda.c kernel/ac97.c kernel/sb.c kernel/ata.c
SIM_SRC := host/sim.c $(filter-out $(HW_C),$(KERNEL_C)) $(GEN_C)

.PHONY: all run run-sound debug sim sim-asan shots test qemu-test fptest cputest clean
all: $(BUILD)/os.img

# ---- generated sources ----------------------------------------------------
$(BUILD)/gen/font.c: font/atascii.txt tools/font2c.py
	@mkdir -p $(@D)
	$(PYTHON) tools/font2c.py $< $@

$(BUILD)/gen/palette.c: tools/mkpalette.py
	@mkdir -p $(@D)
	$(PYTHON) tools/mkpalette.py $@

# ---- kernel ---------------------------------------------------------------
# fp.c is the only file allowed to use the FPU (for SIN, LOG, ...).
$(BUILD)/kernel/fp.o: CFLAGS := $(filter-out -mgeneral-regs-only,$(CFLAGS)) -mfpmath=387 -mno-sse

$(BUILD)/kernel/%.o: kernel/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel/%.o: kernel/%.S
	@mkdir -p $(@D)
	$(CC) $(ASFLAGS) -c $< -o $@

$(BUILD)/kernel/gen_%.o: $(BUILD)/gen/%.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/kernel.elf: $(KERNEL_OBJ) kernel/linker.ld
	$(LD) -m elf_i386 -nostdlib --no-warn-rwx-segments -T kernel/linker.ld -o $@ $(KERNEL_OBJ)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@

# A kernel that only tests the disk driver, for tools/qemu_matrix.py
BLKTEST_OBJ := $(addprefix $(BUILD)/kernel/,entry.o lib.o libgcc64.o pci.o ata.o blk.o video.o \
                                            gen_font.o gen_palette.o) $(BUILD)/kernel/blktest.o

$(BUILD)/kernel/blktest.o: host/blktest.c $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/blktest.elf: $(BLKTEST_OBJ) kernel/linker.ld
	$(LD) -m elf_i386 -nostdlib --no-warn-rwx-segments -T kernel/linker.ld -o $@ $(BLKTEST_OBJ)

$(BUILD)/blktest.bin: $(BUILD)/blktest.elf
	$(OBJCOPY) -O binary $< $@

# ---- sample programs (assembled with tools/asm6502.py) and the disk pack ---
SAMPLE_SRC  := $(wildcard samples/*.asm)
SAMPLE_BINS := $(patsubst samples/%.asm,$(BUILD)/samples/%.xex,$(SAMPLE_SRC))
GAME_FILES  := $(filter-out games/README.txt,$(wildcard games/*))

$(BUILD)/samples/%.xex: samples/%.asm tools/asm6502.py
	@mkdir -p $(@D)
	$(PYTHON) tools/asm6502.py $< -o $@

$(BUILD)/games.pak: tools/mkpack.py $(SAMPLE_BINS) $(GAME_FILES)
	$(PYTHON) tools/mkpack.py -o $@ $(SAMPLE_BINS) $(GAME_FILES)

# ---- disk image: boot sector, kernel (whole sectors), disk pack ------------
# Files saved on D1: while the system ran are kept in the image: they are
# carried over into the pack of the new one (tools/mkpack.py --carry).
$(BUILD)/os.img: tools/mkimage.sh tools/mkpack.py boot/boot.S boot/stage2.S boot/bootinfo.h $(BUILD)/kernel.bin $(BUILD)/games.pak
	$(PYTHON) tools/mkpack.py -o $(BUILD)/final.pak --repack $(BUILD)/games.pak --carry $@
	sh tools/mkimage.sh $(BUILD)/kernel.bin $(BUILD)/final.pak $@

# ---- running --------------------------------------------------------------
run: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$<

run-sound: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$< \
	        -audiodev $(AUDIO),id=snd0 -machine pcspk-audiodev=snd0 -device sb16,audiodev=snd0

debug: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$< -s -S

# ---- host tools -----------------------------------------------------------
$(BUILD)/sim: $(SIM_SRC) $(wildcard kernel/*.h) host/sim.c
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -DHOST_SIM -Iboot -Ikernel -o $@ $(SIM_SRC)

# the simulator with AddressSanitizer + UBSan: catches memory bugs in the
# OS and BASIC code (make sim-asan && sh host/test.sh build/sim-asan)
$(BUILD)/sim-asan: $(SIM_SRC) $(wildcard kernel/*.h) host/sim.c
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Iboot -Ikernel -o $@ $(SIM_SRC)

$(BUILD)/fptest: host/fptest.c kernel/fp.c kernel/fp.h
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -Ikernel -o $@ host/fptest.c kernel/fp.c

$(BUILD)/cputest: host/cputest.c kernel/cpu6502.c kernel/cpu6502.h
	@mkdir -p $(@D)
	gcc -std=gnu11 -O2 -g -Wall -Wextra -DCPU_TEST -Ikernel -o $@ host/cputest.c kernel/cpu6502.c

$(BUILD)/cyctest: host/cyctest.c kernel/cpu6502.c kernel/cpu6502.h
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DCPU_TEST -Ikernel -o $@ host/cyctest.c kernel/cpu6502.c

# the machine without its OS: host/coretest.c is the OS here
$(BUILD)/coretest: host/coretest.c $(SIM_SRC) $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Iboot -Ikernel -o $@ host/coretest.c $(filter-out host/sim.c kernel/xos.c,$(SIM_SRC))

# Klaus Dormann's 6502 functional test (GPL, not part of RETRO OS): put
# 6502_functional_test.bin from github.com/Klaus2m5/6502_65C02_functional_tests
# (bin_files/) into build/ext/ first.
cputest: $(BUILD)/cputest
	$(BUILD)/cputest $(BUILD)/ext/6502_functional_test.bin 400 3469

sim: $(BUILD)/sim

sim-asan: $(BUILD)/sim-asan

fptest: $(BUILD)/fptest
	$(BUILD)/fptest

shots: $(BUILD)/sim
	$(BUILD)/sim '' $(BUILD)/shot-boot.png
	$(BUILD)/sim @host/demo.txt $(BUILD)/shot-demo.png
	$(BUILD)/sim @host/graphics.txt $(BUILD)/shot-graphics.png

$(BUILD)/sndtest: host/sndtest.c kernel/pokeysnd.c kernel/pokeytim.c kernel/sound.c $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -o $@ host/sndtest.c kernel/pokeytim.c kernel/sound.c -lm

$(BUILD)/pokeytest: host/pokeytest.c kernel/pokey.c kernel/pokeytim.c $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -o $@ host/pokeytest.c kernel/pokeytim.c

$(BUILD)/siotest: host/siotest.c kernel/sio.c $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -o $@ host/siotest.c kernel/lib.c

$(BUILD)/packtest: host/packtest.c kernel/pack.c $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -Iboot -o $@ host/packtest.c kernel/lib.c

$(BUILD)/carttest: host/carttest.c kernel/cart.c kernel/cart.h
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -o $@ host/carttest.c kernel/cart.c kernel/lib.c

$(BUILD)/kindtest: host/kindtest.c kernel/filekind.c kernel/cart.c kernel/filekind.h
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
	    -DHOST_SIM -Ikernel -o $@ host/kindtest.c kernel/filekind.c kernel/cart.c kernel/lib.c

test: $(BUILD)/kindtest $(BUILD)/carttest $(BUILD)/packtest $(BUILD)/sim $(BUILD)/fptest $(BUILD)/sndtest $(BUILD)/pokeytest $(BUILD)/siotest $(BUILD)/cyctest $(BUILD)/coretest
	$(BUILD)/cyctest
	$(BUILD)/coretest
	$(BUILD)/pokeytest
	$(BUILD)/siotest
	$(BUILD)/carttest
	$(BUILD)/kindtest
	sh host/ptest.sh $(BUILD)
	$(BUILD)/sndtest
	$(BUILD)/fptest
	sh host/test.sh $(BUILD)/sim
	sh host/mtest.sh $(BUILD)/sim
	sh host/utest.sh $(BUILD)/sim
	sh host/dtest.sh $(BUILD)/sim
	sh host/ctest.sh $(BUILD)/sim
	sh host/stest.sh $(BUILD)/sim
	sh host/menutest.sh $(BUILD)/sim
	sh host/sampletest.sh $(BUILD)/sim

qemu-test: $(BUILD)/os.img
	$(PYTHON) tools/qemu_matrix.py

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/kernel/*.d)
