/* mm_crt.c: a Mini RAM module's entry. The image's loader calls mm_entry with its table of
 * calls; this clears the module's statics and the rest of the arena, and hands that rest to mm_main.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

extern uint8_t __mm_bss_start[], __mm_bss_end[];

int mm_entry(const mm_api_t *api) {
  uint8_t *end = __mm_bss_end;

  if (api->abi != MM_ABI || (uint32_t)end > api->arena_end)
    return -101;                          /* not this table, or no room for the statics */
  /* the statics and all the arena behind them, a word at a time (both ends are 8-aligned) */
  for (uint32_t *p = (uint32_t *)(void *)__mm_bss_start; (uint32_t)p < api->arena_end; p++) *p = 0;
  return mm_main(api, end, api->arena_end - (uint32_t)end);
}
