# The SAROO MCU firmware's CD block, built for the host -> libsaroo_fw.a
#
# The sources come straight from ../../../firmware/mcu; hostify.py copies them
# into $(GEN) with the FPGA registers and fixed addresses rewritten.

FW      := $(abspath ../../../firmware/mcu)
BUILD   ?= ../build/saroo
GEN     := $(BUILD)/gen
FW_SRC  := cdb.c drive.c disc.c audio.c trans.c

CC      ?= cc
CFLAGS  := -O2 -g -std=gnu99 -Wall -Wno-unused-function -Wno-unused-variable \
	-Wno-unused-but-set-variable -Wno-pointer-to-int-cast -Wno-int-to-pointer-cast -Wno-constant-conversion \
	-I. -I$(FW)/fatfs -DFW_H_PATH='"$(FW)/fw.h"' -DSAROO_HOST

GENS := $(addprefix $(GEN)/,$(FW_SRC))
FWOBJS := $(addprefix $(BUILD)/,$(FW_SRC:.c=.o))
OBJS := $(FWOBJS) $(BUILD)/host.o

all: $(BUILD)/libsaroo_fw.a

# Static pattern rules, so make keeps the generated files.
$(GENS): $(GEN)/%.c: $(FW)/%.c hostify.py | $(GEN)
	python3 hostify.py $(FW) $(GEN) $*.c

$(FWOBJS): $(BUILD)/%.o: $(GEN)/%.c $(FW)/fw.h fw_host.h main.h
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/host.o: host.c host.h $(FW)/fw.h fw_host.h main.h | $(GEN)
	$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/libsaroo_fw.a: $(OBJS)
	rm -f $@
	ar rcs $@ $^

$(GEN):
	mkdir -p $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
