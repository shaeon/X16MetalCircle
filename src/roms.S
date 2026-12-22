/* roms.S - optional built-in X16 ROM. If roms/rom.bin existed at build time it
 * is embedded; otherwise the symbols are empty and rom.bin must be on the SD card. */
	.section .rodata
	.balign 16
	.global x16_rom_start
	.global x16_rom_end
x16_rom_start:
#ifdef HAVE_ROM
	.incbin "roms/rom.bin"
#endif
x16_rom_end:
