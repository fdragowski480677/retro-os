# RETRO OS - build with the normal Linux gcc/binutils (no cross compiler needed).
#
#   make            build build/os.img (a bootable 1 MiB hard-disk image)
#   make run        boot it in QEMU
#   make run-sound  ... with the PC speaker routed to your sound card
#   make debug      QEMU waits for gdb on :1234 (see README)
#   make sim        build the host simulator (no QEMU needed)
#   make shots      render screenshots of a few demo sessions into build/
#   make test       type test commands into the simulator and check the output
#   make clean

CC      := gcc
LD      := ld
OBJCOPY := objcopy
PYTHON  := python3
QEMU    := qemu-system-i386

BUILD := build

CFLAGS := -m32 -std=gnu11 -O2 -g -Wall -Wextra \
          -ffreestanding -fno-builtin -fno-pie -fno-pic -fno-stack-protector \
          -fno-asynchronous-unwind-tables -fcf-protection=none \
          -mgeneral-regs-only -Iboot -Ikernel -MMD -MP
ASFLAGS := -m32 -Iboot -Ikernel -MMD -MP

KERNEL_C   := $(wildcard kernel/*.c)
KERNEL_S   := kernel/entry.S kernel/isr.S
GEN_C      := $(BUILD)/gen/font.c $(BUILD)/gen/palette.c
KERNEL_OBJ := $(patsubst kernel/%.S,$(BUILD)/kernel/%.o,$(KERNEL_S)) \
              $(patsubst kernel/%.c,$(BUILD)/kernel/%.o,$(KERNEL_C)) \
              $(patsubst $(BUILD)/gen/%.c,$(BUILD)/kernel/gen_%.o,$(GEN_C))

# Kernel sources that also run in the host simulator (no hardware access).
SIM_SRC := host/sim.c kernel/video.c kernel/editor.c kernel/shell.c \
           kernel/memmap.c kernel/sound.c kernel/lib.c $(GEN_C)

.PHONY: all run run-sound debug sim shots test clean
all: $(BUILD)/os.img

# ---- generated sources ----------------------------------------------------
$(BUILD)/gen/font.c: font/atascii.txt tools/font2c.py
	@mkdir -p $(@D)
	$(PYTHON) tools/font2c.py $< $@

$(BUILD)/gen/palette.c: tools/mkpalette.py
	@mkdir -p $(@D)
	$(PYTHON) tools/mkpalette.py $@

# ---- kernel ---------------------------------------------------------------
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

# ---- boot sector: told how many 512-byte sectors the kernel needs ---------
$(BUILD)/boot.bin: boot/boot.S boot/bootinfo.h $(BUILD)/kernel.bin
	@sectors=$$(( ($$(stat -c %s $(BUILD)/kernel.bin) + 511) / 512 )); \
	echo "  kernel: $$sectors sectors"; \
	$(CC) -m32 -Iboot -DKERNEL_SECTORS=$$sectors -c boot/boot.S -o $(BUILD)/boot.o
	$(LD) -m elf_i386 -Ttext 0x7C00 --oformat binary -e start -o $@ $(BUILD)/boot.o
	@test $$(stat -c %s $@) -eq 512 || { echo "boot.bin is not 512 bytes"; exit 1; }

# ---- disk image: sector 0 = boot sector, sectors 1.. = kernel -------------
$(BUILD)/os.img: $(BUILD)/boot.bin $(BUILD)/kernel.bin
	cat $^ > $@
	truncate -s 1M $@

# ---- running --------------------------------------------------------------
run: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$<

run-sound: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$< \
	        -audiodev pa,id=snd0 -machine pcspk-audiodev=snd0

debug: $(BUILD)/os.img
	$(QEMU) -drive format=raw,file=$< -s -S

# ---- host simulator --------------------------------------------------------
$(BUILD)/sim: $(SIM_SRC) $(wildcard kernel/*.h)
	@mkdir -p $(@D)
	gcc -std=gnu11 -O1 -g -Wall -Wextra -DHOST_SIM -Iboot -Ikernel -o $@ $(SIM_SRC)

sim: $(BUILD)/sim

shots: $(BUILD)/sim
	$(BUILD)/sim '' $(BUILD)/shot-boot.png
	$(BUILD)/sim @host/demo.txt $(BUILD)/shot-demo.png
	$(BUILD)/sim @host/colors.txt $(BUILD)/shot-colors.png

test: $(BUILD)/sim
	sh host/test.sh $(BUILD)/sim

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/kernel/*.d)
