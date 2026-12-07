PROJECT = microphone
BUILD_DIR = bin

SHARED_DIR = 
CFILES = main.c usb_descriptors.c audio_adc.c ptt.c hid_telephony.c head_link.c head_uart.c power_button.c trace.c
CFILES += app_header.c boot_entry.c
CFILES += 
AFILES +=
LDLIBS+= -lm

# `make TEST_TONE=1` replaces ADC samples with a 1 kHz sine (still ADC-paced).
ifeq ($(TEST_TONE),1)
TGT_CFLAGS += -DAUDIO_TEST_TONE
endif

# First-order de-emphasis with time constant DEEMPHASIS_US microseconds
# (750 = narrowband FM voice, 50/75 = FM broadcast). Default 750 for the
# pre-emphasised radio hand mic; `make DEEMPHASIS_US=0` turns it off.
# Run `make clean` when changing it: objects do not depend on these flags.
DEEMPHASIS_US ?= 750
ifneq ($(filter-out 0,$(DEEMPHASIS_US)),)
TGT_CFLAGS += -DAUDIO_DEEMPHASIS_US=$(DEEMPHASIS_US)
endif

# Mute lookahead: audio is delayed MUTE_LOOKAHEAD_MS so that a mute (PTT
# release) also drops the audio just before it, where the hand mic's PTT
# release click is. Adds that much latency; 0 turns it off. `make clean`
# when changing.
MUTE_LOOKAHEAD_MS ?= 30
TGT_CFLAGS += -DAUDIO_MUTE_LOOKAHEAD_MS=$(MUTE_LOOKAHEAD_MS)

# RAM event log of PTT / HID / UAC mute traffic, read over SWD (trace.h).
EVENT_TRACE ?= 1
ifeq ($(EVENT_TRACE),1)
TGT_CFLAGS += -DEVENT_TRACE
endif

# TODO - you will need to edit these two lines!
DEVICE=STM32F411CE
#OOCD_FILE = board/stm32f4discovery.cfg
OOCD_INTERFACE = stlink-v2
OOCD_TARGET = stm32f4x



# You shouldn't have to edit anything below here.
VPATH += $(SHARED_DIR)
INCLUDES += $(patsubst %,-I%, . $(SHARED_DIR)) -I../common
OPENCM3_DIR=../libopencm3

include $(OPENCM3_DIR)/mk/genlink-config.mk
# The application runs after the bootloader (../bootloader): flash from
# 0x08004000, with a header the bootloader checks (common/boot_shared.h),
# filled in after linking.
LDSCRIPT = ../ld/app.ld
POST_LINK = python3 ../tools/app_image.py
# With the default 64 KB ELF page size the linker maps the file headers into
# the first loadable segment at 0x08000000, and OpenOCD would program them
# over the bootloader. app_image.py checks for this.
LDFLAGS += -Wl,-z,max-page-size=0x1000
include ../rules.mk

