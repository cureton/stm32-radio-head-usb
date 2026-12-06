#include "boot_shared.h"

/*
 * The bootloader checks this before starting the application. size and crc
 * are filled in after linking by tools/app_image.py (POST_LINK in the
 * Makefile); ld/app.ld places it APP_HEADER_OFFSET bytes into the image.
 */
__attribute__((section(".app_header"), used))
const struct app_header app_header = {
    .magic   = APP_HEADER_MAGIC,
    .version = APP_HEADER_VERSION,
};
