# KaiVesper — Switch 2 native hbmenu app (.nro) for kaiHEN
# Build inside ounce-devkit Docker image:
#   ./build.sh
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment (build inside ounce-devkit Docker image)")
endif

TARGET  := kaivesper
VERSION := 0.7.1-beta
BUILD   := build
PREFIX  := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk

ARCH    := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS  := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -Wno-unused-function -Wno-format-truncation -Wstack-usage=16384 -ffunction-sections -fdata-sections -MMD -MP \
           -D__SWITCH__ -D__SWITCH2__ -DVESPER_VERSION_STR=\"$(VERSION)\" \
           -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include -Isource
LDFLAGS := $(ARCH) -specs=$(DEVKITPRO)/libounce/switch.specs -Wl,--gc-sections
LIBS    := -L$(DEVKITPRO)/portlibs/switch2/lib -L$(DEVKITPRO)/libounce/lib -lkaihen -lnx

SRCS    := source/main.c source/gui.c source/sd_scanner.c source/pchtxt.c source/kaihen_lfs.c source/profile_manager.c source/save_manager.c source/romfs_builder.c source/raw_inflate.c source/tiny_jpeg.c source/console_titles.c source/host_audit.c source/kaihen_ro.c source/fs_discover.c source/fs_installer.c
OBJS    := $(patsubst source/%.c,$(BUILD)/%.o,$(SRCS))
DEPS    := $(OBJS:.o=.d)

all: $(TARGET).nro

-include $(DEPS)

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(BUILD)/fs_installer.o: source/runtime_templates.h
$(BUILD)/kaihen_lfs.o: source/standin_data.h standin/standin_abi.h

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(PREFIX)gcc $(LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: Makefile | $(BUILD)
	$(DEVKITPRO)/tools/bin/nacptool --create "KaiVesper" "sank-kab" "$(VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp icon.jpg
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp --icon=icon.jpg

clean:
	rm -rf $(BUILD) $(TARGET).nro

.PHONY: all clean
