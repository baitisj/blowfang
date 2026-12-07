/* mm_crt.c: a Mini RAM module's entry. The image's loader calls mm_entry with its table of
 * calls; this clears the module's statics and the rest of the arena, and hands that rest to mm_main.
 * Built with -D MM_KEEP_ARENA only the statics are cleared: the rest of the arena is as the
 * module before it left it, which is how one module leaves a word for the next (the image
 * does not touch the arena between two modules: a load only writes the new image's bytes).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

extern uint8_t __mm_bss_start[], __mm_bss_end[];

int mm_entry(const mm_api_t *api) {
  uint8_t *end = __mm_bss_end;

  if (api->abi != MM_ABI || (uint32_t)end > api->arena_end)
    return -101;                          /* not this table, or no room for the statics */
  if (api->level < MM_NEED_LEVEL)
    return -102;                          /* the image is older than the calls this module makes */
  /* the statics and all the arena behind them, a word at a time (both ends are 8-aligned) */
#ifdef MM_KEEP_ARENA
  for (uint32_t *p = (uint32_t *)(void *)__mm_bss_start; p < (uint32_t *)(void *)end; p++) *p = 0;
#else
  for (uint32_t *p = (uint32_t *)(void *)__mm_bss_start; (uint32_t)p < api->arena_end; p++) *p = 0;
#endif
  return mm_main(api, end, api->arena_end - (uint32_t)end);
}
