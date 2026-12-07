/* hang.c: a module that never returns and never polls, to prove the way back: the watchdog
 * ends it after 4 s and the image comes up again, saying "mod hung" with this module's
 * serial. A test only.
 *
 * Built --level 3 -D HANG_KEYED_SIM (FOR THE SIMULATOR ONLY: it keys without identifying) it
 * hangs with the transmitter keyed and the amplifier at the image's most: the watchdog ends
 * that too, and the first thing the image does to the chip when it is back is PR0 low and the
 * chip's reset (system/rf.c rf_init).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"RAM MODULE", "HANG TEST", "WAIT 4 S", ""};
  volatile uint32_t n = 0;

  (void)ram, (void)ram_len;
  api->lines(text, 3);
#ifdef HANG_KEYED_SIM
  if (api->level < 3 || api->tx_on(10000, MM_TX_PA_MAX) != 0) return -1;
  api->say("hang: keyed, looping with no poll; the watchdog ends this");
#else
  api->say("hang: looping with no poll; the watchdog ends this");
#endif
  for (;;) n++;
}
