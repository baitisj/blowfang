/* SPDX-License-Identifier: MIT
 * Mini app image: code at 0x01E00100 (where the stock app.bin runs, flash mapped at
 * 0x01E00000), the app area ending before the voice prompts at internal 0x7C000.
 * RAM: data from 0x1000, stacks below the interrupt vector table at 0x2BF00; the update
 * hand-over record at 0x2FF88 and everything above 0x2BF00 stay untouched. */
ENTRY(_start)
MEMORY {
  flash (rx) : ORIGIN = 0x01E00100, LENGTH = 0x78F00
  ram (rwx)  : ORIGIN = 0x00001000, LENGTH = 0x2AF00
}
SECTIONS {
  .entry : { KEEP(*(.entry)) } > flash
  .text : { *(.text*) *(.rodata*) . = ALIGN(4); } > flash
  .data : ALIGN(4) { __data_start = .; *(.data*) . = ALIGN(4); __data_end = .; } > ram AT> flash
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4) { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > ram
  __sstack_top = ORIGIN(ram) + LENGTH(ram) - 0x2000;
  __stack_top = ORIGIN(ram) + LENGTH(ram);
  /* JieLi's update hand-over record: the top 0x80 bytes of the second RAM bank (sdk_ld.c) */
  UPDATA_BEG = 0x2FF80;
  ASSERT(__bss_end <= __sstack_top - 0x2000, "RAM: data + bss collide with the stacks")
}
