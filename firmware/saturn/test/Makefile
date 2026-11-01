# Test cartridge for cdboot.c, run in Mednafen as an Action Replay 4M Plus
# ROM: ../../../emu/mednafen/ssrun --backend stock --cart ar4mp --cart-rom cdboot_test.bin
TOOLCHAIN ?= $(abspath ../../../toolchain/sh-elf/bin)
CC      = $(TOOLCHAIN)/sh-elf-gcc
OBJCOPY = $(TOOLCHAIN)/sh-elf-objcopy
CFLAGS  = -Wall -m2 -Os -fomit-frame-pointer -std=c99

OBJ = obj/crt0.o obj/sysid.o obj/cdboot_test.o obj/cdboot.o obj/hal.o obj/string.o

cdboot_test.bin: cdboot_test.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

cdboot_test.elf: $(OBJ) ldscript
	$(CC) -nostartfiles -T ldscript $(OBJ) -lgcc -o $@

obj/%.o: ../%.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/%.o: %.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/%.o: ../%.S | obj
	cd .. && $(CC) -c $*.S -o test/$@
obj:
	mkdir -p obj

clean:
	rm -rf obj cdboot_test.elf cdboot_test.bin
