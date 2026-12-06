# HID bootloader (flash sector 0). `make` builds bootloader.elf; `make flash`
# programs it over the ST-Link (needed once per board, or to update it).
PROJECT = bootloader
BUILD_DIR = bin

CFILES = main.c
INCLUDES += -I../common -I../src

DEVICE = STM32F411CE
OOCD_INTERFACE = stlink-v2
OOCD_TARGET = stm32f4x

OPENCM3_DIR = ../libopencm3

include $(OPENCM3_DIR)/mk/genlink-config.mk
# Our own memory map (16 KB at 0x08000000) instead of the generated one.
LDSCRIPT = ../ld/bootloader.ld
include ../rules.mk
