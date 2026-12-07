/* rssimon: the level the UV-21 Pro's RF chip reads on one frequency, over time, so a Pluto sending
   at a few gains can be read the same way on two images (the C base's radio check, stage E of the
   move to C: its levels within 2 dB of the Rust port's). Receive only: it tunes and reads REG_67,
   nothing else. It may run in the background of a runner job while the Pluto sends.
     RM_HZ   where it listens (default 440,850,000)
     RM_S    how long, 1-240 s (default 60)
   It reads every 10 ms and says the strongest read of each 100 ms:
     "rm start hz=N s=N", then "rm T L" (T ms since the start, L dBm, half-dB steps), then
     "rm done n=N max=L"
   and returns the number of lines. The radio listens on SURF's centre again after. MIT */
#include "uv21_mod.h"

#ifndef RM_HZ
#define RM_HZ 440850000
#endif
#ifndef RM_S
#define RM_S 60
#endif
#if RM_S < 1 || RM_S > 240
#error "RM_S: 1 to 240 seconds"
#endif

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char line[48], *p;
  int n = 0, top = -400;
  (void)ram;
  (void)ram_len;
  api->tune((uint32_t)RM_HZ, 1);
  p = um_put(line, "rm start hz=");
  p = um_int(p, (int32_t)RM_HZ);
  p = um_put(p, " s=");
  um_int(p, RM_S);
  api->say(line);
  uint32_t t0 = api->ms();
  for (uint32_t t = 0; t < (uint32_t)RM_S * 1000u; t = api->ms() - t0) {
    int best = -400;
    for (int i = 0; i < 10; i++) {
      int r = um_rssi2(api);
      if (r > best) best = r;
      api->delay_us(10000u);
    }
    if (best > top) top = best;
    p = um_put(line, "rm ");
    p = um_int(p, (int32_t)t);
    p = um_put(p, " ");
    um_half_db(p, best);
    api->say(line);
    n++;
  }
  api->tune(api->rx_hz(), 1);
  p = um_put(line, "rm done n=");
  p = um_int(p, n);
  p = um_put(p, " max=");
  um_half_db(p, top);
  api->say(line);
  return n;
}
