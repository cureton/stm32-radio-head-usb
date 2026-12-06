#include <string.h>

#include <libopencm3/cm3/cortex.h>
#include <libopencm3/cm3/scb.h>

#include "boot_entry.h"
#include "boot_shared.h"

static void enter_bootloader(usbd_device *dev, struct usb_setup_data *req)
{
    (void)req;

    /* The status stage has gone out. Drop off the bus for long enough that
     * the host sees the device leave (~100 ms at 96 MHz), then reset into
     * the bootloader. */
    cm_disable_interrupts();
    usbd_disconnect(dev, true);
    for (volatile uint32_t i = 0; i < 2000000; i++) {
    }
    boot_request_set();
    scb_reset_system();
}

bool boot_entry_set_report(const uint8_t *buf, uint16_t len,
                           usbd_control_complete_callback *complete)
{
    if (len != BOOT_ENTRY_REPORT_LEN || buf[0] != BOOT_ENTRY_REPORT_ID ||
        memcmp(&buf[1], "BOOT", 4) != 0) {
        return false;
    }
    *complete = enter_bootloader;
    return true;
}
