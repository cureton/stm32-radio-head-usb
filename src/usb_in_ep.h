#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <libopencm3/cm3/common.h>
#include <libopencm3/stm32/memorymap.h>
#include <libopencm3/usb/dwc/otg_common.h>
#include <libopencm3/usb/dwc/otg_fs.h>

/*
 * True when an OTG FS IN endpoint can take a new packet from the main loop.
 *
 * usbd_ep_write_packet()'s own busy test is not enough. When a transfer
 * completes, the hardware clears EPENA at once, but libopencm3 sets NAK on
 * the endpoint only later, when usbd_poll() handles the XFRC flag. A packet
 * written in between gets that late NAK: it sits in the FIFO unsent, and the
 * next usbd_ep_write_packet() flushes it as stale. So also wait until
 * usbd_poll() has taken the completion.
 */
static inline bool usb_in_ep_free(uint8_t ep_addr)
{
    const uint8_t ep = ep_addr & 0x7f;

    if (MMIO32(USB_OTG_FS_BASE + OTG_DIEPCTL(ep)) & OTG_DIEPCTL0_EPENA) {
        return false;   /* transfer in progress */
    }
    return !(MMIO32(USB_OTG_FS_BASE + OTG_DIEPINT(ep)) & OTG_DIEPINTX_XFRC);
}
