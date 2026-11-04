# Custom SAROO menu -> ssfirm.bin (/SAROO/ssfirm.bin on the SD card).
# Needs the sh-elf GCC 3.4.3 toolchain from ../../toolchain.

TOOLCHAIN ?= ../../toolchain/sh-elf/bin
VERSION   ?= 0.2
CC      = $(TOOLCHAIN)/sh-elf-gcc
AS      = $(TOOLCHAIN)/sh-elf-as
OBJCOPY = $(TOOLCHAIN)/sh-elf-objcopy

CFLAGS  = -Wall -m2 -Os -fomit-frame-pointer -std=c99 \
	-DKANGAROO_VERSION=\"$(VERSION)\"
LDFLAGS = -nostartfiles -T ldscript
LIBS    = -lgcc

OBJ = obj/crt0.o obj/menu.o obj/sysid.o obj/conio.o obj/hal.o \
	obj/string.o obj/printk.o obj/version.o obj/cdboot.o obj/savemem.o

all: ssfirm.bin

obj:
	mkdir -p obj

ssfirm.elf: obj $(OBJ) ldscript
	$(CC) $(LDFLAGS) $(OBJ) $(LIBS) -o $@

# 128 KB of code and data, then the CJK font that conio.c reads at 0x02020000.
ssfirm.bin: ssfirm.elf font_cjk.bin
	$(OBJCOPY) -O binary $< tmp.bin
	cat tmp.bin font_cjk.bin > $@
	rm -f tmp.bin
	@ls -l $@

obj/%.o: %.c main.h
	$(CC) -c $< -o $@ $(CFLAGS)

obj/conio.o: button_icons.h mascot.h

# A new VERSION rebuilds every object, since each one bakes it in.
$(OBJ): Makefile

obj/%.o: %.S
	$(CC) -c $< -o $@

clean:
	rm -rf obj ssfirm.elf ssfirm.bin

.PHONY: all clean
