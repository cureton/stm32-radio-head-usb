#pragma once

#include <stdint.h>

/*
 * What the bootloader and the application agree on: flash layout, the
 * application image header, the RAM word that asks for the bootloader, and
 * the update protocol over HID. tools/fw_update.py mirrors these values.
 *
 * Flash (STM32F411CE, 512 KB):
 *   0x08000000  sector 0 (16 KB)     bootloader
 *   0x08004000  sectors 1-7 (496 KB) application
 *
 * The application starts with its vector table; APP_HEADER_OFFSET bytes in
 * is struct app_header, filled in after linking by tools/app_image.py.
 * The bootloader starts the application only if the header's CRC matches,
 * so an interrupted update leaves the board in the bootloader.
 */

#define FLASH_BASE_ADDR     0x08000000u
#define FLASH_TOTAL_SIZE    (512u * 1024u)
#define BOOTLOADER_SIZE     (16u * 1024u)
#define APP_START           (FLASH_BASE_ADDR + BOOTLOADER_SIZE)
#define APP_MAX_SIZE        (FLASH_TOTAL_SIZE - BOOTLOADER_SIZE)

#define RAM_BASE_ADDR       0x20000000u
#define RAM_TOTAL_SIZE      (128u * 1024u)

/* -------------------------------------------------------------------------- */
/* Application header                                                         */
/* -------------------------------------------------------------------------- */

#define APP_HEADER_OFFSET   0x200u      /* after the 428-byte vector table */
#define APP_HEADER_MAGIC    0x50414852u /* "RHAP" */
#define APP_HEADER_VERSION  1u

struct app_header {
    uint32_t magic;         /* APP_HEADER_MAGIC */
    uint32_t version;       /* APP_HEADER_VERSION */
    uint32_t size;          /* image bytes from APP_START, multiple of 4 */
    uint32_t crc;           /* see below */
    uint32_t reserved[4];   /* 0 */
};

/*
 * crc: the STM32 CRC unit (CRC-32/MPEG-2: polynomial 0x04C11DB7, initial
 * value 0xFFFFFFFF, no reflection, no final XOR) fed the image as
 * little-endian 32-bit words, with the crc field itself read as 0.
 */
#define APP_HEADER_CRC_WORD ((APP_HEADER_OFFSET + 12u) / 4u)

/* -------------------------------------------------------------------------- */
/* Boot request: two words at the top of RAM, kept out of both programs'     */
/* RAM by their linker scripts (ld/), and not cleared by a system reset.      */
/* -------------------------------------------------------------------------- */

#define BOOT_REQUEST_ADDR   (RAM_BASE_ADDR + RAM_TOTAL_SIZE - 16u)
#define BOOT_REQUEST_MAGIC  0xB007104Du

#define BOOT_REQUEST        ((volatile uint32_t *)BOOT_REQUEST_ADDR)

/* Set before a system reset to stay in the bootloader. */
static inline void boot_request_set(void)
{
    BOOT_REQUEST[0] = BOOT_REQUEST_MAGIC;
    BOOT_REQUEST[1] = ~BOOT_REQUEST_MAGIC;
}

/* -------------------------------------------------------------------------- */
/* USB                                                                        */
/* -------------------------------------------------------------------------- */

#define BOOTLOADER_VID      0x1209      /* pid.codes */
#define BOOTLOADER_PID      0x0003      /* placeholder, like the app's 0x0002 */

/*
 * Update protocol: one 64-byte HID report each way, no report IDs, on
 * interrupt endpoints 0x81 IN / 0x01 OUT. One command at a time: the host
 * sends a request and waits for the reply before the next.
 *
 * Request:  [0] cmd  [1] seq  [2] len  [3] 0  [4..7] addr (LE)  [8..63] data
 * Reply:    [0] cmd  [1] seq  [2] status  [3] len  [4..63] data
 */
#define BL_REPORT_LEN       64
#define BL_DATA_MAX         56      /* WRITE / READ bytes per report */

enum bl_cmd {
    BL_CMD_INFO  = 0x01,    /* reply: struct bl_info */
    BL_CMD_ERASE = 0x02,    /* erase the sector holding addr;
                             * reply: sector start, sector size (2 x u32) */
    BL_CMD_WRITE = 0x03,    /* program len bytes (multiple of 4) at addr */
    BL_CMD_READ  = 0x04,    /* reply: len bytes from addr */
    BL_CMD_CRC   = 0x05,    /* data[0..3] = length; reply: u32 CRC (as in
                             * the header, without the crc-field rule) */
    BL_CMD_BOOT  = 0x06,    /* reply, then reset into the application */
};

enum bl_status {
    BL_OK           = 0,
    BL_ERR_CMD      = 1,    /* unknown command */
    BL_ERR_ADDR     = 2,    /* outside the application area or unaligned */
    BL_ERR_LEN      = 3,
    BL_ERR_FLASH    = 4,    /* erase/program failed or read back wrong */
};

#define BL_PROTOCOL_VERSION 1

/* Why the bootloader is running (bl_info.stay_reason). */
enum bl_stay_reason {
    BL_STAY_REQUEST = 1,    /* the application asked (boot request) */
    BL_STAY_BUTTON  = 2,    /* PA0 held at reset */
    BL_STAY_NO_APP  = 3,    /* application header or CRC bad */
};

struct bl_info {
    uint16_t protocol;      /* BL_PROTOCOL_VERSION */
    uint16_t bootloader;    /* bootloader version, BCD */
    uint32_t app_start;
    uint32_t app_max_size;
    uint16_t data_max;      /* BL_DATA_MAX */
    uint8_t  app_valid;     /* header and CRC good now */
    uint8_t  stay_reason;
} __attribute__((packed));
