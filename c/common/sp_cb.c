/* sp_cb: the decoder's shape codebook in the K6's SPI flash (see sp_cb.h).
   SPDX-License-Identifier: MIT */
#include <string.h>
#include "sp_cb.h"
#include "../fixed/fx.h"
#include "../fixed/fx_tables.h"

#define VEC_BYTES (FX_CBW * 2)
#if !defined(FX_CB_SPI) || defined(SP_CB_INSTALL)
#define HAVE_TABLE 1
#endif
#if defined(FX_CB_SPI) && !defined(SP_CB_INSTALL) && !defined(SP_CB_CRC)
#error "an FX_CB_SPI build without the table needs -DSP_CB_CRC=0x... (tools/k6_build.sh sets it)"
#endif

static int ready = -1;              /* the last check's result; > 0: the decoder may read */
static uint32_t reads;

uint32_t sp_cb_crc32(uint32_t crc, const uint8_t *p, unsigned n) {
  int k;
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    for (k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

/* Shared with sp_vlr.c only in the builds that use them there: the others keep them to this
   file, so the compiler can fold them into make_header and sp_cb_check (the one-codebook images
   would be about 90 B bigger otherwise) */
#if defined(FX_CB_SPI) && !defined(SP_VLR)
#define SP_SEAL static
#else
#define SP_SEAL
#endif
#ifndef VLR_CB_SPI
#define SP_ASSET static
#else
#define SP_ASSET
#endif

SP_SEAL void sp_asset_seal(uint8_t h[SP_CB_HDR], uint32_t crc) {
  sp_asset_put32(h + 24, crc);
  sp_asset_put32(h + 28, sp_cb_crc32(0, h, 28));
}

#if defined(FX_CB_SPI) || defined(VLR_CB_SPI)
static uint32_t get32(const uint8_t *p) {
  return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* one 32-byte buffer: the header in flash, then the body a piece at a time */
SP_ASSET int sp_asset_check(uint32_t addr, const uint8_t want[SP_CB_HDR], uint32_t len) {
  uint8_t b[SP_CB_HDR];
  uint32_t off, crc = 0, body = get32(want + 24);
  sp_flash_read(addr, b, SP_CB_HDR);
  if (memcmp(b, want, 4)) return SP_CB_NONE;
  if (get32(b + 28) != sp_cb_crc32(0, b, 28) || memcmp(b, want, 24)) return SP_CB_BAD_HDR;
  if (get32(b + 24) != body) return SP_CB_WRONG;
  for (off = 0; off < len; off += sizeof b) {
    unsigned n = len - off < sizeof b ? (unsigned)(len - off) : (unsigned)sizeof b;
    sp_flash_read(addr + SP_CB_HDR + off, b, n);
    crc = sp_cb_crc32(crc, b, n);
  }
  return crc == body ? SP_CB_OK : SP_CB_BAD_CRC;
}
#endif

#if (defined(FX_CB_SPI) && defined(SP_CB_INSTALL)) || (defined(VLR_CB_SPI) && defined(SP_VLR_INSTALL))
SP_ASSET void sp_asset_install(uint32_t addr, const uint8_t hdr[SP_CB_HDR], uint32_t len,
                      void (*read)(uint32_t off, uint8_t *out, unsigned n)) {
  uint8_t b[64];
  uint32_t end = addr + SP_CB_HDR + len, a, off;
  for (a = addr; a < end; a += 4096) sp_flash_erase4k(a);
  sp_flash_write(addr, hdr, SP_CB_HDR);
  for (off = 0; off < len;) {
    uint32_t at = addr + SP_CB_HDR + off;
    unsigned n = (unsigned)sizeof b, room = 256 - (unsigned)(at & 255);
    if (n > room) n = room;
    if (n > len - off) n = (unsigned)(len - off);
    read(off, b, n);
    sp_flash_write(at, b, n);
    off += n;
  }
}
#endif

static uint32_t table_bytes(void) {
  uint32_t n = 0;
  int s;
  for (s = 0; s < fx_cb_stages; s++) n += (uint32_t)VEC_BYTES << fx_cb_bits[s];
  return n;
}

#ifdef FX_CB_SPI
/* the first vector of stage s, counted over all stages */
static uint32_t stage_base(int s) {
  uint32_t v = 0;
  int i;
  for (i = 0; i < s; i++) v += 1u << fx_cb_bits[i];
  return v;
}
#endif

int sp_cb_mode(void) {
#if !defined(FX_CB_SPI)
  return SP_CB_MODE_TABLE;
#elif defined(SP_CB_INSTALL)
  return SP_CB_MODE_INSTALL;
#else
  return SP_CB_MODE_SPI;
#endif
}

int sp_cb_ready(void) {
#ifdef FX_CB_SPI
  return ready > 0;
#else
  return 1;
#endif
}

uint32_t sp_cb_reads(void) { return reads; }

#ifdef HAVE_TABLE
/* n bytes of the table from byte off, little-endian as the image holds them */
static void table_read(uint32_t off, uint8_t *out, unsigned n) {
  while (n--) {
    uint32_t w = off >> 1, s = 0, per;
    for (;;) {
      per = (uint32_t)FX_CBW << fx_cb_bits[s];
      if (w < per) break;
      w -= per, s++;
    }
    *out++ = (uint8_t)((uint16_t)fx_cb[s][w] >> (8 * (off & 1)));
    off++;
  }
}

static uint32_t table_crc(void) {
  static uint32_t crc;
  static int have;
  if (!have) {
    uint8_t b[64];
    uint32_t off, len = table_bytes();
    for (off = 0, crc = 0; off < len; off += sizeof b) {
      unsigned n = len - off < sizeof b ? (unsigned)(len - off) : (unsigned)sizeof b;
      table_read(off, b, n);
      crc = sp_cb_crc32(crc, b, n);
    }
    have = 1;
  }
  return crc;
}
#endif

uint32_t sp_cb_expected(void) {
#ifdef HAVE_TABLE
  return table_crc();
#else
  return (uint32_t)(SP_CB_CRC);
#endif
}

static void make_header(uint8_t h[SP_CB_HDR], uint32_t crc) {
  int s;
  memset(h, 0, SP_CB_HDR);
  h[0] = 'K', h[1] = '6', h[2] = 'C', h[3] = 'B';
  sp_asset_put16(h + 4, SP_CB_VERSION);
  sp_asset_put16(h + 6, VEC_BYTES);
  sp_asset_put32(h + 8, table_bytes());
  h[12] = (uint8_t)fx_cb_stages;
  for (s = 0; s < fx_cb_stages && s < 8; s++) h[13 + s] = (uint8_t)fx_cb_bits[s];
  sp_asset_seal(h, crc);
}

int sp_cb_header(uint8_t hdr[SP_CB_HDR]) {
#ifdef HAVE_TABLE
  make_header(hdr, table_crc());
  return 1;
#else
  memset(hdr, 0, SP_CB_HDR);
  return 0;
#endif
}

uint32_t sp_cb_table_bytes(void) { return table_bytes(); }

unsigned sp_cb_table(uint32_t off, uint8_t *out, unsigned n) {
#ifdef HAVE_TABLE
  table_read(off, out, n);
  return n;
#else
  (void)off, (void)out, (void)n;
  return 0;
#endif
}

int sp_cb_check(void) {
#ifdef FX_CB_SPI
  uint8_t want[SP_CB_HDR];
  make_header(want, sp_cb_expected());
  return ready = sp_asset_check(SP_CB_ADDR, want, table_bytes());
#else
  return ready = SP_CB_OK;
#endif
}

#if defined(FX_CB_SPI) && defined(SP_CB_INSTALL)
/* write the header and the table */
static void install(void) {
  uint8_t h[SP_CB_HDR];
  make_header(h, table_crc());
  sp_asset_install(SP_CB_ADDR, h, table_bytes(), table_read);
}
#endif

int sp_cb_setup(void) {
  int r = sp_cb_check();
#if defined(FX_CB_SPI) && defined(SP_CB_INSTALL)
  if (r < 0) {
    install();
    r = sp_cb_check() > 0 ? SP_CB_INSTALLED : SP_CB_VERIFY;
    ready = r;
  }
#endif
  return r;
}

#ifdef FX_CB_SPI
const int16_t *fx_cb_fetch(int s, int i, int16_t *buf) {
  uint8_t b[VEC_BYTES];
  int k;
  sp_flash_read(SP_CB_ADDR + SP_CB_HDR + (stage_base(s) + (uint32_t)i) * VEC_BYTES, b, VEC_BYTES);
  for (k = 0; k < FX_CBW; k++) buf[k] = (int16_t)(b[2 * k] | b[2 * k + 1] << 8);
  reads++;
  return buf;
}
#endif

uint32_t sp_cb_bench(unsigned n) {
#ifdef FX_CB_SPI
  int16_t v[FX_CBW];
  uint32_t x = 12345, sum = 0;
  unsigned j;
  int k, s = 0;
  if (ready <= 0) return 0;
  for (j = 0; j < n; j++, s = s + 1 < fx_cb_stages ? s + 1 : 0) {
    const int16_t *y;
    x = x * 1103515245u + 12345u;
    y = fx_cb_fetch(s, (int)((x >> 8) & ((1u << fx_cb_bits[s]) - 1)), v);
    for (k = 0; k < FX_CBW; k++) sum = sum * 31 + (uint16_t)y[k];
  }
  return sum;
#else
  (void)n;
  return 0;
#endif
}
