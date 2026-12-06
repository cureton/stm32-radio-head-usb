/*
 * HID bootloader for the radio head adapter (STM32F411CE).
 *
 * Lives in flash sector 0. At reset it starts the application at APP_START
 * unless one of these holds, in which case it stays and enumerates as a
 * vendor HID device (BOOTLOADER_VID/PID) that tools/fw_update.py talks to:
 *
 *   - the application asked for it (boot request words at the top of RAM)
 *   - PA0 (the power button) is held down at reset
 *   - the application's header or CRC is bad (blank, or update interrupted)
 *
 * The decision is made straight from reset, before clocks or peripherals are
 * set up, so the application starts from the same state as without a
 * bootloader. The layout and protocol are in common/boot_shared.h.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <libopencm3/cm3/nvic.h>
#include <libopencm3/cm3/scb.h>
#include <libopencm3/cm3/systick.h>
#include <libopencm3/stm32/crc.h>
#include <libopencm3/stm32/desig.h>
#include <libopencm3/stm32/flash.h>
#include <libopencm3/stm32/gpio.h>
#include <libopencm3/stm32/rcc.h>
#include <libopencm3/usb/hid.h>
#include <libopencm3/usb/usbd.h>

#include "boot_shared.h"
#include "usb_in_ep.h"

#define BOOTLOADER_VERSION  0x0100      /* BCD, also bcdDevice */

#define EP_IN               0x81
#define EP_OUT              0x01

#define FLASH_END_ADDR      (FLASH_BASE_ADDR + FLASH_TOTAL_SIZE)

/* -------------------------------------------------------------------------- */
/* APPLICATION CHECK AND START                                                */
/* -------------------------------------------------------------------------- */

/* STM32 CRC unit over nwords words from addr; word skip (index) reads as 0. */
static uint32_t crc_words(uint32_t addr, uint32_t nwords, uint32_t skip)
{
    rcc_periph_clock_enable(RCC_CRC);   /* off again in start_app() */
    crc_reset();
    for (uint32_t i = 0; i < nwords; i++) {
        CRC_DR = (i == skip) ? 0 : MMIO32(addr + 4 * i);
    }
    return CRC_DR;
}

static bool app_valid(void)
{
    const uint32_t *vec = (const uint32_t *)APP_START;
    const struct app_header *hdr =
        (const struct app_header *)(APP_START + APP_HEADER_OFFSET);

    if (hdr->magic != APP_HEADER_MAGIC || hdr->version != APP_HEADER_VERSION) {
        return false;
    }
    if (hdr->size < APP_HEADER_OFFSET + sizeof(*hdr) ||
        hdr->size > APP_MAX_SIZE || (hdr->size & 3)) {
        return false;
    }
    /* Initial stack pointer inside RAM, reset vector inside the image. */
    if (vec[0] <= RAM_BASE_ADDR || vec[0] > BOOT_REQUEST_ADDR) {
        return false;
    }
    if (!(vec[1] & 1) || vec[1] < APP_START || vec[1] >= APP_START + hdr->size) {
        return false;
    }

    return crc_words(APP_START, hdr->size / 4, APP_HEADER_CRC_WORD) == hdr->crc;
}

static void __attribute__((noreturn)) start_app(void)
{
    const uint32_t *vec = (const uint32_t *)APP_START;

    /* Leave the CRC unit as reset left it. */
    rcc_periph_reset_pulse(RST_CRC);
    rcc_periph_clock_disable(RCC_CRC);

    SCB_VTOR = APP_START;
    __asm__ volatile(
        "msr msp, %0\n"
        "bx %1\n"
        : : "r"(vec[0]), "r"(vec[1]));
    __builtin_unreachable();
}

/* PA0 held low (pull-up, button to ground) for a few ms at reset. Leaves
 * GPIOA as it found it. Runs on the 16 MHz HSI. */
static bool button_held(void)
{
    bool held = true;

    rcc_periph_clock_enable(RCC_GPIOA);
    gpio_mode_setup(GPIOA, GPIO_MODE_INPUT, GPIO_PUPD_PULLUP, GPIO0);
    for (volatile uint32_t i = 0; i < 2000; i++) {
        /* let the pull-up charge the line */
    }
    for (int n = 0; n < 20 && held; n++) {
        held = gpio_get(GPIOA, GPIO0) == 0;
        for (volatile uint32_t i = 0; i < 4000; i++) {
            /* ~1 ms between samples */
        }
    }
    rcc_periph_reset_pulse(RST_GPIOA);
    rcc_periph_clock_disable(RCC_GPIOA);
    return held;
}

