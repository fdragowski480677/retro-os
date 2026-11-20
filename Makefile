# RETRO OS - build with the normal Linux gcc/binutils (no cross compiler needed).
#
#   make            build build/os.img (a bootable 1 MiB hard-disk image)
#   make run        boot it in QEMU
#   make run-sound  ... with the PC speaker routed to your sound card
#   make debug      QEMU waits for gdb on :1234 (see README)
#   make sim        build the host simulator (no QEMU needed)
#   make shots      render screenshots of a few demo sessions into build/
#   make test       floating point tests + BASIC session tests in the simulator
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
KERNEL_S   := kernel/entry.S kernel/isr.S kernel/kjmp.S
GEN_C      := $(BUILD)/gen/font.c $(BUILD)/gen/palette.c
KERNEL_OBJ := $(patsubst kernel/%.S,$(BUILD)/kernel/%.o,$(KERNEL_S)) \
              $(patsubst kernel/%.c,$(BUILD)/kernel/%.o,$(KERNEL_C)) \
              $(patsubst $(BUILD)/gen/%.c,$(BUILD)/kernel/gen_%.o,$(GEN_C))

# The simulator runs everything except the code that talks to real hardware.
SIM_SRC := host/sim.c $(filter-out kernel/kmain.c kernel/idt.c kernel/timer.c,$(KERNEL_C)) $(GEN_C)

.PHONY: all run run-sound debug sim sim-asan shots test fptest clean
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

sim: $(BUILD)/sim

sim-asan: $(BUILD)/sim-asan

fptest: $(BUILD)/fptest
	$(BUILD)/fptest

shots: $(BUILD)/sim
	$(BUILD)/sim '' $(BUILD)/shot-boot.png
	$(BUILD)/sim @host/demo.txt $(BUILD)/shot-demo.png
	$(BUILD)/sim @host/graphics.txt $(BUILD)/shot-graphics.png

test: $(BUILD)/sim $(BUILD)/fptest
	$(BUILD)/fptest
	sh host/test.sh $(BUILD)/sim

clean:
	rm -rf $(BUILD)

-include $(wildcard $(BUILD)/kernel/*.d)
