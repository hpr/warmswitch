# warmswitch-tint.ovl - the always-shown warm-tint overlay with C-button toggle (Switch 2).
# Stays shown (uhBackendOverlayStays) so it keeps an aruid -> C works; transparent when off.
# Build in ounce-devkit from the repo root:
#   docker run --rm -v "$PWD":/work -w /work -e DEVKITPRO=/opt/devkitpro \
#     ounce-devkit:latest make -C overlay-tint
# (libultrahand is provided by overlay/lib/libultrahand, a symlink into research/.)
.SUFFIXES:

ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO")
endif

TOPDIR ?= $(CURDIR)
include ${TOPDIR}/lib/libultrahand/ultrahand_rules.mk

APP_TITLE   := WarmSwitch Tint
APP_AUTHOR  := hpr
APP_VERSION := 1.0.0
TARGET      := warmswitch-tint
BUILD       := build
SOURCES     := source ../common
INCLUDES    := source ../common
NO_ICON     := 1

include ${TOPDIR}/lib/libultrahand/ultrahand.mk

ARCH := -march=armv8-a+simd+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS := -g -Wall -O2 -ffunction-sections -fdata-sections \
          -fno-strict-aliasing -frename-registers -falign-functions=16 \
          $(ARCH) $(DEFINES)
CFLAGS += $(INCLUDE) -D__SWITCH__ -DAPP_VERSION="\"$(APP_VERSION)\""
CXXFLAGS := $(CFLAGS) -std=c++23 -Wno-dangling-else -ffast-math -fno-unwind-tables -fno-asynchronous-unwind-tables
ASFLAGS := $(ARCH)
LDFLAGS += -specs=$(DEVKITPRO)/libnx/switch.specs $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS := -lnx
CXXFLAGS += -fno-exceptions -ffunction-sections -fdata-sections -fno-rtti
LDFLAGS += -Wl,--as-needed -Wl,--gc-sections

# Switch 2 (make ounce)
include ${TOPDIR}/lib/libultrahand/ultrahand_switch2.mk

LIBDIRS := $(PORTLIBS) $(LIBNX)

# The build itself, and the nx / ounce / dist / sdout / clean targets
include ${TOPDIR}/lib/libultrahand/ultrahand_overlay.mk
