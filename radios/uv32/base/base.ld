/* The UV-32 base in C: the app area the bootloader starts (0x08001000, 120 KB) and the 16 KB of
   RAM. The bootloader keeps a table of interrupt jumps at 0x20001000-0x2000100F (a Cortex-M0 has
   no vector table register, so an app's handlers go through it); the base uses no interrupt yet
   and leaves those 16 bytes alone: the stack is the 4 KB below them, .data and .bss sit above.
   The stack top passes the bootloader's check, (SP & 0x2FFE0000) == 0x20000000. MIT */
MEMORY
{
  FLASH (rx)  : ORIGIN = 0x08001000, LENGTH = 120K
  STACK (rw)  : ORIGIN = 0x20000000, LENGTH = 4K
  RAM (rwx)   : ORIGIN = 0x20001010, LENGTH = 12K - 16
}
ENTRY(Reset)
_sstack = ORIGIN(STACK);
_estack = ORIGIN(STACK) + LENGTH(STACK);
SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) . = ALIGN(4); } > FLASH
  .data : { _sdata = .; *(.data*) . = ALIGN(4); _edata = .; } > RAM AT > FLASH
  _sidata = LOADADDR(.data);
  .bss (NOLOAD) : { _sbss = .; *(.bss*) *(COMMON) . = ALIGN(4); _ebss = .; } > RAM
  /DISCARD/ : { *(.ARM.exidx*) *(.comment) }
}
