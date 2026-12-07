/* SPDX-License-Identifier: MIT
 * A BLOWFANG system image for the Mini: it lies behind the update core, which checks its
 * 16-byte head ("BFSY", entry, size, two checksums; tools/mini_image.py system --body) and
 * jumps to the first byte after it. The Makefile runs this file through the C preprocessor
 * with SYSTEM_BASE: 0x01E0C000 behind the core at the entry, 0x01E4C000 behind the trial core.
 * RAM as the core uses it; the update hand-over record at 0x2FF80 stays untouched. */
#include "../mod/mm_arena.h"
ENTRY(_start)
MEMORY {
  flash (rx) : ORIGIN = SYSTEM_BASE + 16, LENGTH = SYSTEM_END - SYSTEM_BASE - 16
  ram (rwx)  : ORIGIN = 0x00001000, LENGTH = 0x2ADC0
}
UPDATA_BEG = 0x2FF80;
SECTIONS {
  .entry : { KEEP(*(.entry)) } > flash
  .text : {
    *(.text*)
    *(.gpio_ram)
    *(.rodata*)
    . = ALIGN(4);
  } > flash
  .data : ALIGN(4) { __data_start = .; *(.data*) . = ALIGN(4); __data_end = .; } > ram AT> flash
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4) { __bss_start = .; *(.bss*) *(COMMON) . = ALIGN(4); __bss_end = .; } > ram
  __sstack_top = ORIGIN(ram) + LENGTH(ram) - 0x2000;
  __stack_top = ORIGIN(ram) + LENGTH(ram);
  /* the RAM arena for modules (mod/mm_arena.h) lies between the image's own RAM and the stacks */
  ASSERT(__bss_end <= MM_ARENA, "RAM: data + bss reach into the module arena")
  ASSERT(MM_ARENA + MM_ARENA_SIZE <= __sstack_top - 0x2000, "RAM: the module arena collides with the stacks")
  /DISCARD/ : { *(.comment) *(.note*) }
}
