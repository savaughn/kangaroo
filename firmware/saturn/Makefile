# Custom SAROO menu -> ssfirm.bin (/SAROO/ssfirm.bin on the SD card).
# Needs the sh-elf GCC 3.4.3 toolchain from ../../toolchain.

TOOLCHAIN ?= ../../toolchain/sh-elf/bin
VERSION   ?= 0.5
CC      = $(TOOLCHAIN)/sh-elf-gcc
AS      = $(TOOLCHAIN)/sh-elf-as
OBJCOPY = $(TOOLCHAIN)/sh-elf-objcopy

CFLAGS  = -Wall -m2 -Os -fomit-frame-pointer -std=c99 \
	-DKANGAROO_VERSION=\"$(VERSION)\" $(EXTRA_CFLAGS)
LDFLAGS = -nostartfiles -T ldscript
LIBS    = -lgcc

# make probe: ssfirm_probe.bin, a test build of ../REAL_DISC_PACKS.md, beside the normal one.
O    ?= obj
FIRM ?= ssfirm

OBJ = $(O)/crt0.o $(O)/menu.o $(O)/sysid.o $(O)/conio.o $(O)/hal.o \
	$(O)/string.o $(O)/printk.o $(O)/version.o $(O)/cdboot.o $(O)/savemem.o

all: $(FIRM).bin

probe:
	$(MAKE) O=obj_probe FIRM=ssfirm_probe EXTRA_CFLAGS=-DBOOT_PROBE

$(O):
	mkdir -p $(O)

$(FIRM).elf: $(O) $(OBJ) ldscript
	$(CC) $(LDFLAGS) $(OBJ) $(LIBS) -o $@

# 128 KB of code and data, then the CJK font that conio.c reads at 0x02020000.
$(FIRM).bin: $(FIRM).elf font_cjk.bin
	$(OBJCOPY) -O binary $< $(FIRM).tmp
	cat $(FIRM).tmp font_cjk.bin > $@
	rm -f $(FIRM).tmp
	@ls -l $@

$(O)/%.o: %.c main.h
	$(CC) -c $< -o $@ $(CFLAGS)

$(O)/conio.o: button_icons.h mascot.h

# A new VERSION rebuilds every object, since each one bakes it in.
$(OBJ): Makefile

$(O)/%.o: %.S
	$(CC) -c $< -o $@

clean:
	rm -rf obj obj_probe ssfirm.elf ssfirm.bin ssfirm_probe.elf ssfirm_probe.bin

.PHONY: all clean probe
