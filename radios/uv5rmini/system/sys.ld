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
sys_head = SYSTEM_BASE;      /* main.c reads the build's CRC from the head for its report */
SECTIONS {
  .entry : { KEEP(*(.entry)) } > flash
  .text : {
    __text_start = .;
    *(.text*)
    *(.gpio_ram)
    *(.rodata*)
    /* JieLi's controller (system/bt.c, image 8) names its sections by part and kind, as its own
       linker scripts place them (include_lib/btctrler/btctler_lib_text.ld): code and constants
       in flash, the TWS tables empty */
    *(.*_code)
    *(.*_code.*)
    *(.*_const)
    *(.bredr_irq)
    *(.system.*.text)
    . = ALIGN(4);
    tws_func_stub_begin = .;
    KEEP(*(.tws_func_stub))
    tws_func_stub_end = .;
    tws_sync_call_begin = .;
    KEEP(*(.tws_sync_call))
    tws_sync_call_end = .;
    tws_sync_channel_begin = .;
    KEEP(*(.tws_sync_channel.*))
    tws_sync_channel_end = .;
    . = ALIGN(4);
    __text_end = .;
  } > flash
  /* .ram_text.*: code that runs from RAM (system/Makefile ENC_RAM, the encoder's hottest functions) */
  .data : ALIGN(4) { __data_start = .; *(.data*) *(.*_data) *(.ram_text*) . = ALIGN(4); __data_end = .; } > ram AT> flash
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4) {
    __bss_start = .;
    /* JieLi's classic baseband reaches its frames as 16-bit offsets above bd_base (the address
       bredr_bd_init writes to 0x1CFC44; link_inquiry_scan_try_timeout_enable asserts when a
       bt_malloc frame lies below it or 64 KB past it). So bd_base goes first and the heap and
       every other buffer after it (2026-12-08: bt_heap below bd_base = rc -202 at scan enable) */
    *(.bd_base)
    *(.bss*)
    *(COMMON)
    *(.*_bss)
    *(.bredr_rxtx_bulk)
    *(.bredr_tx_bulk)
    *(.bredr_rx_bulk)
    . = ALIGN(4);
    __bss_end = .;
  } > ram
  __sstack_top = ORIGIN(ram) + LENGTH(ram) - 0x2000;
  __stack_top = ORIGIN(ram) + LENGTH(ram);
  /* the RAM arena for modules (mod/mm_arena.h) lies between the image's own RAM and the stacks */
  ASSERT(__bss_end <= MM_ARENA, "RAM: data + bss reach into the module arena")
  ASSERT(DEFINED(bd_base) ? __bss_end - bd_base <= 0x10000 : 1, "RAM: classic baseband buffers past 64 KB above bd_base")
  ASSERT(MM_ARENA + MM_ARENA_SIZE <= __sstack_top - 0x2000, "RAM: the module arena collides with the stacks")
  /DISCARD/ : { *(.comment) *(.note*) }
}
