/* SPDX-License-Identifier: MIT
 * The Mini update core: the first 48 KB of app.bin, which the bootloader runs at 0x01E00100
 * (the app area is mapped at 0x01E00000; its first 0x100 bytes are the file table).
 *
 * RAM is 0x1000 up to the boot ROM's own variables at 0x2BDC0 (JieLi maskrom_stubs.ld
 * _MASK_MEM_BEGIN); the interrupt table at 0x2BF00 and the second bank, whose last 0x80 bytes
 * are the update hand-over record (UPDATA_BEG, sdk_ld.c), are never used for data.
 * JieLi's flash routines (.volatile_ram_code) go into .data, as in sdk_ld.c: the flash cannot
 * be read while it is being written. So do all constants but the strings: the compiler turns
 * switches in those routines into look-up tables, which would otherwise sit in the flash (the
 * simulator test caught spi_read_dma reading one with the flash controller suspended), and the
 * routines read the log and configuration flags. Its pin routines (.gpio_ram, in RAM there for speed) stay
 * in the flash here: nothing calls them while the flash is busy. The library code is built
 * with the far-call code model (-pi32v2-large-program), because a plain call reaches only
 * 2 MB and the RAM routines and the flash are 30 MB apart. */
/* The Makefile runs this file through the C preprocessor. CORE_TRIAL (with TRIAL_BASE and
 * BASE_BOOT_INFO_INIT) gives the trial build of trial.S: the same core further up in app.bin,
 * with a head for tools/mini_image.py and four bytes assembled for the other firmware's entry. */
ENTRY(_start)
MEMORY {
#ifdef CORE_TRIAL
  entry (rx) : ORIGIN = 0x01E00100, LENGTH = 4
  flash (rx) : ORIGIN = TRIAL_BASE, LENGTH = 0xC000
#else
  flash (rx) : ORIGIN = 0x01E00100, LENGTH = 0xBF00
#endif
  ram (rwx)  : ORIGIN = 0x00001000, LENGTH = 0x2ADC0
}
#ifdef CORE_TRIAL
base_boot_info_init = BASE_BOOT_INFO_INIT;
base_resume = 0x01E00104;
trial_base = TRIAL_BASE;
#endif
/* the boot ROM's entry that gives the flash back to its controller (maskrom_stubs.ld) */
sfc_resume = 0x1127d8;
/* vm.c compares their distance with 4096 for a return value nothing reads */
_SPI_CODE_START = 0;
_SPI_CODE_END = 0;
UPDATA_BEG = 0x2FF80;
SECTIONS {
#ifdef CORE_TRIAL
  .trial_magic : { KEEP(*(.trial_magic)) } > flash
  .trial_patch : AT(TRIAL_BASE + 4) { KEEP(*(.trial_patch)) } > entry
  .trial_head TRIAL_BASE + 8 : { KEEP(*(.trial_head)) } > flash
#endif
  .entry : { KEEP(*(.entry)) } > flash
  .text : {
    *(.text*)
    *(.update_code*) *(.bt_updata_ram_code*) *(.update_const*)
    *(.gpio_ram)
    *(.rodata.str*)
    . = ALIGN(4);
  } > flash
  .boot_info (NOLOAD) : ALIGN(4) { *(.boot_info) } > ram
  .data : ALIGN(4) {
    __data_start = .;
    *(.data_magic)
    *(.flushinv_icache)
    *(.volatile_ram_code)
    *(.os_critical_code)
    *(.rodata*)
    *(.data*)
    . = ALIGN(4);
    __data_end = .;
  } > ram AT> flash
  __data_load = LOADADDR(.data);
  .bss (NOLOAD) : ALIGN(4) {
    __bss_start = .;
    *(.bss*) *(.update_bss*) *(COMMON)
    . = ALIGN(4);
    __bss_end = .;
  } > ram
  __sstack_top = ORIGIN(ram) + LENGTH(ram) - 0x2000;
  __stack_top = ORIGIN(ram) + LENGTH(ram);
  ASSERT(__bss_end <= __sstack_top - 0x1000, "RAM: data + bss collide with the stacks")
  /DISCARD/ : { *(.comment) *(.note*) }
}
