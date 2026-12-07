/* The UV-21 Pro base in C: the app area the bootloader starts (0x08001000, 60 KB; it refuses
   anything from offset 0xF000 up) and the 16 KB of RAM, the stack at its top. MIT */
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08001000, LENGTH = 60K
  RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 16K
}
ENTRY(Reset)
_estack = ORIGIN(RAM) + LENGTH(RAM);
SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.comment) }
}
