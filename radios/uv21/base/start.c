/* The UV-21 Pro base in C: the vector table, the reset handler and the stack probe.
 *
 * The bootloader starts the app at 0x08001000 with the first word as the stack top and the second
 * as the entry. .data is copied and .bss zeroed, then everything between the end of .bss and the
 * stack (less 128 bytes) is painted with STACK_PAINT, so stack_spare() can tell how much stack
 * was never touched since boot ("stk=" on the console).
 *
 * A fault (or any interrupt nobody handles) resets the MCU. The bootloader runs first after any
 * reset and takes command 42 in its first moments, so a base that faults can still be reflashed
 * with no hands (tools/uv21_kdh.py probe --wait-boot-s keeps sending command 42).
 *
 * SPDX-License-Identifier: MIT */
#include <stdint.h>

#include "base.h"
#include "hw.h"

#define STACK_PAINT 0xA5A5A5A5u
#define PAINT_MARGIN 128u

extern uint32_t _sidata, _sdata, _edata, _sbss, _ebss, _estack;
int main(void);

__attribute__((noreturn)) void base_reset_mcu(void) {
  __asm volatile("dsb");
  SCB_AIRCR = AIRCR_RESET;
  __asm volatile("dsb");
  for (;;) {
  }
}

__attribute__((noreturn)) void Reset(void) {
  uint32_t *s = &_sidata, *d = &_sdata;
  while (d < &_edata) *d++ = *s++;
  for (d = &_sbss; d < &_ebss; d++) *d = 0;
  uint32_t sp;
  __asm volatile("mov %0, sp" : "=r"(sp));
  for (d = &_ebss; (uint32_t)d < sp - PAINT_MARGIN; d++) *(volatile uint32_t *)d = STACK_PAINT;
  main();
  base_reset_mcu();
}

uint32_t stack_spare(void) {
  const volatile uint32_t *p = &_ebss;
  while (p < &_estack && *p == STACK_PAINT) p++;
  return (uint32_t)((uintptr_t)p - (uintptr_t)&_ebss);
}

void Fault(void) { base_reset_mcu(); }
void USART1(void);

typedef void (*vector_t)(void);
__attribute__((section(".vectors"), used)) const vector_t vectors[16 + 32] = {
  (vector_t)&_estack, Reset,
  Fault, Fault, Fault, Fault, Fault, 0, 0, 0, 0,   /* NMI, HardFault, MemManage, BusFault, UsageFault */
  Fault, Fault, 0, Fault, Fault,                   /* SVCall, DebugMon, PendSV, SysTick */
  [16 ... 16 + IRQ_USART1 - 1] = Fault,
  [16 + IRQ_USART1] = USART1,
  [16 + IRQ_USART1 + 1 ... 16 + 31] = Fault,
};
