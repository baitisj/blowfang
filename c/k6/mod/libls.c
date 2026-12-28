/* libls: list the K6's SPI module library (c/k6/k6_lib.h) with the modules' names, over the
   serial report and the upload's telemetry. The release plan's module list (Jeff 2026-11-13)
   shows the same names; this reads them on any image from level 5 (fl_read), before the core
   does:

     K6 MOD say LIB 3 code=5726 lvl=6 fl=01 EDTRIAL
     K6 MOD say LIB 9 code=3020 lvl=1 fl=03 PAGE
     K6 MOD say LIB 14 code=4182 lvl=1 fl=05 CARDS K6SC    (a deck, and the first 4 bytes that say
                                                            which: K6SC voice cells, K6HC help)
     K6 MOD say LIB 17 code=900 lvl=2 fl=01 -              (a module without a name)
     K6 MOD say LIB 18 code=9375 raw=14204 lvl=15 fl=09 DMR RX   (packed, KM_F_LZ4: code= is what
                                                            the slot holds, raw= the code unpacked)
     K6 MOD say LIB 20 BAD                                  (not an image)
     K6 MOD say LIB 21 UNREADABLE                           (the flash read was refused)
     K6 MOD say LIB used=6 of 32

   It reads the 32 slots' headers and name blocks (k6_lib.h), no tags, and writes nothing. A
   packed module's name is unpacked from the first bytes of its LZ4 block, as kl_info does it for
   the radio's own list (until 2026-12-28 every packed module came out as "-").
   Returns the slots used (an unreadable one isn't counted), -3 on an image below level 5. No
   libraries, no division, no writable statics. SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 5
#define K6_MODULE_OPT z
#include "../k6_mod.h"
#include "../k6_lib.h"
#include "../../common/lz4d.c"

K6_MODULE_NAME("LIBLS");

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

/* decimal without a divide */
static char *dec(char *p, uint32_t u) {
  static const uint32_t pw[] = {10000, 1000, 100, 10, 1};
  int i, started = 0;
  for (i = 0; i < 5; i++) {
    int d = 0;
    while (u >= pw[i]) u -= pw[i], d++;
    if (d || started || i == 4) *p++ = (char)('0' + d), started = 1;
  }
  return p;
}

static char *hex2(char *p, unsigned v) {
  static const char H[] = "0123456789abcdef";
  *p++ = H[(v >> 4) & 15];
  *p++ = H[v & 15];
  return p;
}

/* n characters at most, up to a NUL */
static char *text(char *p, const uint8_t *s, int n) {
  for (; n-- && *s; s++) *p++ = *s >= ' ' && *s <= '~' ? (char)*s : '?';
  return p;
}

int k6_main(const k6_api_t *api) {
  uint8_t h[KM_HDR + 32], c[4 + KL_NAME]; /* as much of a slot as kl_info reads */
  const uint8_t *b;                       /* its code's first bytes, unpacked */
  char ln[64], *p;
  int n, i, used = 0;
  if (api->level < 5) return -3;
  for (n = 0; n < KL_SLOTS; n++) {
    unsigned code, raw, blank = 1, ok;
    p = put(ln, "LIB ");
    p = dec(p, (uint32_t)n);
    if (api->fl_read(KL_SLOT_ADDR(n), h, sizeof h) < 0) {
      *put(p, " UNREADABLE") = 0;
      api->say(ln);
      continue;
    }
    for (i = 0; i < KM_HDR; i++) blank &= h[i] == 0xFF;
    if (blank) continue;
    used++;
    code = raw = (unsigned)h[4] | (unsigned)h[5] << 8;
    ok = h[0] == 'K' && h[1] == '6' && h[2] == 'M' && h[3] == KM_ABI && code &&
         KM_HDR + code + KM_TAG <= KL_SLOT_BYTES;
    b = h + KM_HDR;
    if (h[13] & KM_F_LZ4) {
      raw = code < 3 ? 0 : (unsigned)b[0] | (unsigned)b[1] << 8;
      for (i = 0; i < (int)sizeof c; i++) c[i] = 0;
      lz4d(b + 2, sizeof h - KM_HDR - 2, c, sizeof c); /* -1: it stops at c's end, which is enough */
      b = c;
    }
    if (!ok || !raw) {
      p = put(p, " BAD");
    } else {
      p = put(p, " code=");
      p = dec(p, code);
      if (h[13] & KM_F_LZ4) {
        p = put(p, " raw=");
        p = dec(p, raw);
      }
      p = put(p, " lvl=");
      p = dec(p, h[12]);
      p = put(p, " fl=");
      p = hex2(p, h[13]);
      *p++ = ' ';
      if (h[13] & KM_F_PAGE) {
        p = put(p, "PAGE");
      } else if (h[13] & KM_F_CARDS) {
        p = put(p, "CARDS ");
        p = text(p, b, 4);
      } else if (raw >= 4 + KL_NAME && b[0] == 'K' && b[1] == '6' && b[2] == 'N' && b[3] == 'M' && b[4]) {
        p = text(p, b + 4, KL_NAME);
      } else {
        *p++ = '-';
      }
    }
    *p = 0;
    api->say(ln);
  }
  p = put(ln, "LIB used=");
  p = dec(p, (uint32_t)used);
  p = put(p, " of ");
  p = dec(p, KL_SLOTS);
  *p = 0;
  api->say(ln);
  return used;
}