/* -------------------------------------------------------------------------- */
/* FLASH                                                                      */
/* -------------------------------------------------------------------------- */

/* F411 sectors: 0-3 16 KB, 4 64 KB, 5-7 128 KB. */
static uint8_t addr_to_sector(uint32_t addr, uint32_t *start, uint32_t *size)
{
    uint32_t off = addr - FLASH_BASE_ADDR;

    if (off < 0x10000) {
        *size = 0x4000;
        *start = FLASH_BASE_ADDR + (off & ~0x3fffu);
        return off / 0x4000;
    }
    if (off < 0x20000) {
        *size = 0x10000;
        *start = FLASH_BASE_ADDR + 0x10000;
        return 4;
    }
    *size = 0x20000;
    *start = FLASH_BASE_ADDR + (off & ~0x1ffffu);
    return 4 + off / 0x20000;
}

#define FLASH_SR_ERRORS     (0xF2u)     /* PGSERR PGPERR PGAERR WRPERR OPERR */

static void flash_begin(void)
{
    flash_unlock();
    FLASH_SR = FLASH_SR_ERRORS | FLASH_SR_EOP;     /* write 1 to clear */
}

/* Lock, and drop stale data from the ART data cache so read-back and CRC
 * see the new contents. Returns false if the flash flagged an error. */
static bool flash_end(void)
{
    bool ok = (FLASH_SR & FLASH_SR_ERRORS) == 0;

    flash_lock();
    flash_dcache_disable();
    flash_dcache_reset();
    flash_dcache_enable();
    return ok;
}

static bool in_app_area(uint32_t addr, uint32_t len)
{
    return addr >= APP_START && addr <= FLASH_END_ADDR &&
           len <= FLASH_END_ADDR - addr;
}

/* -------------------------------------------------------------------------- */
/* PROTOCOL                                                                   */
/* -------------------------------------------------------------------------- */

static uint8_t stay_reason;
static bool reset_pending;

static uint32_t get_u32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

/* Handles one request; fills reply[2] (status), reply[3] (len), reply[4..]. */
static void handle_request(const uint8_t *req, uint8_t *reply)
{
    const uint8_t len = req[2];
    const uint32_t addr = get_u32(&req[4]);
    const uint8_t *data = &req[8];
    uint8_t *out = &reply[4];
    uint8_t status = BL_OK;
    uint8_t out_len = 0;

    switch (req[0]) {
    case BL_CMD_INFO: {
        struct bl_info info = {
            .protocol     = BL_PROTOCOL_VERSION,
            .bootloader   = BOOTLOADER_VERSION,
            .app_start    = APP_START,
            .app_max_size = APP_MAX_SIZE,
            .data_max     = BL_DATA_MAX,
            .app_valid    = app_valid(),
            .stay_reason  = stay_reason,
        };
        memcpy(out, &info, sizeof(info));
        out_len = sizeof(info);
        break;
    }

    case BL_CMD_ERASE: {
        uint32_t start, size;

        if (!in_app_area(addr, 1) || addr == FLASH_END_ADDR) {
            status = BL_ERR_ADDR;
            break;
        }
        uint8_t sector = addr_to_sector(addr, &start, &size);
        flash_begin();
        flash_erase_sector(sector, FLASH_CR_PROGRAM_X32);
        if (!flash_end()) {
            status = BL_ERR_FLASH;
        }
        put_u32(&out[0], start);
        put_u32(&out[4], size);
        out_len = 8;
        break;
    }

    case BL_CMD_WRITE:
        if (len > BL_DATA_MAX || (len & 3)) {
            status = BL_ERR_LEN;
            break;
        }
        if ((addr & 3) || !in_app_area(addr, len)) {
            status = BL_ERR_ADDR;
            break;
        }
        flash_begin();
        for (uint8_t i = 0; i < len; i += 4) {
            uint32_t word = get_u32(&data[i]);
            if (word != 0xFFFFFFFFu) {      /* erased already */
                flash_program_word(addr + i, word);
            }
        }
        if (!flash_end() || memcmp((const void *)addr, data, len) != 0) {
            status = BL_ERR_FLASH;
        }
        break;

    case BL_CMD_READ:
        if (len > BL_DATA_MAX) {
            status = BL_ERR_LEN;
            break;
        }
        if (addr < FLASH_BASE_ADDR || addr > FLASH_END_ADDR ||
            len > FLASH_END_ADDR - addr) {
            status = BL_ERR_ADDR;
            break;
        }
        memcpy(out, (const void *)addr, len);
        out_len = len;
        break;

    case BL_CMD_CRC: {
        uint32_t n = get_u32(data);

        if (len < 4 || (n & 3)) {
            status = BL_ERR_LEN;
            break;
        }
        if ((addr & 3) || addr < FLASH_BASE_ADDR || addr > FLASH_END_ADDR ||
            n > FLASH_END_ADDR - addr) {
            status = BL_ERR_ADDR;
            break;
        }
        put_u32(out, crc_words(addr, n / 4, UINT32_MAX));
        out_len = 4;
        break;
    }

    case BL_CMD_BOOT:
        out[0] = app_valid();
        out_len = 1;
        reset_pending = true;
        break;

    default:
        status = BL_ERR_CMD;
        break;
    }

    reply[2] = status;
    reply[3] = out_len;
}

