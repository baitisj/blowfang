/* hsenc.c: the headset microphone's road into sotto, without Bluetooth (docs/uv5rmini-headset.md,
 * step 1). A made-up talker is CVSD-coded as an HFP headset sends it, decoded by the Mini's own
 * CVSD decoder (bt/cvsd.c) and coded by the slim sotto 1200 encoder (the sotto submodule's
 * c/fixed/sotto_fx_slim.c, codebook in the module); mod/hsenc_core.h is the chain, shared with
 * the PC twin mod/host/hsenc_host.c, which must print the same "hs sf" and "hs end" lines.
 *
 * Lines: "hs start len=MS state=B ram=B", "hs sf NNN" + eight superframes in hex, "hs end sf=N
 * hash=XXXXXXXX", then "hs time blocks=N dec=MEAN/MAX slim=MEAN/MAX us load=P%" (the Mini's
 * half per 10 ms block, the decoder and the encoder apart; load = both against 10 ms, the
 * busiest block). Returns the number of superframes, or a negative number: -1 too little RAM,
 * -2 stopped from the cable.
 *
 * -D HS_MS=N: the talker's length (4000 by default; the simulator runs 200).
 * Nothing goes on the air, nothing is written to flash.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"
#include "hsenc_core.h"
#include "bt/cvsd.c"
#include "slim_small.h"  /* the small tables; the PC twin runs the plain ones, so the sim checks both */
#include "../../../c/fixed/sotto_fx_slim.c"
#include "../../../c/fixed/fx_tables.c"

#ifndef HS_MS
#define HS_MS 4000
#endif

static char *hs_line_sf(char *p, uint32_t first, const uint8_t *b, uint32_t n) {
  uint32_t k;
  p = mm_put(p, "hs sf ");
  if (first < 100) *p++ = '0';
  if (first < 10) *p++ = '0';
  p = mm_int(p, (int32_t)first);
  *p++ = ' ';
  for (k = 0; k < n; k++) p = mm_hex(p, b[k], 2);
  return p;
}

static char *hs_us(char *p, uint32_t sum_ticks, uint32_t blocks, uint32_t max_ticks) {
  p = mm_int(p, (int32_t)(sum_ticks * 100u / (blocks ? blocks : 1u)));
  *p++ = '/';
  return mm_int(p, (int32_t)(max_ticks * 100u));
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static hs_chain_t c;
  slim_enc_t *e = (slim_enc_t *)(void *)ram;
  uint8_t sf[SLIM_BYTES], line[8 * SLIM_BYTES];
  uint32_t blocks = HS_MS / 10u, b, in_line = 0;
  uint32_t t_dec = 0, t_slim = 0, max_dec = 0, max_slim = 0, max_both = 0;
  char t[224], *p;

  p = mm_put(t, "hs start len=");           /* (not "ms=": the simulator masks that as a time) */
  p = mm_int(p, HS_MS);
  p = mm_put(p, " state=");
  p = mm_int(p, (int32_t)slim_enc_bytes());
  p = mm_put(p, " ram=");
  mm_int(p, (int32_t)ram_len);
  api->say(t);
  if (slim_enc_bytes() > ram_len) return -1;

  hs_init(&c, e);
  for (b = 0; b < blocks + HS_TAIL; b++) {
    uint32_t t0, t1, t2;
    int got;
    if (api->poll()) return -2;
    hs_air(&c);                         /* the headset's side: not counted */
    t0 = api->ticks();
    hs_decode(&c);
    t1 = api->ticks();
    got = hs_slim(&c, e, sf);
    t2 = api->ticks();
    t_dec += t1 - t0;
    t_slim += t2 - t1;
    if (t1 - t0 > max_dec) max_dec = t1 - t0;
    if (t2 - t1 > max_slim) max_slim = t2 - t1;
    if (t2 - t0 > max_both) max_both = t2 - t0;
    if (!got) continue;
    memcpy(line + in_line * SLIM_BYTES, sf, SLIM_BYTES);
    if (++in_line == 8) {
      hs_line_sf(t, c.n_sf - 8, line, sizeof line);
      api->say(t);
      in_line = 0;
    }
  }
  if (in_line) {
    hs_line_sf(t, c.n_sf - in_line, line, in_line * SLIM_BYTES);
    api->say(t);
  }
  p = mm_put(t, "hs end sf=");
  p = mm_int(p, (int32_t)c.n_sf);
  p = mm_put(p, " hash=");
  mm_hex(p, c.hash, 8);
  api->say(t);
  p = mm_put(t, "hs time blocks=");
  p = mm_int(p, (int32_t)(blocks + HS_TAIL));
  p = mm_put(p, " dec=");
  p = hs_us(p, t_dec, blocks + HS_TAIL, max_dec);
  p = mm_put(p, " slim=");
  p = hs_us(p, t_slim, blocks + HS_TAIL, max_slim);
  p = mm_put(p, " us load=");
  p = mm_int(p, (int32_t)(max_both * 100u / 100u));    /* ticks of 100 us against 10 ms: % */
  mm_put(p, "%");
  api->say(t);
  return (int)c.n_sf;
}
