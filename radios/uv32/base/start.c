/* The UV-32 base in C: the app's two-word header, the reset handler and the stack probe.
 *
 * The bootloader starts the app at 0x08001000 with the first word as the stack top and the second
 * as the entry. A Cortex-M0 has no vector table register, so every interrupt and fault stays the
 * bootloader's; the base enables none and runs with interrupts masked. .data is copied, .bss
 * zeroed, and the stack below the entry's own frames painted, so stack_spare() can tell how much
 * was never touched ("stk=" on the console).
 *
 * SPDX-License-Identifier: MIT */
#include <stdint.h>

#include "base.h"
#include "hw.h"

#define STACK_PAINT 0xA5A5A5A5u
#define PAINT_MARGIN 128u

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _sstack, _estack;
int main(void);

__attribute__((noreturn)) void base_reset_mcu(void) {
  SCB_AIRCR = AIRCR_RESET;
  for (;;) {
  }
}

__attribute__((noreturn)) void Reset(void) {
  __asm volatile("cpsid i");
  uint32_t *s = &_sidata, *d = &_sdata;
  while (d < &_edata) *d++ = *s++;
  for (d = &_sbss; d < &_ebss; d++) *d = 0;
  uint32_t sp;
  __asm volatile("mov %0, sp" : "=r"(sp));
  for (d = &_sstack; (uint32_t)d < sp - PAINT_MARGIN; d++) *(volatile uint32_t *)d = STACK_PAINT;
  main();
  base_reset_mcu();
}

uint32_t stack_spare(void) {
  const volatile uint32_t *p = &_sstack;
  while (p < &_estack && *p == STACK_PAINT) p++;
  return (uint32_t)((uintptr_t)p - (uintptr_t)&_sstack);
}

__attribute__((section(".vectors"), used)) static const void *const vectors[] = {
  &_estack, (void *)Reset,
};
