#ifdef HEAD_LINK

#include <stdbool.h>
#include <string.h>

#include <libopencm3/usb/usbd.h>
#include <libopencm3/usb/usbstd.h>

#include "head_link.h"
#include "hid_telephony.h"
#include "usb_descriptors.h"
#include "usb_in_ep.h"
#ifndef HEAD_LINK_LOOPBACK
#include "head_uart.h"
#endif

/*
 * Everything here runs from usbd_poll() or the main loop (the USB driver is
 * polled, not interrupt driven), so the buffer needs no locking.
 */

#define EP_PACKET           (1 + HEAD_LINK_REPORT_LEN)  /* ID + report = 64 */

/* Bytes waiting to go to the host. Power of two. */
#define TX_BUF_LEN          512

volatile struct head_link_stats head_link_stats;

static bool configured;
static bool out_paused;     /* OUT endpoint NAKing until the buffer drains */

static uint8_t tx_buf[TX_BUF_LEN];
static uint16_t tx_head, tx_count;

static uint16_t tx_free(void)
{
    return TX_BUF_LEN - tx_count;
}

uint16_t head_link_send(const uint8_t *data, uint16_t len)
{
    uint16_t n = len < tx_free() ? len : tx_free();

    for (uint16_t i = 0; i < n; i++) {
        tx_buf[(tx_head + tx_count + i) & (TX_BUF_LEN - 1)] = data[i];
    }
    tx_count += n;
    return n;
}

/* A report's payload from the host, bound for the head. */
static void to_head(const uint8_t *data, uint16_t len)
{
#ifdef HEAD_LINK_LOOPBACK
    head_link_stats.dropped += len - head_link_send(data, len);
#else
    /* One whole display frame per report; the UART keeps refreshing it. */
    head_uart_set_frame(data, len);
#endif
}

/* An output report after its ID: length byte, then data. */
void head_link_host_report(const uint8_t *data, uint16_t len)
{
    if (len < 1 || data[0] > HEAD_LINK_CHUNK_MAX || data[0] > len - 1) {
        head_link_stats.bad_reports++;
        return;
    }
    head_link_stats.reports_in++;
    head_link_stats.bytes_in += data[0];
    to_head(&data[1], data[0]);
}

uint16_t head_link_get_report(uint8_t *buf, uint16_t max)
{
    /* Nothing is consumed: stream data only goes out on the endpoint. */
    uint16_t n = max < EP_PACKET ? max : EP_PACKET;

    memset(buf, 0, n);
    if (n) {
        buf[0] = HEAD_LINK_REPORT_ID;
    }
    return n;
}

static void out_complete(usbd_device *dev, uint8_t ep)
{
    static uint8_t pkt[EP_PACKET] __attribute__((aligned(4)));
    uint16_t len = usbd_ep_read_packet(dev, ep, pkt, sizeof(pkt));

    /* With report IDs, interrupt OUT data starts with the ID. Hosts send
     * every output report here once the interface has an OUT endpoint
     * (Linux hidraw writes do), including telephony's LED report 1. */
    if (len >= 2 && pkt[0] == HEAD_LINK_REPORT_ID) {
        head_link_host_report(&pkt[1], len - 1);
    } else if (!hid_tel_host_report(pkt, len)) {
        head_link_stats.bad_reports++;
    }

    /* Room for another full report? If not, NAK until the host reads. */
    if (tx_free() < HEAD_LINK_CHUNK_MAX && !out_paused) {
        out_paused = true;
        head_link_stats.naks++;
        usbd_ep_nak_set(dev, EP_HID_OUT, 1);
    }
}

void head_link_set_config(usbd_device *dev)
{
    usbd_ep_setup(dev, EP_HID_OUT, USB_ENDPOINT_ATTR_INTERRUPT,
                  EP_PACKET, out_complete);
    configured = true;
}

void head_link_reset(void)
{
    configured = false;
    out_paused = false;
    tx_head = 0;
    tx_count = 0;
}

void head_link_poll(usbd_device *dev)
{
    static uint8_t report[EP_PACKET] __attribute__((aligned(4)));

    if (!configured) {
        return;
    }

#if POWER_BUTTON
    /* A button change goes before stream data: it is tiny and rare. */
    {
        static uint8_t power[POWER_BUTTON_REPORT_LEN] __attribute__((aligned(4)));

        if (power_button_report_pending(power) && usb_in_ep_free(EP_HID_IN)) {
            if (usbd_ep_write_packet(dev, EP_HID_IN, power, sizeof(power)) ==
                sizeof(power)) {
                power_button_report_sent();
            }
            return;     /* the endpoint is busy until this one goes */
        }
    }
#endif

    /* EP 0x83 is shared: telephony (polled first) wins when both wait. */
    if (tx_count && usb_in_ep_free(EP_HID_IN)) {
        uint16_t n = tx_count < HEAD_LINK_CHUNK_MAX ? tx_count
                                                    : HEAD_LINK_CHUNK_MAX;

        memset(report, 0, sizeof(report));
        report[0] = HEAD_LINK_REPORT_ID;
        report[1] = (uint8_t)n;
        for (uint16_t i = 0; i < n; i++) {
            report[2 + i] = tx_buf[(tx_head + i) & (TX_BUF_LEN - 1)];
        }
        if (usbd_ep_write_packet(dev, EP_HID_IN, report, sizeof(report)) ==
            sizeof(report)) {
            tx_head = (tx_head + n) & (TX_BUF_LEN - 1);
            tx_count -= n;
            head_link_stats.reports_out++;
            head_link_stats.bytes_out += n;
        }
    }

    if (out_paused && tx_free() >= HEAD_LINK_CHUNK_MAX) {
        out_paused = false;
        usbd_ep_nak_set(dev, EP_HID_OUT, 0);
    }
}

#endif /* HEAD_LINK */
