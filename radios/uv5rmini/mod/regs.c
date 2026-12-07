/* regs.c: the RF chip's registers as the image left them, read only: every register 0x00
 * to 0x7F, sixteen a line ("rg AA: xxxx ..."), then the level, noise and glitch readings ten
 * times ("lv ..."). With -D RG_RETUNE it then tunes to where the image listens again (the
 * image's own tune: idle, the frequency, receive) and says it all a second time, so that
 * what a fresh tune changes shows: the automatic gain's place above all (register 0x7E).
 * Returns the count of registers that differ between the two readings, 0 without the retune.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

static uint16_t first[128];

static void levels(const mm_api_t *api) {
  char t[96], *p;

  for (int k = 0; k < 10; k++) {
    api->delay_us(100000);
    p = mm_put(t, "lv ");
    p = mm_hex(p, api->fd_read(0x67) & 0x1FFu, 3);
    p = mm_put(p, " no ");
    p = mm_hex(p, api->fd_read(0x65) & 0x7Fu, 2);
    p = mm_put(p, " gl ");
    p = mm_hex(p, api->fd_read(0x63) & 0xFFu, 2);
    p = mm_put(p, " 7e ");
    p = mm_hex(p, api->fd_read(0x7E), 4);
    p = mm_put(p, " 62 ");
    p = mm_hex(p, api->fd_read(0x62), 4);
    api->say(t);
    api->poll();
  }
}

static int dump(const mm_api_t *api, int second) {
  char t[96], *p;
  int differ = 0;

  for (int a = 0; a < 128; a += 16) {
    p = mm_put(t, "rg ");
    p = mm_hex(p, (uint32_t)a, 2);
    *p++ = ':';
    for (int k = 0; k < 16; k++) {
      uint16_t v = api->fd_read((uint8_t)(a + k));
      if (second && v != first[a + k]) differ++;
      if (!second) first[a + k] = v;
      *p++ = ' ';
      p = mm_hex(p, v, 4);
    }
    api->say(t);
    api->poll();
  }
  levels(api);
  return differ;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"REGISTERS", "READ ONLY", "", ""};
  int differ = 0;

  (void)ram;
  (void)ram_len;
  api->lines(text, 2);
  api->say("regs: as the image left them");
  dump(api, 0);
#ifdef RG_RETUNE
  api->tune(api->rx_hz(), 1);
  api->say("regs: after a fresh tune");
  differ = dump(api, 1);
#endif
  return differ;
}
