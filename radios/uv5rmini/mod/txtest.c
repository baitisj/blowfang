/* txtest.c: the transmit gate's rules (image 7, system/rf.c), FOR THE SIMULATOR ONLY: it keys
 * without identifying, so it never goes to a radio (the build wants -D TXTEST_SIM to say so).
 * The simulator's model of the chip fails the run on anything outside the gate's rules; this
 * module walks the gate's edges and says what it met:
 *
 *   tx out -1 -1 -1                       refused on 2 m, under 430 MHz and over 450 MHz
 *   tx a on=0 r30=c3fa r36=0022 w=-1 -1 -1 -1 -1 -1 -1 0 again=-2 down=1 after=bff1
 *                                         keyed with the amplifier off: the frequency, the
 *                                         state, the amplifier, the pins and the deviation
 *                                         refused, a tone taken, a second tx_on refused; down
 *                                         by itself at the 300 ms it asked, receiving again
 *   tx b on=0 r36=68d7 r33=0030 off r30=bff1 r36=0022 r33=0020
 *                                         the amplifier asked far too high: the image's most,
 *                                         which is the radio's own low-power bias from its
 *                                         calibration (0x68 in the simulator's), 0x20 without
 *   tx c on=0 hop=bff1 tune=bff1          a hop and a tune key down
 *   tx g on=0 w=0 0 0 -1 -1 r36=68d7 off=-1
 *                                         image 11: keyed at the most, the bias written lower,
 *                                         to 0 and back are taken; over the keyed pa, another
 *                                         gain byte, and any write once down are refused
 *   tx d tot=2 1 -1 max=1                 image 16: the transmit timeout (PREF_TOT) reads 30 s, is
 *                                         set to 15 s, refuses 0; 40 s asked: down at 15 s
 *   tx f most=68 bat=731 r40=34d0 r52=e123
 *                                         what the image says its most is, the battery, and the
 *                                         deviation and sub-audio registers after six overs:
 *                                         as the module set them before the first
 *   tx e keyed, returning                 and the image keys down behind a module that returns keyed
 *
 * With the battery under 6.31 V (the simulator's --batt-raw 580) the three overs that ask the
 * amplifier are refused, and nothing is touched: "tx b on=-3 r36=0022 r33=0020 off ...",
 * "tx c on=-3 ..." and "tx g on=-3 w=-1 -1 -1 -1 -1 r36=0022 off=-1"; the overs with pa 0 go as above.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "../../../c/common/prefs.h"

#ifndef TXTEST_SIM
#error "txtest keys without identifying: it is for the simulator (-D TXTEST_SIM), never for a radio"
#endif
#if MM_NEED_LEVEL < 8
#error "build with --level 8"
#endif

#define HZ 440850000u

static const mm_api_t *A;

static uint32_t down_ms(uint32_t most, uint32_t step_us) {
  uint32_t t0 = A->ms();
  while (A->fd_read(0x30) == 0xC3FA && A->ms() - t0 < most) A->delay_us(step_us);
  return A->ms() - t0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[112], *p;
  int r[8], on, again;
  uint32_t r30, r36, r33, dt;

  (void)ram;
  (void)ram_len;
  A = api;
  if (api->level < 4) return -1;

  api->tune(146520000u, 1);
  r[0] = api->tx_on(500, 0);
  api->tune(429987500u, 1);
  r[1] = api->tx_on(500, 0);
  api->tune(450012500u, 1);
  r[2] = api->tx_on(500, 0);
  p = mm_put(t, "tx out");
  for (int i = 0; i < 3; i++) p = mm_int(mm_put(p, " "), r[i]);
  api->say(t);

  api->tune(HZ, 1);
  api->fd_write(0x40, 0x34D0);              /* what keying changes: to be found again afterwards */
  api->fd_write(0x52, 0xE123);
  on = api->tx_on(300, 0);
  r30 = api->fd_read(0x30);
  r36 = api->fd_read(0x36);
  r[0] = api->fd_write(0x38, 0x1234);
  r[1] = api->fd_write(0x39, 0x0001);
  r[2] = api->fd_write(0x30, 0x0000);
  r[3] = api->fd_write(0x30, 0xBFF1);
  r[4] = api->fd_write(0x36, 0xFFFF);
  r[5] = api->fd_write(0x33, 0x0018);
  r[6] = api->fd_write(0x40, 0x3FFF);
  r[7] = api->fd_write(0x71, 8260);
  again = api->tx_on(300, 0);
  api->speaker(1);                          /* stays off while keyed */
  dt = down_ms(2000, 1000);
  p = mm_int(mm_put(t, "tx a on="), on);
  p = mm_hex(mm_put(p, " r30="), r30, 4);
  p = mm_hex(mm_put(p, " r36="), r36, 4);
  p = mm_put(p, " w=");
  for (int i = 0; i < 8; i++) p = mm_int(i ? mm_put(p, " ") : p, r[i]);
  p = mm_int(mm_put(p, " again="), again);
  p = mm_int(mm_put(p, " down="), dt >= 200 && dt <= 320);
  p = mm_hex(mm_put(p, " after="), api->fd_read(0x30), 4);
  api->say(t);
  api->fd_write(0x71, 0);

  on = api->tx_on(20000, 0x99);
  r36 = api->fd_read(0x36);
  r33 = api->fd_read(0x33) & 0x3838u;
  api->tx_off();
  p = mm_int(mm_put(t, "tx b on="), on);
  p = mm_hex(mm_put(p, " r36="), r36, 4);
  p = mm_hex(mm_put(p, " r33="), r33, 4);
  p = mm_hex(mm_put(p, " off r30="), api->fd_read(0x30), 4);
  p = mm_hex(mm_put(p, " r36="), api->fd_read(0x36), 4);
  p = mm_hex(mm_put(p, " r33="), api->fd_read(0x33) & 0x3838u, 4);
  api->say(t);

  on = api->tx_on(1000, 1);
  api->hop(HZ, 0);
  r30 = api->fd_read(0x30);
  api->tx_on(1000, 0);
  api->tune(HZ, 1);
  p = mm_int(mm_put(t, "tx c on="), on);
  p = mm_hex(mm_put(p, " hop="), r30, 4);
  p = mm_hex(mm_put(p, " tune="), api->fd_read(0x30), 4);
  api->say(t);

  /* image 11: keyed with the amplifier on, its bias may go down (an SSB envelope) and back up
     to the keyed pa, with the low power gain byte; above it, another gain byte, or not keyed:
     refused. "tx g on=0 w=0 0 0 -1 -1 r36=PPd7 off=-1" */
  {
    uint32_t pa = api->tx_pa_max();
    int w[5], off;
    on = api->tx_on(1000, pa);
    w[0] = api->fd_write(0x36, (uint16_t)(((pa / 2u) << 8) | 0xD7u));
    w[1] = api->fd_write(0x36, 0x00D7u);
    w[2] = api->fd_write(0x36, (uint16_t)((pa << 8) | 0xD7u));
    w[3] = api->fd_write(0x36, (uint16_t)(((pa + 1u) << 8) | 0xD7u));
    w[4] = api->fd_write(0x36, (uint16_t)((pa << 8) | 0xFFu));
    r36 = api->fd_read(0x36);
    api->tx_off();
    off = api->fd_write(0x36, 0x00D7u);
    p = mm_int(mm_put(t, "tx g on="), on);
    p = mm_put(p, " w=");
    for (int i = 0; i < 5; i++) p = mm_int(i ? mm_put(p, " ") : p, w[i]);
    p = mm_hex(mm_put(p, " r36="), r36, 4);
    p = mm_int(mm_put(p, " off="), off);
    api->say(t);
  }

  /* the transmit timeout: 30 s unless the owner changed it (nothing is stored here), set to
     15 s for this power-on, never off; 40 s asked is down at 15 s */
  p = mm_int(mm_put(t, "tx d tot="), api->setting(PREF_TOT, -1, 0));
  p = mm_int(mm_put(p, " "), api->setting(PREF_TOT, 1, 0));
  p = mm_int(mm_put(p, " "), api->setting(PREF_TOT, 0, 0));
  api->tx_on(40000, 0);
  dt = down_ms(20000, 10000);
  p = mm_int(mm_put(p, " max="), dt >= 14900 && dt <= 15020);
  api->say(t);

  p = mm_hex(mm_put(t, "tx f most="), api->tx_pa_max(), 2);
  p = mm_int(mm_put(p, " bat="), (int32_t)api->batt());
  p = mm_hex(mm_put(p, " r40="), api->fd_read(0x40), 4);
  p = mm_hex(mm_put(p, " r52="), api->fd_read(0x52), 4);
  api->say(t);

  api->tx_on(5000, 0);
  api->say("tx e keyed, returning");
  return 0x7E57;
}
