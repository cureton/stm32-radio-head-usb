#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <libopencm3/usb/usbd.h>

/*
 * Enter the bootloader from the host: feature report 4 in the head-link
 * vendor collection, set to the four ASCII bytes "BOOT". When the control
 * transfer completes the device leaves the bus, sets the boot request
 * (common/boot_shared.h) and resets; the bootloader then stays and
 * enumerates as BOOTLOADER_VID/PID. tools/fw_update.py does this for you.
 */

#define BOOT_ENTRY_REPORT_ID    4
#define BOOT_ENTRY_REPORT_LEN   5       /* with the report ID */

#define BOOT_ENTRY_REPORT_DESC                                              \
    0x85, BOOT_ENTRY_REPORT_ID, /* Report ID */                             \
    0x15, 0x00,         /*   Logical Minimum (0) */                         \
    0x26, 0xFF, 0x00,   /*   Logical Maximum (255) */                       \
    0x75, 0x08,         /*   Report Size (8) */                             \
    0x95, BOOT_ENTRY_REPORT_LEN - 1, /* Report Count (4) */                 \
    0x09, 0x05,         /*   Usage (0x05): enter bootloader */              \
    0xB1, 0x02          /*   Feature (Data, Var, Abs) */

/* SET_REPORT(Feature, BOOT_ENTRY_REPORT_ID): buf includes the report ID.
 * Returns false (stall) unless the payload is "BOOT". */
bool boot_entry_set_report(const uint8_t *buf, uint16_t len,
                           usbd_control_complete_callback *complete);
