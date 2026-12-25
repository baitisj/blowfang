/* totprobe.c: does the radio itself hold the transmit timeout (image 16, PREF_TOT)? For the bench.
 *
 * One over on 440.850 MHz with the amplifier OFF (pa 0: only the chip's own leak), asking tx_on
 * for 130 s, AG7EW in Morse over and over until the image keys down. Nothing here ends the over.
 *
 *   tot set=2 s=30 on=0          the setting (15 s steps), its seconds, tx_on's answer
 *   tot down ms=30001 ids=11 r30=bff1
 *                                how long it was keyed, whole idents sent, receiving again
 *
 * Returns 0 when the over ended within 100 ms of the setting, else 1 (-2 stopped, -3 an older
 * image). Build with --level 8. SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../../../c/common/prefs.h"

#define TOT_HZ 440850000u
#define KEYED 0xC3FAu
#define CW_WORD 8260u                    /* 800 Hz on tone 1 */
#define CW_ON 0xBC00u
#define CW_UNIT_MS 40u
#define CW_N 52u

static const uint32_t CW_UNITS[2] = {
    0x5771771Du,
    0x0001DD11u,
};

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  uint32_t t0, ms, want, i, ids = 0;
  int tot, on, stop = 0;
  (void)ram;
  (void)ram_len;
  tot = api->level >= 8 ? api->setting(PREF_TOT, -1, 0) : -1;
  if (tot < 1) return -3;
  want = (uint32_t)tot * PREF_TOT_UNIT_S * 1000u;
  api->tune(TOT_HZ, 1);
  on = api->tx_on(130000, 0);
  t0 = api->ms();
  p = mm_int(mm_put(t, "tot set="), tot);
  p = mm_int(mm_put(p, " s="), (int32_t)(want / 1000u));
  mm_int(mm_put(p, " on="), on);
  api->say_q(t);
  if (on) return 1;
  api->fd_write(0x71, CW_WORD);
  while (!stop && api->fd_read(0x30) == KEYED) {
    for (i = 0; i < CW_N + 7u && !stop && api->fd_read(0x30) == KEYED; i++) {
      api->fd_write(0x70, i < CW_N && (CW_UNITS[i >> 5] >> (i & 31u) & 1u) ? CW_ON : 0);
      api->delay_us(CW_UNIT_MS * 1000u);
      stop = api->poll();
    }
    if (i >= CW_N) ids++;
  }
  ms = api->ms() - t0;
  api->tx_off();
  p = mm_int(mm_put(t, "tot down ms="), (int32_t)ms);
  p = mm_int(mm_put(p, " ids="), (int32_t)ids);
  mm_hex(mm_put(p, " r30="), api->fd_read(0x30), 4);
  api->say(t);
  return stop ? -2 : ms + 100u >= want && ms <= want + 100u ? 0 : 1;
}
