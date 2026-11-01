/*
 * SAROO MCU app (Keil target "App"): code in ITCM, data in DTCM, matching
 * the memory layout in ssmaster.uvprojx.
 */
MEMORY
{
	ITCM (rwx) : ORIGIN = 0x00000000, LENGTH = 64K
	DTCM (rw)  : ORIGIN = 0x20000000, LENGTH = 128K
}

ENTRY(Reset_Handler)

_estack = ORIGIN(DTCM) + LENGTH(DTCM);
_min_stack = 0x1000;

SECTIONS
{
	.isr_vector : {
		KEEP(*(.isr_vector))
	} > ITCM

	.text : {
		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.glue_7 .glue_7t .vfp11_veneer .v4_bx)
		. = ALIGN(4);
	} > ITCM

	.ARM.exidx : {
		*(.ARM.exidx* .gnu.linkonce.armexidx.*)
	} > ITCM

	_sidata = LOADADDR(.data);
	.data : {
		. = ALIGN(4);
		_sdata = .;
		*(.data .data.*)
		. = ALIGN(4);
		_edata = .;
	} > DTCM AT > ITCM

	.bss (NOLOAD) : {
		. = ALIGN(4);
		_sbss = .;
		*(.bss .bss.*)
		*(COMMON)
		. = ALIGN(4);
		_ebss = .;
	} > DTCM

	ASSERT(_ebss + _min_stack <= _estack, "DTCM overflow: no room for the main stack")
	ASSERT(LOADADDR(.data) + SIZEOF(.data) <= ORIGIN(ITCM) + LENGTH(ITCM),
	       "mcuapp.bin does not fit in the 64 KB ITCM")

	/DISCARD/ : {
		*(.ARM.attributes)
		*(.comment)
	}
}
