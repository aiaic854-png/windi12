OUTPUT_FORMAT(elf32-i386)
ENTRY(_start)
SECTIONS
{
	. = 0x8000;
	.text : { *(.text.start) *(.text .text.*) }
	.rodata : { *(.rodata .rodata.*) }
	.data : { *(.data .data.*) }
	__bss_start = .;
	.bss : { *(.bss .bss.*) *(COMMON) }
	__bss_end = .;
	ASSERT(__bss_end < 0x50000, "second stage is too big")
	/DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
