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

# drivewait_test.bin: the menu's wait for the drive, with the tray opened and closed (see drivewait_test.c).
drivewait_test.bin: drivewait_test.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

drivewait_test.elf: obj/crt0.o obj/sysid.o obj/drivewait_test.o obj/cdboot.o obj/hal.o obj/string.o ldscript
	$(CC) -nostartfiles -T ldscript $(filter %.o,$^) -lgcc -o $@

obj/%.o: ../%.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/%.o: %.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/packstub.o: packstub.S | obj
	$(CC) -c $< -o $@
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

# probe_test<N>.bin: the real-disc hook boot against Mednafen's own CD block (see probe_test.c).
# N: 0 a good job, 1 a wrong file CRC, 2 wrong entry bytes.
probe_test%.bin: probe_test%.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

probe_test%.elf: obj/crt0.o obj/sysid.o obj/probe_test%.o obj/savemem_p.o obj/packstub.o obj/cdboot.o obj/hal.o obj/string.o ldscript.probe
	$(CC) -nostartfiles -T ldscript.probe $(filter %.o,$^) -lgcc -o $@

PROBE_FLAGS = -DBOOT_PROBE -DPROBE_ADDR=0x22410000 -DPROBE_STUB_ADDR=0x02400000
obj/probe_test%.o: probe_test.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) $(PROBE_FLAGS) -DPROBE_BAD=$*
obj/savemem_p.o: ../savemem.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DSAVEMEM_NO_MCU $(PROBE_FLAGS)

.PRECIOUS: probe_test%.elf obj/probe_test%.o

clean:
	rm -rf obj cdboot_test.elf cdboot_test.bin drivewait_test.elf drivewait_test.bin bupsd_test.elf bupsd_test.bin bupsd_boot.elf bupsd_boot.bin probe_test?.elf probe_test?.bin

# bupboot.bin / bupboot_hook.bin: console memory filled, then the BIOS boot or savemem.c's (see bupboot.c).
bupboot.bin: bupboot.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

bupboot_hook.bin: bupboot_hook.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

bupboot.elf: obj/crt0.o obj/sysid.o obj/bupboot0.o obj/savemem_t.o obj/cdboot.o obj/hal.o obj/string.o ldscript.bupsd_boot
	$(CC) -nostartfiles -T ldscript.bupsd_boot $(filter %.o,$^) -lgcc -o $@

bupboot_hook.elf: obj/crt0.o obj/sysid.o obj/bupboot1.o obj/savemem_t.o obj/cdboot.o obj/hal.o obj/string.o ldscript.bupsd_boot
	$(CC) -nostartfiles -T ldscript.bupsd_boot $(filter %.o,$^) -lgcc -o $@

obj/bupboot0.o: bupboot.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DHOOK=0
obj/bupboot1.o: bupboot.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DHOOK=1
obj/savemem_t.o: ../savemem.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DSAVEMEM_NO_MCU -DMEM_ADDR=0x22810000   # 0x22200000 is the cartridge ROM here

# bupboot_cart.bin: the same with a backup cart image at 0x22a00000, formatted by bupboot.c.
bupboot_cart.bin: bupboot_cart.elf
	$(OBJCOPY) -O binary -j .text -j .rodata $< $@
	dd if=/dev/zero bs=1 count=0 seek=262144 of=$@ 2>/dev/null

bupboot_cart.elf: obj/crt0.o obj/sysid.o obj/bupboot2.o obj/savemem_c.o obj/cdboot.o obj/hal.o obj/string.o ldscript.bupsd_boot
	$(CC) -nostartfiles -T ldscript.bupsd_boot $(filter %.o,$^) -lgcc -o $@

obj/bupboot2.o: bupboot.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DHOOK=1 -DTEST_CART=0x22a00000
obj/savemem_c.o: ../savemem.c ../main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS) -DSAVEMEM_NO_MCU -DMEM_ADDR=0x22810000 -DSAVEMEM_TEST_CART=0x22a00000
