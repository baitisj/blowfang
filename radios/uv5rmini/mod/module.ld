/* SPDX-License-Identifier: MIT
 * A UV-5R Mini RAM module (mini_mod.h): linked where the system image's loader puts it. The
 * image is a 16-byte header, then everything up to __mm_image_end (code, constants, statics
 * with a value), then the 8-byte tag; the statics without a value start behind the tag.
 * tools/mini_mod.py runs this file through the C preprocessor with MM_ARENA and
 * MM_ARENA_SIZE from mini_mod.h. JieLi's archives (mini_mod.py --jl-lib) name their sections by
 * part and kind (.bt_rf_code, .ble_ll_const, .ble_ll_data, .ble_ll_bss ...): they go with ours. */
#include "mm_arena.h"
ENTRY(mm_entry)
MEMORY {
  arena (rwx) : ORIGIN = MM_ARENA + 16, LENGTH = MM_ARENA_SIZE - 16
}
SECTIONS {
  .text : {
    __mm_image_start = .;
    *(.text*)
    *(.rodata*)
    *(.*_code)
    *(.*_const)
    . = ALIGN(4);
    *(.data*)
    *(.*_data)
    . = ALIGN(8);
    __mm_image_end = .;
  } > arena
  .bss (NOLOAD) : {
    . += 8;                               /* the tag */
    . = ALIGN(8);
    __mm_bss_start = .;
    *(.bss*)
    *(.*_bss)
    *(.*_mem)
    *(COMMON)
    . = ALIGN(8);
    __mm_bss_end = .;
  } > arena
  /DISCARD/ : { *(.comment) *(.note*) }
}
