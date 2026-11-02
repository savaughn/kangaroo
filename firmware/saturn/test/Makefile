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

# bupsd_test.bin: the backup-library hook (../bupsd.c) against a card image in low WRAM:
# ../../../emu/mednafen/ssrun --backend stock --cart ar4mp --cart-rom bupsd_test.bin
# (see emu/bupsd_redirect.py). The card is at 0x20200000, not the cart's SDRAM.
BUPSD_OBJ = obj/crt0.o obj/sysid.o obj/bupsd_test.o obj/bupsd_t.o obj/string.o

bupsd_test.bin: bupsd_test.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

bupsd_test.elf: $(BUPSD_OBJ) ldscript.bupsd
	$(CC) -nostartfiles -T ldscript.bupsd $(BUPSD_OBJ) -lgcc -o $@

obj/bupsd_t.o: ../bupsd.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DBUPSD_BASE=0x20200000

# bupsd_boot.bin: the same hook on the real boot path, card in the SAROO RAM window (backend saroo).
BOOT_OBJ = obj/crt0.o obj/sysid.o obj/bupsd_boot.o obj/bupsd_w.o obj/cdboot.o obj/hal.o obj/string.o

bupsd_boot.bin: bupsd_boot.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

bupsd_boot.elf: $(BOOT_OBJ) ldscript.bupsd_boot
	$(CC) -nostartfiles -T ldscript.bupsd_boot $(BOOT_OBJ) -lgcc -o $@

obj/bupsd_w.o: ../bupsd.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DBUPSD_BASE=0x22800000

clean:
	rm -rf obj cdboot_test.elf cdboot_test.bin bupsd_test.elf bupsd_test.bin bupsd_boot.elf bupsd_boot.bin
