/* hang.c: a module that never returns and never polls, to prove the way back: the watchdog
 * ends it after 4 s and the image comes up again, saying "mod hung" with this module's
 * serial. A test only.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"RAM MODULE", "HANG TEST", "WAIT 4 S", ""};
  volatile uint32_t n = 0;

  (void)ram, (void)ram_len;
  api->lines(text, 3);
  api->say("hang: looping with no poll; the watchdog ends this");
  for (;;) n++;
}
