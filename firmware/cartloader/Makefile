# The Kangaroo cart loader: program, IP.BIN and the disc image. See README.md.
#   make                        loader.bin and ip.bin
#   make disc PACKS=PACKS.BIN   build/Cart Loader.iso + .cue with those packs
TOOLCHAIN ?= $(abspath ../../toolchain/sh-elf/bin)
CC      = $(TOOLCHAIN)/sh-elf-gcc
OBJCOPY = $(TOOLCHAIN)/sh-elf-objcopy
SAT     = ../saturn
CFLAGS  = -Wall -m2 -Os -fomit-frame-pointer -std=gnu99 -I$(SAT) -ffunction-sections -fdata-sections
LDFLAGS = -nostartfiles -Wl,--gc-sections

SHARED  = cdboot hal printk string savemem
MINE    = nocart loader
PACKS  ?= PACKS.BIN

all: loader.bin ip.bin

obj/%.o: $(SAT)/%.c $(SAT)/main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/%.o: %.c cartloader.h ui.h $(SAT)/main.h | obj
	$(CC) -c $< -o $@ $(CFLAGS)
obj/crt0.o: crt0.S | obj
	$(CC) -c $< -o $@
obj build:
	mkdir -p $@

OBJ = obj/crt0.o $(addprefix obj/,$(addsuffix .o,$(MINE) $(SHARED)))

loader.elf: $(OBJ) ldscript
	$(CC) $(LDFLAGS) -T ldscript $(OBJ) -lgcc -o $@ -Wl,-Map,loader.map
loader.bin: loader.elf
	@end=$$($(TOOLCHAIN)/sh-elf-nm $< | awk '$$3=="__bss_end"{print $$1}'); \
	 if [ $$((0x$$end)) -gt $$((0x027f0000)) ]; then echo "cart part ends at $$end, past the stack"; exit 1; fi
	$(OBJCOPY) -O binary -j .low -j .cart $< $@

ip.o: ipbin.S $(wildcard $(SAT)/sega/*.bin)
	$(CC) -c ipbin.S -o $@
ip.bin: ip.o ldscript.ip
	$(CC) -nostartfiles -nostdlib -T ldscript.ip ip.o -o ip.elf
	$(OBJCOPY) -O binary ip.elf $@

disc: loader.bin ip.bin mkimage.py | build
	python3 mkimage.py --program loader.bin --ip ip.bin --packs $(PACKS) --out build

clean:
	rm -rf obj build *.elf *.bin *.map ip.o
.PHONY: all clean disc
