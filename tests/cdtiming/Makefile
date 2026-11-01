# CD-block timing test for SAROO. Output: cdtiming.bin, for /SAROO/BIN/.

PREFIX  ?= ../../toolchain/sh-elf/bin/sh-elf-
CC      = $(PREFIX)gcc
OBJCOPY = $(PREFIX)objcopy
OBJDUMP = $(PREFIX)objdump

SAROO_SRC = ../../SAROO/Firm_Saturn
# SAROO image to compare against: first name containing KEY (any case).
KEY     ?= CDTEST
CFLAGS  = -m2 -O2 -Wall -fomit-frame-pointer -ffreestanding -I$(SAROO_SRC) \
	  -DDISC_KEY='"$(KEY)"'
LDFLAGS = -nostdlib -nostartfiles -T ldscript

OBJ = crt0.o main.o cdb.o console.o timer.o util.o

all: cdtiming.bin

cdtiming.elf: $(OBJ) ldscript
	$(CC) $(LDFLAGS) $(OBJ) -lgcc -o $@

cdtiming.bin: cdtiming.elf
	$(OBJCOPY) -O binary $< $@
	$(OBJDUMP) -d $< > cdtiming.lst

%.o: %.c hw.h util.h cdb.h
	$(CC) $(CFLAGS) -c $< -o $@

%.o: %.S
	$(CC) -m2 -c $< -o $@

clean:
	rm -f *.o cdtiming.elf cdtiming.bin cdtiming.lst

.PHONY: all clean
