/* hello.c: the first Mini RAM module. It says who it runs on, reads the RF chip's ID and
 * the level where the image listens, tries a register write the image must refuse, tunes to
 * the other band, draws on the glass (the image's text screen, then a colour block and a
 * strip of pixels), counts in a static, and returns 0x5AFE. About a second on the radio.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

static uint32_t runs = 41;                /* a static with a value: the module lives in RAM */
static uint16_t strip[32];                /* and one without */

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char *const text[4] = {"RAM MODULE", "HELLO", "M5M 1", "NO FLASH"};
  char t[96], *p;
  uint32_t t0 = api->ms();

  runs++;
  p = mm_put(t, "hello from a RAM module: abi ");
  p = mm_int(p, api->abi);
  p = mm_put(p, " level ");
  p = mm_int(p, api->level);
  p = mm_put(p, " ram ");
  p = mm_hex(p, (uint32_t)ram, 8);
  p = mm_put(p, " +");
  p = mm_int(p, (int32_t)ram_len);
  api->say(t);

  p = mm_put(t, "rf ");
  p = mm_hex(p, api->fd_read(0x00), 4);
  p = mm_put(p, " hz ");
  p = mm_int(p, (int32_t)api->rx_hz());
  p = mm_put(p, " rssi2 ");
  p = mm_int(p, mm_rssi2(api));
  p = mm_put(p, " keys ");
  p = mm_hex(p, api->keys(), 3);
  p = mm_put(p, " w30 ");
  p = mm_int(p, api->fd_write(0x30, 0xFFFF));   /* refused: -1 */
  if (api->level >= 2) {                        /* from image 5 on: the receiver armed again, 0 */
    p = mm_put(p, " w30rx ");
    p = mm_int(p, api->fd_write(0x30, 0x0200) | api->fd_write(0x30, 0xBFF1));
  }
  api->say(t);

  api->tune(162550000u, 1);                     /* the other band, and back when this returns */
  p = mm_put(t, "tuned 162550000 rssi2 ");
  p = mm_int(p, mm_rssi2(api));
  api->say(t);

  api->lines(text, 4);
  api->fill(0, 0, 128, 8, 0xF800);
  for (int i = 0; i < 32; i++) strip[i] = (uint16_t)(i << 11 | (31 - i));
  api->px_begin(48, 118, 32, 4);
  for (int y = 0; y < 4; y++) api->px_put(strip, 32);
  api->px_end();
  api->delay_us(20000);
  api->poll();

  p = mm_put(t, "runs ");
  p = mm_int(p, (int32_t)runs);
  p = mm_put(p, " took ");
  p = mm_int(p, (int32_t)(api->ms() - t0));
  p = mm_put(p, " ram0 ");
  p = mm_hex(p, ram[0], 2);
  api->say(t);
  return 0x5AFE;
}