/* -------------------------------------------------------------------------- */
/* USB                                                                        */
/* -------------------------------------------------------------------------- */

static const struct usb_device_descriptor dev_descriptor = {
    .bLength            = USB_DT_DEVICE_SIZE,
    .bDescriptorType    = USB_DT_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = 0,
    .bDeviceSubClass    = 0,
    .bDeviceProtocol    = 0,
    .bMaxPacketSize0    = 64,
    .idVendor           = BOOTLOADER_VID,
    .idProduct          = BOOTLOADER_PID,
    .bcdDevice          = BOOTLOADER_VERSION,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1,
};

static const uint8_t hid_report_desc[] = {
    0x06, 0x00, 0xFF,   /* Usage Page (Vendor Defined 0xFF00) */
    0x09, 0x01,         /* Usage (0x01) */
    0xA1, 0x01,         /* Collection (Application) */
    0x15, 0x00,         /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,   /*   Logical Maximum (255) */
    0x75, 0x08,         /*   Report Size (8) */
    0x95, BL_REPORT_LEN, /*  Report Count (64) */
    0x09, 0x02,         /*   Usage (0x02): reply */
    0x81, 0x02,         /*   Input (Data, Var, Abs) */
    0x09, 0x03,         /*   Usage (0x03): request */
    0x91, 0x02,         /*   Output (Data, Var, Abs) */
    0xC0                /* End Collection */
};

static const struct {
    struct usb_hid_descriptor hid;
    struct {
        uint8_t bReportDescriptorType;
        uint16_t wDescriptorLength;
    } __attribute__((packed)) report;
} __attribute__((packed)) hid_function = {
    .hid = {
        .bLength         = sizeof(hid_function),
        .bDescriptorType = USB_HID_DT_HID,
        .bcdHID          = 0x0111,
        .bCountryCode    = 0,
        .bNumDescriptors = 1,
    },
    .report = {
        .bReportDescriptorType = USB_HID_DT_REPORT,
        .wDescriptorLength     = sizeof(hid_report_desc),
    },
};

static const struct usb_endpoint_descriptor hid_ep[] = { {
    .bLength          = USB_DT_ENDPOINT_SIZE,
    .bDescriptorType  = USB_DT_ENDPOINT,
    .bEndpointAddress = EP_IN,
    .bmAttributes     = USB_ENDPOINT_ATTR_INTERRUPT,
    .wMaxPacketSize   = BL_REPORT_LEN,
    .bInterval        = 1,
}, {
    .bLength          = USB_DT_ENDPOINT_SIZE,
    .bDescriptorType  = USB_DT_ENDPOINT,
    .bEndpointAddress = EP_OUT,
    .bmAttributes     = USB_ENDPOINT_ATTR_INTERRUPT,
    .wMaxPacketSize   = BL_REPORT_LEN,
    .bInterval        = 1,
} };

