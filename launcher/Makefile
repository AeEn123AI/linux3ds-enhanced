.SUFFIXES:
.DEFAULT_GOAL := all

TARGET := linux3ds_launcher
BUILD  := build
SOURCES := source
INCLUDES := include
TOPDIR ?= $(CURDIR)

ROMFS_DIR ?= $(CURDIR)/romfs_stage

APP_TITLE := linux3ds-enhanced
APP_LONG_TITLE := Linux 7.3.7 on 3DS: WiFi, desktop, browser
APP_AUTHOR := linux3ds-enhanced
APP_ICON := $(TOPDIR)/assets/icon.png
APP_BANNER_IMG := $(TOPDIR)/assets/banner.png
APP_BANNER_CGFX := $(TOPDIR)/assets/banner.cgfx
APP_BANNER_WAV := $(TOPDIR)/assets/audio.wav

# HOME Menu banner: BANNER=3d (default) is the swaying 3D Tux model,
# assets/banner.cgfx (made by banner/build.sh, see banner/README.md);
# BANNER=static is the old flat picture, assets/banner.png.
BANNER ?= 3d
ifeq ($(BANNER),3d)
BANNER_SRC := $(APP_BANNER_CGFX)
BANNER_ARG := -ci
else ifeq ($(BANNER),static)
BANNER_SRC := $(APP_BANNER_IMG)
BANNER_ARG := -i
else
$(error BANNER must be 3d or static, not "$(BANNER)")
endif
APP_RSF := $(TOPDIR)/assets/cia.rsf

MAKEROM ?= makerom
BANNERTOOL ?= bannertool

.PHONY: test test-host
test test-host:
	$(MAKE) -C tests test

ifeq ($(strip $(DEVKITARM)),)

REQUESTED_GOALS := $(if $(MAKECMDGOALS),$(MAKECMDGOALS),all)
ifneq ($(filter all cia,$(REQUESTED_GOALS)),)
$(error DEVKITARM is not set; export DEVKITPRO=/opt/devkitpro DEVKITARM=/opt/devkitpro/devkitARM)
endif

.PHONY: clean
clean:
	$(MAKE) -C tests clean
	$(RM) -r "$(BUILD)" "$(TARGET).3dsx" "$(TARGET).smdh" "$(TARGET).bnr" \
		"$(TARGET).elf" "$(TARGET).cia" "$(TARGET).map" "$(TARGET).lst"

else

include $(DEVKITARM)/3ds_rules

ARCH := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft
CFLAGS := -g -O2 -Wall -Wextra -std=gnu11 -mword-relocations \
	-ffunction-sections -fdata-sections $(ARCH)
CFLAGS += $(INCLUDE) -D__3DS__ -DCURL_STATICLIB
ASFLAGS := -g $(ARCH)
LDFLAGS := -specs=3dsx.specs -g $(ARCH) -Wl,--gc-sections \
	-Wl,-Map,$(notdir $*.map)
LIBS := -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lctru -lm
LIBDIRS := $(PORTLIBS) $(CTRULIB)

ifneq ($(BUILD),$(notdir $(CURDIR)))

export OUTPUT := $(CURDIR)/$(TARGET)
export TOPDIR := $(CURDIR)
export VPATH := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR := $(CURDIR)/$(BUILD)

CFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
export OFILES := $(CFILES:.c=.o)
export INCLUDE := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
	$(foreach dir,$(LIBDIRS),-I$(dir)/include)
export LIBPATHS := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
export LD := $(CC)

export _3DSXDEPS := $(OUTPUT).smdh
export _3DSXFLAGS += --smdh=$(OUTPUT).smdh
ifneq ($(wildcard $(ROMFS_DIR)/manifest.txt),)
export _3DSXFLAGS += --romfs=$(ROMFS_DIR)
endif

.PHONY: all cia banner clean $(BUILD) FORCE

all: $(BUILD)

$(BUILD):
	@mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

# (always remade: BANNER may change between runs)
$(OUTPUT).bnr: $(BANNER_SRC) $(APP_BANNER_WAV) FORCE
	@command -v "$(BANNERTOOL)" >/dev/null 2>&1 || { \
		echo "bannertool not found (set BANNERTOOL=/path/to/bannertool)"; exit 1; }
	@"$(BANNERTOOL)" makebanner $(BANNER_ARG) "$(BANNER_SRC)" -a "$(APP_BANNER_WAV)" -o "$@"
	@echo "banner: $(BANNER) ($(notdir $(BANNER_SRC)))"

banner: $(OUTPUT).bnr

FORCE:

cia: all $(OUTPUT).bnr
	@test -f "$(ROMFS_DIR)/manifest.txt" || { \
		echo "ROMFS_DIR ($(ROMFS_DIR)) missing manifest.txt; run scripts/build-launcher.sh"; exit 1; }
	@command -v "$(MAKEROM)" >/dev/null 2>&1 || { \
		echo "makerom not found (set MAKEROM=/path/to/makerom)"; exit 1; }
	@"$(BANNERTOOL)" makesmdh -s "$(APP_TITLE)" -l "$(APP_LONG_TITLE)" \
		-p "$(APP_AUTHOR)" -i "$(APP_ICON)" -o "$(OUTPUT).smdh"
	@"$(MAKEROM)" -f cia -o "$(OUTPUT).cia" -target t -exefslogo \
		-elf "$(OUTPUT).elf" -icon "$(OUTPUT).smdh" -banner "$(OUTPUT).bnr" \
		-rsf "$(APP_RSF)" -DAPP_ROMFS="$(ROMFS_DIR)" \
		-major 0 -minor 2 -micro 0
	@echo "built ... $(notdir $(OUTPUT).cia)"

clean:
	@$(RM) -r "$(BUILD)" "$(TARGET).3dsx" "$(TARGET).smdh" "$(TARGET).bnr" \
		"$(TARGET).elf" "$(TARGET).cia" "$(TARGET).map" "$(TARGET).lst"
	@$(MAKE) -C tests clean

else

.PHONY: all
all: $(OUTPUT).3dsx

$(OUTPUT).3dsx: $(OUTPUT).elf $(_3DSXDEPS)
$(OUTPUT).elf: $(OFILES)

-include $(DEPSDIR)/*.d

endif
endif
