/*
 * Bootloader: flash sector 0 (16 KB), RAM short of the top 16 bytes, which
 * hold the boot request (common/boot_shared.h).
 */
MEMORY
{
	rom (rx)  : ORIGIN = 0x08000000, LENGTH = 16K
	ram (rwx) : ORIGIN = 0x20000000, LENGTH = 128K - 16
}

INCLUDE cortex-m-generic.ld