static const struct usb_interface_descriptor hid_iface = {
    .bLength            = USB_DT_INTERFACE_SIZE,
    .bDescriptorType    = USB_DT_INTERFACE,
    .bInterfaceNumber   = 0,
    .bAlternateSetting  = 0,
    .bNumEndpoints      = 2,
    .bInterfaceClass    = USB_CLASS_HID,
    .bInterfaceSubClass = USB_HID_SUBCLASS_NO,
    .bInterfaceProtocol = USB_HID_INTERFACE_PROTOCOL_NONE,
    .iInterface         = 0,
    .endpoint           = hid_ep,
    .extra              = &hid_function,
    .extralen           = sizeof(hid_function),
};

static const struct usb_interface interfaces[] = { {
    .num_altsetting = 1,
    .altsetting     = &hid_iface,
} };

static const struct usb_config_descriptor config_descriptor = {
    .bLength             = USB_DT_CONFIGURATION_SIZE,
    .bDescriptorType     = USB_DT_CONFIGURATION,
    .wTotalLength        = 0,
    .bNumInterfaces      = 1,
    .bConfigurationValue = 1,
    .iConfiguration      = 0,
    .bmAttributes        = 0x80,
    .bMaxPower           = 50,      /* 100 mA */
    .interface           = interfaces,
};

static char usb_serial[25];

static const char *usb_strings[] = {
    "Your Manufacturer",
    "Radio Head Bootloader",
    usb_serial,
};

static uint8_t control_buffer[128];
static usbd_device *usbdev;

static uint8_t request[BL_REPORT_LEN];
static volatile bool request_pending;

/* Same serial number as the application, so the update tool can tell which
 * board came back as the bootloader. */
static void set_serial(void)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t uid[3];

    desig_get_unique_id(uid);
    const uint32_t words[3] = { uid[2], uid[1], uid[0] };
    for (int w = 0; w < 3; w++) {
        for (int i = 0; i < 8; i++) {
            usb_serial[w * 8 + i] = hex[(words[w] >> (28 - 4 * i)) & 0xf];
        }
    }
    usb_serial[24] = '\0';
}

static enum usbd_request_return_codes
control_request(usbd_device *dev, struct usb_setup_data *req,
                uint8_t **buf, uint16_t *len,
                usbd_control_complete_callback *complete)
{
    (void)dev;
    (void)complete;

    if ((req->bmRequestType & USB_REQ_TYPE_TYPE) == USB_REQ_TYPE_STANDARD) {
        if (req->bRequest != USB_REQ_GET_DESCRIPTOR) {
            return USBD_REQ_NEXT_CALLBACK;
        }
        if ((req->wValue >> 8) == USB_HID_DT_REPORT) {
            *buf = (uint8_t *)hid_report_desc;
            if (*len > sizeof(hid_report_desc)) {
                *len = sizeof(hid_report_desc);
            }
            return USBD_REQ_HANDLED;
        }
        if ((req->wValue >> 8) == USB_HID_DT_HID) {
            *buf = (uint8_t *)&hid_function;
            if (*len > sizeof(hid_function)) {
                *len = sizeof(hid_function);
            }
            return USBD_REQ_HANDLED;
        }
        return USBD_REQ_NOTSUPP;
    }

    if ((req->bmRequestType & USB_REQ_TYPE_TYPE) == USB_REQ_TYPE_CLASS &&
        req->bRequest == USB_HID_REQ_TYPE_SET_IDLE) {
        return USBD_REQ_HANDLED;
    }
    return USBD_REQ_NOTSUPP;
}

static void out_callback(usbd_device *dev, uint8_t ep)
{
    memset(request, 0, sizeof(request));
    if (usbd_ep_read_packet(dev, ep, request, sizeof(request)) == 0) {
        return;
    }
    /* Hold off the next request until this one is answered. */
    usbd_ep_nak_set(dev, ep, 1);
    request_pending = true;
}

static void set_config(usbd_device *dev, uint16_t wValue)
{
    (void)wValue;

    usbd_ep_setup(dev, EP_IN, USB_ENDPOINT_ATTR_INTERRUPT, BL_REPORT_LEN, NULL);
    usbd_ep_setup(dev, EP_OUT, USB_ENDPOINT_ATTR_INTERRUPT, BL_REPORT_LEN,
                  out_callback);
    usbd_register_control_callback(dev,
        USB_REQ_TYPE_INTERFACE, USB_REQ_TYPE_RECIPIENT, control_request);
    request_pending = false;
}

