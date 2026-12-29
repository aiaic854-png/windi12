OUTPUT_FORMAT(elf64-x86-64)
ENTRY(_start)
PHDRS { text PT_LOAD FLAGS(5); ro PT_LOAD FLAGS(4); data PT_LOAD FLAGS(6); }
SECTIONS
{
	. = 0xffffffff80000000;
	.text : { *(.text.entry) *(.text .text.*) . = ALIGN(4096); __text_end = .; } :text
	.rodata : {
		*(.rodata .rodata.*)
		. = ALIGN(8); __extable_start = .; KEEP(*(.extable)) __extable_end = .;
		. = ALIGN(4096); __rodata_end = .;
	} :ro
	.data : { *(.data .data.*) } :data
	.bss : { *(.bss .bss.*) *(COMMON) . = ALIGN(4096); } :data
	__kernel_end = .;
	/DISCARD/ : { *(.note*) *(.comment) *(.eh_frame*) }
}
