# GCC build of SAROO's STM32H750 MCU app (Keil target "App").
# Output: build/mcuapp.bin, loaded from /SAROO/mcuapp.bin by the flash
# bootloader into ITCM on every boot.
#
#   make                      # builds ../SAROO/Firm_MCU
#   make SRC=/path/Firm_MCU   # another checkout, e.g. a release tag

SRC   ?= ../SAROO/Firm_MCU
DEPS  := deps
BUILD ?= build

CROSS   = arm-none-eabi-
CC      = $(CROSS)gcc
OBJCOPY = $(CROSS)objcopy
SIZE    = $(CROSS)size

RTX = $(DEPS)/CMSIS_5/CMSIS/RTOS2/RTX

# Same file list as the Keil "App" target of this checkout.
APP_SRC := $(shell python3 -I uvsources.py $(SRC)/ssmaster.uvprojx App) \
	$(SRC)/RTE/CMSIS/RTX_Config.c

RTX_SRC = $(wildcard $(RTX)/Source/rtx_*.c) \
	$(DEPS)/CMSIS_5/CMSIS/RTOS2/Source/os_systick.c
ASM_SRC = $(RTX)/Source/GCC/irq_cm4f.S
LOCAL_SRC = startup.c vectors.c fault.S

ARCH = -mcpu=cortex-m7 -mthumb -mfpu=fpv5-d16 -mfloat-abi=hard

INCLUDES = \
	-I$(SRC)/inc -I$(SRC)/FatFS -I$(SRC)/RTE/_App -I$(SRC)/RTE/CMSIS \
	-I$(DEPS)/CMSIS_5/CMSIS/Core/Include \
	-I$(DEPS)/CMSIS_5/CMSIS/RTOS2/Include \
	-I$(RTX)/Include -I$(RTX)/Source \
	-I$(DEPS)/cmsis_device_h7/Include

CFLAGS = $(ARCH) -Os -std=gnu99 -g -ffunction-sections -fdata-sections \
	-fno-strict-aliasing -fno-builtin-malloc -Wall -DSTM32H750xx \
	$(INCLUDES) $(EXTRA_CFLAGS)
LDFLAGS = $(ARCH) -nostartfiles --specs=nano.specs -Wl,--gc-sections \
	-T app.ld -Wl,-Map,$(BUILD)/mcuapp.map

objname = $(BUILD)/$(subst /,_,$(subst ../,,$(basename $(1)))).o
OBJS = $(foreach f,$(APP_SRC) $(RTX_SRC) $(ASM_SRC) $(LOCAL_SRC),$(call objname,$(f)))

all: $(BUILD)/mcuapp.bin

define compile_rule
$(call objname,$(1)): $(1) | $(BUILD)
	$$(CC) $$(CFLAGS) -c $$< -o $$@
endef
$(foreach f,$(APP_SRC) $(RTX_SRC) $(ASM_SRC) $(LOCAL_SRC),$(eval $(call compile_rule,$(f))))

$(BUILD):
	mkdir -p $@

$(BUILD)/mcuapp.elf: $(OBJS) app.ld
	$(CC) $(LDFLAGS) $(OBJS) -o $@
	$(SIZE) $@

$(BUILD)/mcuapp.bin: $(BUILD)/mcuapp.elf
	$(OBJCOPY) -O binary $< $@
	@ls -l $@

clean:
	rm -rf $(BUILD)

.PHONY: all clean
