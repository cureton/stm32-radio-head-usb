#pragma once

#include <stdbool.h>
#include <stdint.h>

/*
 * Power button on PA0 (pressed = low), reported to the host as a
 * vendor-defined single-bit HID input report in the head link's collection:
 *
 *   Input report 3 (EP 0x83 IN, or GET_REPORT): [3, bit 0 = pressed]
 *
 * Sent on every debounced press and release. The firmware gives the button
 * no meaning of its own: the host app decides what a press does. Only built
 * with the head UART; without it PA0 is the PTT button (ptt.h).
 */

#if defined(HEAD_LINK) && !defined(HEAD_LINK_LOOPBACK)
#define POWER_BUTTON 1
#else
#define POWER_BUTTON 0
#endif

#define POWER_BUTTON_REPORT_ID  3
#define POWER_BUTTON_REPORT_LEN 2       /* with the report ID */

/* Report descriptor items, inside the head link's vendor collection. */
#define POWER_BUTTON_REPORT_DESC                                            \
    0x85, POWER_BUTTON_REPORT_ID, /* Report ID */                           \
    0x15, 0x00,         /*   Logical Minimum (0) */                         \
    0x25, 0x01,         /*   Logical Maximum (1) */                         \
    0x75, 0x01,         /*   Report Size (1) */                             \
    0x95, 0x01,         /*   Report Count (1) */                            \
    0x09, 0x04,         /*   Usage (0x04): power button */                  \
    0x81, 0x02,         /*   Input (Data, Var, Abs) */                      \
    0x95, 0x07,         /*   Report Count (7) */                            \
    0x81, 0x01          /*   Input (Const): padding */

struct power_button_stats {
    uint32_t presses;
    uint32_t releases;
    uint32_t reports_sent;
};
extern volatile struct power_button_stats power_button_stats;

void power_button_init(void);

/* Main loop: debounces PA0 once per millisecond tick. */
void power_button_poll(void);

bool power_button_pressed(void);

/* A report waiting for EP 0x83: true and fills report[] (POWER_BUTTON_
 * REPORT_LEN bytes). Call power_button_report_sent() once it is written. */
bool power_button_report_pending(uint8_t *report);
void power_button_report_sent(void);
