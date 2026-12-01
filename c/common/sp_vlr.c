/* sp_vlr: sotto 600 / 400's shape codebooks in the K6's SPI flash (see sp_vlr.h).
   SPDX-License-Identifier: MIT */
#include <string.h>
#include "sp_vlr.h"
#include "sp_cb.h"
#ifdef SP_VLR
#include "../sotto_vlr_tables.h"
#if !defined(VLR_CB_SPI) || defined(SP_VLR_INSTALL)
#define HAVE_TABLE 1
#endif
#if defined(VLR_CB_SPI) && !defined(SP_VLR_INSTALL) && !defined(SP_VLR_CRC)
#error "a VLR_CB_SPI build without the tables needs -DSP_VLR_CRC=0x... (tools/k6_build.sh sets it)"
#endif
#define VEC VLR_NC

static int ready = -1;
static uint32_t reads;

#ifdef HAVE_TABLE
/* Worked out on every call (about 30 ms on the K6; only the install image and the host tools
   have the table), not kept in a static: aura-pager-vlri's boot (Aura's main and place_app,
   6.7 KB of stack with 6.8 KB free) reaches the top of .bss, where this file's statics sit, and
   a cached CRC read back 0 there (`K6 VLR r=-5 crc=00000000`, 2026-11-07). */
static uint32_t table_crc(void) { return sp_cb_crc32(0, (const uint8_t *)vlr_cb_all, vlr_cb_bytes); }
#endif

uint32_t sp_vlr_expected(void) {
#ifdef HAVE_TABLE
  return table_crc();
#else
  return (uint32_t)(SP_VLR_CRC);
#endif
}

static void make_header(uint8_t h[SP_VLR_HDR], uint32_t crc) {
  memset(h, 0, SP_VLR_HDR);
  h[0] = 'K', h[1] = '6', h[2] = 'V', h[3] = 'L';
  sp_asset_put16(h + 4, SP_VLR_VERSION);
  sp_asset_put16(h + 6, VEC);
  sp_asset_put32(h + 8, vlr_cb_bytes);
  sp_asset_put16(h + 12, (unsigned)vlr_mode600.rate);
  sp_asset_put16(h + 14, (unsigned)vlr_mode400.rate);
  sp_asset_seal(h, crc);
}

int sp_vlr_header(uint8_t hdr[SP_VLR_HDR]) {
#ifdef HAVE_TABLE
  make_header(hdr, table_crc());
  return 1;
#else
  memset(hdr, 0, SP_VLR_HDR);
  return 0;
#endif
}

uint32_t sp_vlr_table_bytes(void) { return vlr_cb_bytes; }

unsigned sp_vlr_table(uint32_t off, uint8_t *out, unsigned n) {
#ifdef HAVE_TABLE
  if (off > vlr_cb_bytes) return 0;
  if (n > vlr_cb_bytes - off) n = (unsigned)(vlr_cb_bytes - off);
  memcpy(out, (const uint8_t *)vlr_cb_all + off, n);
  return n;
#else
  (void)off, (void)out, (void)n;
  return 0;
#endif
}

int sp_vlr_ready(void) { return ready > 0; }
uint32_t sp_vlr_reads(void) { return reads; }

int sp_vlr_check(void) {
#ifdef VLR_CB_SPI
  uint8_t want[SP_VLR_HDR];
  make_header(want, sp_vlr_expected());
  return ready = sp_asset_check(SP_VLR_ADDR, want, vlr_cb_bytes);
#else
  return ready = SP_CB_OK;
#endif
}

#if defined(VLR_CB_SPI) && defined(SP_VLR_INSTALL)
static void table_read(uint32_t off, uint8_t *out, unsigned n) {
  memcpy(out, (const uint8_t *)vlr_cb_all + off, n);
}

/* the header and the tables */
static void install(void) {
  uint8_t h[SP_VLR_HDR];
  make_header(h, table_crc());
  sp_asset_install(SP_VLR_ADDR, h, vlr_cb_bytes, table_read);
}
#endif

int sp_vlr_setup(void) {
  int r = sp_vlr_check();
#if defined(VLR_CB_SPI) && defined(SP_VLR_INSTALL)
  if (r < 0) {
    install();
    r = sp_vlr_check() > 0 ? SP_CB_INSTALLED : SP_CB_VERIFY;
    ready = r;
  }
#endif
  return r;
}

#ifdef VLR_CB_SPI
const int8_t *vlr_cb_fetch(const vlr_mode_t *m, int j, int i, int idx, int8_t buf[VLR_NC]) {
  sp_flash_read(SP_VLR_ADDR + SP_VLR_HDR + m->cboff[j][i] + (uint32_t)idx * VEC, buf, VEC);
  reads++;
  return buf;
}
#endif

#else   /* a build that doesn't play sotto 600 / 400 */
int sp_vlr_setup(void) { return 0; }
int sp_vlr_check(void) { return 0; }
int sp_vlr_ready(void) { return 0; }
uint32_t sp_vlr_expected(void) { return 0; }
uint32_t sp_vlr_reads(void) { return 0; }
int sp_vlr_header(uint8_t hdr[SP_VLR_HDR]) { memset(hdr, 0, SP_VLR_HDR); return 0; }
uint32_t sp_vlr_table_bytes(void) { return 0; }
unsigned sp_vlr_table(uint32_t off, uint8_t *out, unsigned n) { (void)off, (void)out, (void)n; return 0; }
#endif
