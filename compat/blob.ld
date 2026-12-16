/* One position-independent image starting at the header. Everything is
 * hidden and reached PC-relative or through GOTOFF, so the image needs
 * no relocations; the Makefile checks that. */
SECTIONS {
	. = 0;
	.blob : {
		*(.ishhdr)
		*(.text .text.*)
		*(.rodata .rodata.*)
		*(.data .data.*)
		*(.got) *(.got.plt) *(.igot.plt)
		. = ALIGN(16);
	}
	.bss : { *(.bss .bss.*) *(COMMON) }
	__ish_blob_end = .;
	/DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.dynsym) *(.dynstr) *(.hash) *(.gnu.hash) *(.note.gnu.build-id) }
}