/* -------------------------------------------------------------------------- */
/* MAIN                                                                       */
/* -------------------------------------------------------------------------- */

static volatile uint32_t systick_ms;

void sys_tick_handler(void)
{
    systick_ms++;
}

/* Runs usbd_poll() while waiting, so the host is still served. */
static void wait_ms(uint32_t ms)
{
    uint32_t start = systick_ms;

    while (systick_ms - start < ms) {
        usbd_poll(usbdev);
    }
}

static void hardware_setup(void)
{
    /* 25 MHz HSE -> 96 MHz SYSCLK, USB at 48 MHz (as the application). */
    rcc_clock_setup_pll(&rcc_hse_25mhz_3v3[RCC_CLOCK_3V3_96MHZ]);

    systick_set_clocksource(STK_CSR_CLKSOURCE_AHB);
    systick_set_reload(rcc_ahb_frequency / 1000 - 1);
    systick_clear();
    systick_interrupt_enable();
    systick_counter_enable();

    rcc_periph_clock_enable(RCC_GPIOA);
    rcc_periph_clock_enable(RCC_GPIOC);

    /* USB FS: PA11 = DM, PA12 = DP (AF10); fake VBUS on PA9. */
    gpio_mode_setup(GPIOA, GPIO_MODE_AF, GPIO_PUPD_NONE, GPIO11 | GPIO12);
    gpio_set_af(GPIOA, GPIO_AF10, GPIO11 | GPIO12);
    gpio_mode_setup(GPIOA, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO9);
    gpio_set(GPIOA, GPIO9);

    /* LED on PC13 (active low): blinks while in the bootloader. */
    gpio_mode_setup(GPIOC, GPIO_MODE_OUTPUT, GPIO_PUPD_NONE, GPIO13);
    gpio_set(GPIOC, GPIO13);
}

int main(void)
{
    if (BOOT_REQUEST[0] == BOOT_REQUEST_MAGIC &&
        BOOT_REQUEST[1] == ~BOOT_REQUEST_MAGIC) {
        stay_reason = BL_STAY_REQUEST;
    } else if (button_held()) {
        stay_reason = BL_STAY_BUTTON;
    } else if (app_valid()) {
        start_app();
    } else {
        stay_reason = BL_STAY_NO_APP;
    }
    BOOT_REQUEST[0] = 0;
    BOOT_REQUEST[1] = 0;

    hardware_setup();
    set_serial();

    rcc_periph_clock_enable(RCC_OTGFS);
    rcc_periph_reset_pulse(RST_OTGFS);
    usbdev = usbd_init(&otgfs_usb_driver, &dev_descriptor, &config_descriptor,
                       usb_strings, 3, control_buffer, sizeof(control_buffer));
    usbd_register_set_config_callback(usbdev, set_config);

    /* Fast blink: no usable application. Slow: asked or button. */
    const uint32_t blink_ms = stay_reason == BL_STAY_NO_APP ? 100 : 500;
    static uint8_t reply[BL_REPORT_LEN];

    while (1) {
        usbd_poll(usbdev);

        if ((systick_ms / blink_ms) & 1) {
            gpio_clear(GPIOC, GPIO13);
        } else {
            gpio_set(GPIOC, GPIO13);
        }

        if (!request_pending) {
            continue;
        }
        memset(reply, 0, sizeof(reply));
        reply[0] = request[0];
        reply[1] = request[1];
        handle_request(request, reply);

        while (!usb_in_ep_free(EP_IN)) {
            usbd_poll(usbdev);
        }
        usbd_ep_write_packet(usbdev, EP_IN, reply, sizeof(reply));
        request_pending = false;
        usbd_ep_nak_set(usbdev, EP_OUT, 0);

        if (reset_pending) {
            /* Let the reply go out, then drop off the bus long enough for
             * the host to notice before the application enumerates. */
            wait_ms(50);
            usbd_disconnect(usbdev, true);
            wait_ms(100);
            scb_reset_system();
        }
    }
}
