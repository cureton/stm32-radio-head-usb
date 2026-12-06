#pragma once

#include <stdint.h>
#include <libopencm3/usb/usbd.h>

#include "power_button.h"
#include "boot_entry.h"

/*
 * Head link (HEAD_LINK=1): a byte pipe between the host and the FT-9700 head
 * unit, carried on a vendor-defined collection of the HID interface so it
 * needs no extra IN endpoint (all three spare IN endpoints are taken by the
 * audio stream, the UAC2 status interrupt and the HID telephony reports).
 *
 *   Input report 2  (EP 0x83 IN, shared with telephony report 1)
 *   Output report 2 (EP 0x03 OUT, or SET_REPORT on the control pipe)
 *   Input report 3  power button, 1 bit (power_button.h; head UART builds)
 *   Feature report 4 enter the bootloader (boot_entry.h)
 *
 * Both are 63 bytes after the report ID: a length byte (0..62) then that many
 * bytes, zero padded.
 *
 *   Input:  the head's raw serial bytes (13-byte keypad frames starting 0x80),
 *           so host code that framed them from the adapter's serial port can
 *           read them from here.
 *   Output: one whole 42-byte display frame, sent only when the display
 *           changes; the firmware refreshes the head by itself (head_uart.h).
 *
 * With HEAD_LINK_LOOPBACK=1 there is no UART: output bytes, whatever they
 * are, come straight back as input (transport test, tools/head_link_test.py).
 */

#define HEAD_LINK_REPORT_ID     2
#define HEAD_LINK_REPORT_LEN    63      /* after the report ID */
#define HEAD_LINK_CHUNK_MAX     (HEAD_LINK_REPORT_LEN - 1)

#if POWER_BUTTON
#define HEAD_LINK_EXTRA_DESC    POWER_BUTTON_REPORT_DESC, BOOT_ENTRY_REPORT_DESC,
#else
#define HEAD_LINK_EXTRA_DESC    BOOT_ENTRY_REPORT_DESC,
#endif

/* Vendor collection, appended to the HID report descriptor. */
#define HEAD_LINK_REPORT_DESC                                               \
    0x06, 0x00, 0xFF,   /* Usage Page (Vendor Defined 0xFF00) */            \
    0x09, 0x01,         /* Usage (0x01) */                                  \
    0xA1, 0x01,         /* Collection (Application) */                      \
    0x85, HEAD_LINK_REPORT_ID, /* Report ID */                              \
    0x15, 0x00,         /*   Logical Minimum (0) */                         \
    0x26, 0xFF, 0x00,   /*   Logical Maximum (255) */                       \
    0x75, 0x08,         /*   Report Size (8) */                             \
    0x95, HEAD_LINK_REPORT_LEN, /* Report Count */                          \
    0x09, 0x02,         /*   Usage (0x02): from the head */                 \
    0x81, 0x02,         /*   Input (Data, Var, Abs) */                      \
    0x09, 0x03,         /*   Usage (0x03): to the head */                   \
    0x91, 0x02,         /*   Output (Data, Var, Abs) */                     \
    HEAD_LINK_EXTRA_DESC                                                    \
    0xC0                /* End Collection */

struct head_link_stats {
    uint32_t reports_in;    /* output reports from the host (EP or control) */
    uint32_t bytes_in;
    uint32_t reports_out;   /* input reports delivered to the host */
    uint32_t bytes_out;
    uint32_t bad_reports;   /* length byte out of range */
    uint32_t dropped;       /* bytes lost: buffer full or nowhere to go */
    uint32_t naks;          /* times the OUT endpoint was paused */
};
extern volatile struct head_link_stats head_link_stats;

/* USB plumbing, called from hid_telephony.c. */
void head_link_set_config(usbd_device *dev);
void head_link_reset(void);
/* An output report's data (after the report ID) from SET_REPORT. */
void head_link_host_report(const uint8_t *data, uint16_t len);
/* Fills an input report for GET_REPORT; returns its length with the ID. */
uint16_t head_link_get_report(uint8_t *buf, uint16_t max);

/* Main loop: sends queued bytes to the host when EP 0x83 is free. */
void head_link_poll(usbd_device *dev);

/* Queue bytes from the head for the host. Returns how many fitted; the
 * caller keeps the rest. */
uint16_t head_link_send(const uint8_t *data, uint16_t len);
