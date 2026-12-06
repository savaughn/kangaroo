# Custom SAROO MCU firmware -> build/mcuapp.bin (/SAROO/mcuapp.bin on the SD card).
#
# Start-up, vector table, linker script and RTX come from ../../mcu-gcc;
# SD, UART and printk drivers from SAROO's Firm_MCU.

GCCPORT := ../../mcu-gcc
SAROO   := ../../SAROO/Firm_MCU
DEPS    := $(GCCPORT)/deps
BUILD   ?= build
VERSION ?= 0.7

CROSS   = arm-none-eabi-
CC      = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
SIZE    = $(CROSS)size

RTX = $(DEPS)/CMSIS_5/CMSIS/RTOS2/RTX

FW_SRC = main.c cdb.c drive.c disc.c audio.c trans.c fwupdate.c backup.c savemem.c bootdiag.c \
	fatfs/ff.c fatfs/ffunicode.c fatfs/diskio.c

DRV_SRC = $(SAROO)/Main/printk.c $(SAROO)/Main/uart4.c $(SAROO)/Main/sdio_h7.c \
	$(SAROO)/Main/spi1_fpga.c \
	$(SAROO)/Main/version.c $(SAROO)/Startup/system_init.c \
	$(SAROO)/RTE/CMSIS/RTX_Config.c

RTX_SRC = $(wildcard $(RTX)/Source/rtx_*.c) \
	$(DEPS)/CMSIS_5/CMSIS/RTOS2/Source/os_systick.c
ASM_SRC = $(RTX)/Source/GCC/irq_cm4f.S
PORT_SRC = $(GCCPORT)/startup.c $(GCCPORT)/vectors.c $(GCCPORT)/fault.S

ALL_SRC = $(FW_SRC) $(DRV_SRC) $(RTX_SRC) $(ASM_SRC) $(PORT_SRC)

ARCH = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard

INCLUDES = -I. -Ifatfs \
	-I$(SAROO)/inc -I$(SAROO)/RTE/_App -I$(SAROO)/RTE/CMSIS \
	-I$(DEPS)/CMSIS_5/CMSIS/Core/Include \
	-I$(DEPS)/CMSIS_5/CMSIS/RTOS2/Include \
	-I$(RTX)/Include -I$(RTX)/Source \
	-I$(DEPS)/cmsis_device_h7/Include

CFLAGS = $(ARCH) -Os -std=gnu99 -g -ffunction-sections -fdata-sections \
	-fno-strict-aliasing -fno-builtin-malloc -Wall -DSTM32H750xx \
	-flto \
	-DKANGAROO_VERSION=\"$(VERSION)\" \
	$(INCLUDES) $(EXTRA_CFLAGS)
LDFLAGS = $(ARCH) -flto -nostartfiles --specs=nano.specs -Wl,--gc-sections \
	-T $(GCCPORT)/app.ld -Wl,-Map,$(BUILD)/mcuapp.map

objname = $(BUILD)/$(subst /,_,$(subst ../,,$(basename $(1)))).o
OBJS = $(foreach f,$(ALL_SRC),$(call objname,$(f)))

all: $(BUILD)/mcuapp.bin

define compile_rule
$(call objname,$(1)): $(1) fw.h Makefile | $(BUILD)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
endef
$(foreach f,$(ALL_SRC),$(eval $(call compile_rule,$(f))))

$(BUILD):
	mkdir -p $@

$(BUILD)/mcuapp.elf: $(OBJS) $(GCCPORT)/app.ld
	$(CC) $(LDFLAGS) $(OBJS) -o $@
	$(SIZE) $@

$(BUILD)/mcuapp.bin: $(BUILD)/mcuapp.elf
	$(OBJCOPY) -O binary $< $@
	@ls -l $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
