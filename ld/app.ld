/*
 * Application, started by the bootloader (common/boot_shared.h):
 * flash from 0x08004000 (after the 16 KB bootloader sector), and RAM short
 * of the top 16 bytes, which hold the boot request.
 */
MEMORY
{
	rom (rx)  : ORIGIN = 0x08004000, LENGTH = 512K - 16K
	ram (rwx) : ORIGIN = 0x20000000, LENGTH = 128K - 16
}

/* Vector table, then struct app_header at a fixed offset (APP_HEADER_OFFSET)
 * so the bootloader and tools/app_image.py can find it. */
SECTIONS
{
	.vectors : {
		KEEP(*(.vectors))
	} >rom
	.app_header ORIGIN(rom) + 0x200 : {
		KEEP(*(.app_header))
	} >rom
}
ASSERT(SIZEOF(.vectors) <= 0x200, "vector table overlaps the app header")
ASSERT(SIZEOF(.app_header) == 32, "app header missing or wrong size")

INCLUDE cortex-m-generic.ld
