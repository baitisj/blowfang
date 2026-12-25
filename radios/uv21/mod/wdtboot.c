/* wdtboot: reboot the UV-21 Pro with no hands (clk120.c's deadman, short). Starts the independent
   watchdog (WDT) at LICK / 256 with 256 counts, about 1.6 s, and returns: the base never feeds it,
   so the radio resets and boots its image afresh. For a radio whose state went odd (2026-12-25: the
   console garbling uploads). Returns 0. SPDX-License-Identifier: MIT */
#include "uv21_mod.h"

#define WDT 0x40003000u
#define REG(a) (*(volatile uint32_t *)(a))

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  (void)ram;
  (void)ram_len;
  REG(WDT) = 0x5555;                 /* unlock DIV and RLD */
  REG(WDT + 0x04) = 6;               /* LICK / 256 */
  REG(WDT + 0x08) = 0x100;           /* 256 counts: ~1.6 s at 40 kHz */
  for (uint32_t i = 0; i < 2000000u && (REG(WDT + 0x0C) & 3u); i++) {}
  REG(WDT) = 0xCCCC;                 /* on: the reset follows this module's end */
  api->say("wdtboot: the radio resets in about 1.6 s");
  return 0;
}
