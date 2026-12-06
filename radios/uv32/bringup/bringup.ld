/* the UV-32 bring-up image: the app area behind the KDH bootloader (0x08001000, 120 KB). RAM stays
   below 0x20001000, where the bootloader keeps its interrupt jump table (a Cortex-M0 has no vector
   table register); the stack runs down from 0x20002000, above that table. */
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08001000, LENGTH = 120K
  RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 4K
}
ENTRY(reset)
SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.comment) }
}
