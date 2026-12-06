/* the UV-32 dumper: page 0 of the app area (the bootloader starts the app at 0x08001000). The
   stack starts at 0x20002000, as WaveX's does: above the bootloader's interrupt jump table at
   0x20001000 (never used here: interrupts stay masked). SPDX-License-Identifier: MIT */
MEMORY
{
  FLASH (rx) : ORIGIN = 0x08001000, LENGTH = 1K
  RAM (rwx)  : ORIGIN = 0x20000000, LENGTH = 4K
}
ENTRY(reset)
SECTIONS
{
  .text : { KEEP(*(.vectors)) *(.text*) *(.rodata*) } > FLASH
  .bss (NOLOAD) : { *(.bss*) *(COMMON) } > RAM   /* crc and best: always set before they are read */
  /DISCARD/ : { *(.data*) *(.ARM.exidx*) *(.comment) }
}
