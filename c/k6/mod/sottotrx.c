/* sottotrx: Sotto 1200 digital voice transceiver for the Baofeng UV-K6 (API level 21; level 22
   uses 16 kHz GP0 mic capture, falling back to level 20's 8 kHz). Fixed 440.850 MHz simplex
   (override with -DST_HOME_HZ=...); VFO tuning can layer on later.

   Air protocol: direct 2-FSK at 2400 baud (PHY D: REG_58 0x00E9, REG_72 0x60CB, RX 300 Hz HPF
   off, sync 0x076B 0x3E36), 64-byte PN9-whitened CRC-16 packets (minilink.h) carrying 'S'
   Sotto 1200 superframes (wire-compatible with UV-5R Mini hsduplex / hssotto and the UV-21 Pro
   BK4829 FSK modem). TX sends ML_DATA (6 superframes + callsign AG7EW) with a 64-byte 0x55
   preamble so BK4829 receivers lock onto packet 0 reliably. RX accepts both ML_DATA (1..6 sf)
   and ML_WIDE (1..9 sf) in all four byte-order / polarity combinations.

   Transmit (store-and-forward — one D/2400 packet with 64 B preamble takes ~373 ms on air for
   240 ms of speech, so live streaming at 2400 baud cannot outrun speech, and recording with PA
   OFF avoids FD6818 SPI bus contention with TIM15 mic capture and RF-into-mic coupling):
   hold PTT -> erases 1 sector (4 KB) of the SPI outbox at KM_OB_LO (0x190000, up to 25.6 s;
   never touches the talk gate settings at 0x19FE60), keys with PA OFF, opens the base GP0 mic
   (REG_18 PGA 0xF807, REG_7D gain 0, 150 ms settle), runs USB TRX's Take 4 pre-emphasis and
   Take 10 two-stage adaptive-floor talk gate (sottogate.h, reading saved settings from
   0x19FE60), and encodes live with Sotto Slim (SLIM_JOINT=0, SLIM_RFFT=1, SPI shape codebook +
   slot 14 cell deck + SLIM_DCT_MAG). Leading/trailing gated silence is trimmed. Releasing PTT
   closes the mic, waits for a clear channel, bursts the packets (2x default, A/B toggles 2X/1X),
   and signs AG7EW in MCW.

   Receive: listens on 440.850 MHz D/2400, reassembling 'S' packets in scratch RAM. Once a talk
   ends, hands it to api->sotto_play(..., KM_SOTTO_1200, KM_PLAY_RERUN, from) so the base plays
   it with FX_FAST_SYNTH (and FX_HISS_FB on hiss images) and reloads this module.

   Keys (base level 18 api->key_held, respecting keypad lock):
     A/B   toggle TX packet copies: 2X (default, matches hsduplex) / 1X
     *     cycle Take 10 talk-gate preset: 1 (70/200/+6), 2 (80/250/+5, home),
           3 (110/none/+8), OFF (on release < 1 s; hold 3 s locks keypad)
     MENU  say status on serial port
     PTT   record + encode (PA off), burst-TX on release
     EXIT  leave cleanly (restores all registers)

   SPDX-License-Identifier: MIT */
#ifndef ST_HOST
#ifndef K6_MODULE_LEVEL
#define K6_MODULE_LEVEL 21
#endif
#define K6_MODULE_OPT z
#include "../k6_mod.h"
#include "m0rt.h"
#ifndef K6_NAME
#define K6_NAME "SOTTO TRX"
#endif
K6_MODULE_NAME(K6_NAME);
#include "outbox.h"
#define NOINL __attribute__((noinline))
#else
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define NOINL
#endif
#include "minilink.h"
#include "sottogate.h"

#ifndef ST_HOME_HZ
#define ST_HOME_HZ 440850000u
#endif
#ifndef ST_RUN_MS
#define ST_RUN_MS 0u
#endif
#ifndef ST_PA
#define ST_PA 1
#endif
#ifndef ST_COPIES
#define ST_COPIES 2u
#endif
#ifndef ST_MAX_SF
#define ST_MAX_SF 400u            /* 16 s of Sotto 1200 (matches hsduplex HS_TALK_S=16) */
#endif
#ifndef ST_REC_MAX_MS
#define ST_REC_MAX_MS 20000u
#endif
#ifndef ST_MIC_SETTLE_MS
#define ST_MIC_SETTLE_MS 150u
#endif
#ifndef ST_MIC_PGA
#define ST_MIC_PGA 0xF807u
#endif
#ifndef ST_MIC_GAIN
#define ST_MIC_GAIN 0u
#endif
#ifndef ST_RX_END_SHORT_MS
#define ST_RX_END_SHORT_MS 1200u
#endif
#ifndef ST_RX_END_LONG_MS
#define ST_RX_END_LONG_MS 2600u
#endif
#ifndef ST_CLEAR_DBM
#define ST_CLEAR_DBM (-90)
#endif
#ifndef ST_CLEAR_MS
#define ST_CLEAR_MS 400u
#endif
#ifndef ST_CLEAR_WAIT_MS
#define ST_CLEAR_WAIT_MS 5000u
#endif
#ifndef ST_LEAD_MS
#define ST_LEAD_MS 250u
#endif
#ifndef ST_PTT_MS
#define ST_PTT_MS 50u
#endif
/* K6 GP0 mic passes down to 200 Hz (docs/mic.md); SLIM_SUBH=0 saves 604 B so the transceiver
   and TX scratch fit inside the 16,688 B module arena on clang 18. */
#ifndef SLIM_SUBH
#define SLIM_SUBH 0
#endif

#define ST_AIR_TAG 'S'
#define ST_PKT_STD 6u
#define ST_PKT_WIDE 9u
#define ST_MIC_RING 256u
#define ST_METER_MS 150u
#define ST_FLUSH_MS 120u
#define ST_SAY_MS 2500u

#define GATE_AT 0x19FE60u
#define GATE_RECS 52u
#define GATE_MARK 0x5447u
#define GATE_MUTE_MIN 8u
#define GATE_MUTE_MAX 30u
#define GATE_WIN_MAX 80u
#define GATE_OPEN_MIN 5u
#define GATE_OPEN_MAX 8u

#define GPIOA_IDR 0x48000010u
#define PTT_PIN (1u << 10)
#define SRAM0 0x20000000u
#define V_CTX 46u
#define CB_ADDR 0x100020u
#define LIB_BASE 0x110000u
#define LIB_SLOT 0x4000u

#define R_IRQ 0x02u
#define R_STATUS 0x0Cu
#define R_IRQ_EN 0x3Fu
#define R_FSK_CFG 0x58u
#define R_FSK_CTRL 0x59u
#define R_FIFO 0x5Fu
#define R_TONE 0x70u
#define R_TONE1 0x71u
#define IRQ_TX_DONE 0x8000u
#define IRQ_RX_DONE 0x2000u
#define IRQ_RX_FULL 0x1000u
#define IRQ_RX_SYNC 0x0002u
#define CTRL_BASE 0x00F8u
#define CTRL_CLR 0xC000u
#define CTRL_CLR_RX 0x4000u
#define CTRL_RX_EN 0x1000u
#define CTRL_TX_EN 0x0800u
#define MCW_UNIT_MS 48u
#define MCW_WORD 8260u
#define MCW_ON 0xBC00u

/* ---- Sotto Slim SPI hooks ---- */
typedef struct {
#ifndef ST_HOST
  const k6_api_t *api;
#endif
  uint32_t deck;
} st_fl_t;

#ifndef ST_HOST
static inline uint32_t rd32(uint32_t a) { return *(volatile uint32_t *)(uintptr_t)a; }
static inline void wr32(uint32_t a, uint32_t v) { *(volatile uint32_t *)(uintptr_t)a = v; }
#define CTX() ((const st_fl_t *)rd32(SRAM0 + 4u * V_CTX))
#define FL_READF(f, a, b, n) ((f)->api->fl_read((a), (b), (n)))
#else
static st_fl_t *g_fl;
static int host_fl_read(uint32_t a, void *buf, uint32_t n);
#define CTX() g_fl
#define FL_READF(f, a, b, n) ((void)(f), host_fl_read((a), (b), (n)))
#endif
#define FL_READ(a, b, n) FL_READF(CTX(), (a), (b), (n))

#if !defined(ST_HOST) || defined(ST_SPI)
#define ST_FLASH 1
static const signed char *cb_fetch(int s, int v, signed char *buf) {
  static const unsigned short base[4] = {0, 512, 1024, 1280};
  FL_READ(CB_ADDR + (base[s] + (unsigned)v) * 20u, buf, 20);
  return buf;
}
static const signed char *ivf_cen_fetch(int s, int c0, signed char *buf);
static int ivf_cell_fetch(int s, int c, int16_t *v);

static const int16_t DCTQ[21] = {10362, 10330, 10235, 10076, 9855, 9573, 9233, 8835, 8383, 7879, 7327,
                                 6730,  6091,  5414,  4704,  3965, 3202, 2419, 1621, 813,  0};
static int dct_at(int j, int i) {
  int m = (2 * i + 1) * j, sg = 1;
  while (m >= 80) m -= 80;
  if (m > 40) m = 80 - m;
  if (m > 20) m = 40 - m, sg = -1;
  return sg * DCTQ[m];
}
#define SLIM_CB_FETCH(s, v, buf) cb_fetch(s, v, (signed char *)(buf))
#define SLIM_IVF_CEN(s, c0, buf) ivf_cen_fetch(s, c0, buf)
#define SLIM_IVF_CELL(s, c, v) ivf_cell_fetch(s, c, v)
#define SLIM_DCT(j, i) dct_at(j, i)
#define SLIM_DCT_MAG(m) DCTQ[m]
#endif

#ifndef ST_HOST
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wunused-const-variable"
#define SOTTO_V36
#define SOTTO_PITCH_THIRD
#define FX_NARROW_MUL
#endif
#include "slim_k6.h"
#include "../../fixed/sotto_fx_slim.c"
#ifndef ST_HOST
#include "../../fixed/fx_tables.c"
#endif

#ifdef ST_FLASH
#define DK_HDR 16u
#define DK_NC (IVF_C0 + IVF_C1 + IVF_C2)
#define DK_CEN DK_HDR
#define DK_OFF (DK_CEN + DK_NC * IVF_CD)
#define DK_VEC (DK_OFF + 2u * (DK_NC + 3u))
#define DK_BYTES (DK_VEC + 2u * (512u + 512u + 256u))

static uint32_t cell_base(int s) { return s == 0 ? 0u : s == 1 ? (uint32_t)IVF_C0 : (uint32_t)(IVF_C0 + IVF_C1); }

static const signed char *ivf_cen_fetch(int s, int c0, signed char *buf) {
  FL_READ(CTX()->deck + DK_CEN + (cell_base(s) + (uint32_t)c0) * IVF_CD, buf, IVF_BLK * IVF_CD);
  return buf;
}

static int ivf_cell_fetch(int s, int c, int16_t *v) {
  uint16_t ab[2];
  uint32_t d = CTX()->deck, n;
  FL_READ(d + DK_OFF + 2u * (cell_base(s) + (uint32_t)s + (uint32_t)c), ab, 4);
  n = ab[1] > ab[0] ? (uint32_t)(ab[1] - ab[0]) : 0u;
  if (n > IVF_MAXN) n = IVF_MAXN;
  FL_READ(d + DK_VEC + 2u * ab[0], v, 2u * n);
  return (int)n;
}

static uint32_t find_deck(const st_fl_t *f) {
  static const uint8_t DK_SIG[10] = {'K', '6', 'S', 'C', 1, IVF_CD, IVF_C0, IVF_C1, IVF_C2, IVF_MAXN};
  uint8_t tmp[28];
  uint32_t slot, i;
  for (slot = 0; slot < 32u; slot++) {
    uint32_t a = LIB_BASE + slot * LIB_SLOT;
    if (FL_READF(f, a, tmp, 28) != 0 || tmp[0] != 'K' || tmp[1] != '6' || tmp[2] != 'M' || (tmp[13] & 5u) != 5u ||
        (uint32_t)(tmp[4] | tmp[5] << 8) < DK_BYTES)
      continue;
    for (i = 0; i < 10u && tmp[16u + i] == DK_SIG[i]; i++) {}
    if (i == 10u) return a + 16u;
  }
  return 0;
}
#endif

#ifndef ST_HOST

static const sg_cfg_t GATE_SET[5] = {
    {14u, 40u, 5u, 0u},
    {14u, 40u, 6u, 0u},
    {16u, 50u, 5u, 0u},
    {22u, 22u, 5u, 0u},
    {16u, 50u, 5u, 1u}, /* 4 = OFF */
};
static const uint16_t PHY_D[] = {
    R_IRQ_EN, 0u, R_FSK_CTRL, CTRL_BASE, R_FSK_CFG, ML_REG58, 0x72u, ML_REG72,
    0x5Au, 0x076Bu, 0x5Bu, 0x3E36u, 0x5Cu, 0x5625u, 0x5Du, 0x3F00u, 0x5Eu, 0x0203u,
};
static const uint16_t SEND_CFG[] = {
    0x5Au, 0x5555u, 0x5Bu, 0x5555u, 0x5Du, (ML_AIR - 1u) << 8, R_TONE, ML_TXGAIN,
    R_IRQ_EN, IRQ_TX_DONE, R_FSK_CTRL, CTRL_BASE | CTRL_CLR, R_FSK_CTRL, CTRL_BASE,
};
static const uint16_t ARM_CFG[] = {
    R_FSK_CTRL, CTRL_BASE | CTRL_CLR_RX, R_FSK_CTRL, CTRL_BASE | CTRL_RX_EN,
    R_IRQ, 0u, R_IRQ_EN, IRQ_RX_DONE | IRQ_RX_FULL | IRQ_RX_SYNC,
};
static const uint16_t QUIET_CFG[] = {R_FSK_CTRL, CTRL_BASE, R_IRQ_EN, 0u, R_FSK_CFG, 0u, R_TONE, 0u, R_TONE1, 0u};
static const uint8_t SAVED_REGS[12] = {0x2Bu, 0x3Fu, 0x58u, 0x59u, 0x5Au, 0x5Bu, 0x5Cu, 0x5Du, 0x5Eu, 0x70u, 0x71u, 0x72u};
static const uint8_t ID_MORSE[5] = {5u, 14u, 56u, 2u, 11u};
static const char ERR_MSG[12][8] = {
    "TX DONE", "NO DECK", "NO ROOM", "TX BAND", "NO OB", "TX REF",
    "PA ON",   "NO MIC",  "CANCEL",  "NO TALK", "BUSY",  "TX CUT",
};
enum { E_OK = 0, E_DECK, E_ROOM, E_BAND, E_OB, E_REF, E_PA, E_MIC, E_CANCEL, E_TALK, E_BUSY, E_CUT };

/* Hot byte/word fields sit first (Thumb-1 immediate offsets 0..31 / 0..124). */
typedef struct {
  const k6_api_t *api;
  sg_cfg_t gate;
  uint8_t copies, gidx, ptt, note, lcd_on, dirty, last_k, star;
  uint8_t rx_on, rxn, rx_last_n, rx_new, seq;
  st_fl_t fl;
  uint32_t t_meter, t_ptt, t_note, t_rx, t_sync, t_rd, t_fl;
  uint32_t rx_n;
  int32_t dbm;
  uint16_t sv[12];
  char rx_from[8];
  uint8_t *rx_pkt, *rx_in;
} st_t;

static NOINL char *sput(char *p, const char *t) {
  while (*t) *p++ = *t++;
  *p = 0;
  return p;
}

static NOINL void fd_list(const k6_api_t *api, const uint16_t *t, unsigned n) {
  while (n > 0) api->fd_write((uint8_t)t[0], t[1]), t += 2, n -= 2;
}

static NOINL void rf_quiet(const k6_api_t *api) { fd_list(api, QUIET_CFG, sizeof(QUIET_CFG) / 2u); }

static NOINL void lcd_ln(st_t *s, int ln, const char *t) {
  if (s->lcd_on) s->api->lcd_text(ln, t), s->dirty = 1;
}

static NOINL void lcd_flush(st_t *s, uint32_t gap) {
  if (!s->lcd_on || !s->dirty) return;
  if (gap && s->api->ms() - s->t_fl < gap) return;
  s->api->lcd_flush();
  s->t_fl = s->api->ms();
  s->dirty = 0;
}

static NOINL void note(st_t *s, const char *t) { lcd_ln(s, 5, t), s->note = 1, s->t_note = s->api->ms(); }

static NOINL void st_pn9(uint8_t *b) { ml_pn9(b); }
static NOINL uint32_t st_crc16(const uint8_t *p) { return ml_crc16(p); }

static void st_ml_frame(uint8_t *pkt, int seq, const uint8_t *data, int n) {
  uint32_t c;
  memset(pkt, 0, ML_LEN);
  pkt[0] = (uint8_t)ML_MAGIC, pkt[1] = ML_DATA, pkt[2] = (uint8_t)seq, pkt[3] = (uint8_t)n;
  memcpy(pkt + 4, data, (size_t)n);
  memcpy(pkt + 46, ML_CALL, 5u);
  c = st_crc16(pkt);
  pkt[62] = (uint8_t)(c >> 8), pkt[63] = (uint8_t)c;
  st_pn9(pkt);
}

static int st_ml_open(const uint8_t *air, uint8_t *out) {
  int way, i;
  for (way = 0; way < 4; way++) {
    for (i = 0; i < ML_LEN; i++) out[i] = (uint8_t)(air[way & 1 ? i ^ 1 : i] ^ (way & 2 ? 0xFF : 0));
    st_pn9(out);
    if (out[0] == ML_MAGIC && out[3] <= (out[1] == ML_WIDE ? ML_WIDE_MAX : ML_MAX) &&
        st_crc16(out) == ((uint32_t)out[62] << 8 | out[63]))
      return 1 + way;
  }
  return 0;
}

/* ---- shared saved talk gate (0x19FE60, same record format as USB TRX gateui.h) ---- */
static void gate_load(st_t *s) {
  uint32_t r[2], i;
  s->gate = GATE_SET[2], s->gidx = 2u;
  for (i = 0; i < GATE_RECS; i++) {
    sg_cfg_t v;
    if (s->api->fl_read(GATE_AT + 8u * i, r, 8)) return;
    if ((r[0] & r[1]) == 0xFFFFFFFFu) continue;
    if ((r[0] & 0xFFFFu) != GATE_MARK) return;
    v.mute = (uint8_t)(r[0] >> 16), v.win = (uint8_t)(r[0] >> 24), v.open = (uint8_t)r[1], v.off = 0;
    if ((r[1] >> 8) == ((~(r[0] >> 16) & 0xFFFFu) ^ ((uint32_t)v.open << 16)) &&
        (uint32_t)(v.mute - GATE_MUTE_MIN) <= (GATE_MUTE_MAX - GATE_MUTE_MIN) &&
        v.win >= v.mute && v.win <= GATE_WIN_MAX &&
        (uint32_t)(v.open - GATE_OPEN_MIN) <= (GATE_OPEN_MAX - GATE_OPEN_MIN)) {
      unsigned j;
      s->gate = v, s->gidx = 5u;
      for (j = 0; j < 4u; j++)
        if (v.mute == GATE_SET[j].mute && v.win == GATE_SET[j].win && v.open == GATE_SET[j].open) s->gidx = (uint8_t)j;
    }
  }
}

/* ---- D/2400 FSK receiver & transmitter ---- */
static NOINL void rf_arm(st_t *s, int full) {
  if (full) {
    s->api->tune(ST_HOME_HZ, 1);
    s->api->fd_write(0x2Bu, (uint16_t)((s->sv[0] & ~0x4000u) | 0x0400u));
    fd_list(s->api, PHY_D, sizeof(PHY_D) / 2u);
  }
  fd_list(s->api, ARM_CFG, sizeof(ARM_CFG) / 2u);
  s->rx_on = s->rxn = 0;
}

static NOINL void rf_take(st_t *s, int n) {
  if (n > 32 - (int)s->rxn) n = 32 - (int)s->rxn;
  while (n-- > 0) {
    uint32_t w = s->api->fd_read(R_FIFO);
    s->rx_pkt[2u * s->rxn] = (uint8_t)w, s->rx_pkt[2u * s->rxn + 1u] = (uint8_t)(w >> 8);
    s->rxn++;
  }
  s->t_rd = s->api->ms();
}

static int rf_poll(st_t *s) {
  const k6_api_t *api = s->api;
  uint32_t f = 0, now = api->ms();
  int ok = 0;
  if (api->fd_read(R_STATUS) & 1u) api->fd_write(R_IRQ, 0u), f = api->fd_read(R_IRQ);
  if (f & IRQ_RX_SYNC) s->rx_on = 1, s->rxn = 0, s->t_sync = s->t_rd = now;
  if (!s->rx_on) {
    if (f & IRQ_RX_DONE) rf_arm(s, 0);
    return 0;
  }
  if ((f & IRQ_RX_FULL) && (!s->rxn || now - s->t_rd >= 10u)) rf_take(s, 3);
  else if (now - s->t_rd > 27u && (((now - s->t_sync) * 154u) >> 10) > (uint32_t)s->rxn + 1u) rf_take(s, 1);
  if (f & IRQ_RX_DONE) rf_take(s, 8);
  if (s->rxn < 32u && !(f & IRQ_RX_DONE) && now - s->t_sync < 500u) return 0;
  if (s->rxn >= 32u) ok = st_ml_open(s->rx_pkt, s->rx_in);
  rf_arm(s, 0);
  return ok;
}

static NOINL int rf_wait(const k6_api_t *api, uint32_t ms) {
  uint32_t t0 = api->ms();
  while (api->ms() - t0 < ms) {
    if (api->key_poll()) return -4;
    api->delay_us(4000u);
  }
  return 0;
}

static int rf_send_pkt(const k6_api_t *api, const uint8_t *pkt) {
  int i, r;
  fd_list(api, SEND_CFG, sizeof(SEND_CFG) / 2u);
  for (i = 0; i < ML_PRE / 2; i++) api->fd_write(R_FIFO, 0x5555u);
  api->fd_write(R_FIFO, 0x6B07u);
  api->fd_write(R_FIFO, 0x363Eu);
  for (i = 0; i < ML_LEN; i += 2) api->fd_write(R_FIFO, (uint16_t)(pkt[i] | ((uint32_t)pkt[i + 1] << 8)));
  if ((r = rf_wait(api, 20u)) != 0) return r;
  api->fd_write(R_FSK_CTRL, CTRL_BASE | CTRL_TX_EN);
  for (i = 0; i < 200 && !(api->fd_read(R_STATUS) & 1u); i++)
    if ((r = rf_wait(api, 5u)) != 0) return r;
  api->fd_write(R_IRQ, 0u);
  api->fd_write(R_FSK_CTRL, CTRL_BASE);
  return rf_wait(api, 50u);
}

static int rf_mcw(const k6_api_t *api) {
  int r, i;
  api->fd_write(R_TONE1, MCW_WORD);
  if ((r = rf_wait(api, 180u)) != 0) return r;
  for (i = 0; i < 5; i++) {
    int code = ID_MORSE[i], b = 7;
    while (!(code >> b)) b--;
    while (b--) {
      api->fd_write(R_TONE, MCW_ON);
      if ((r = rf_wait(api, ((code >> b) & 1 ? 3u : 1u) * MCW_UNIT_MS)) != 0) return r;
      api->fd_write(R_TONE, 0u);
      if ((r = rf_wait(api, (b ? 1u : 3u) * MCW_UNIT_MS)) != 0) return r;
    }
  }
  return 0;
}

static NOINL void ob_put1(const k6_api_t *api, uint32_t i0, const uint8_t *sf) {
  uint32_t a = KM_OB_LO + OB_DATA + i0 * SLIM_BYTES, bytes = SLIM_BYTES;
  while (bytes) {
    uint32_t k = 256u - (a & 255u);
    if (k > bytes) k = bytes;
    api->fl_prog(a, sf, k);
    a += k, sf += k, bytes -= k;
  }
}

static NOINL void say_status(st_t *s) {
  static const char GN[6] = {'0', '1', '2', '3', 'O', 'C'};
  char l[28], *p = sput(l, "st 440.850 g");
  *p++ = GN[s->gidx], *p++ = ' ', *p++ = 'x';
  s->api->dec(p, s->copies, 1);
  s->api->say(l);
}

static NOINL void draw(st_t *s) {
  static const char GN[6] = {'0', '1', '2', '3', 'O', 'C'};
  const k6_api_t *api = s->api;
  char l[24], *p;
  int32_t dbm = s->dbm;

  lcd_ln(s, 0, "SOTTO TRX 70cm");
  lcd_ln(s, 1, "440.850.00");

  p = sput(l, "D/2400 G:");
  *p++ = GN[s->gidx], *p++ = ' ';
  sput(api->dec(p, s->copies, 1), "X");
  lcd_ln(s, 3, l);

  if (s->rx_new) {
    sput(api->dec(sput(l, "RX "), s->rx_n, 1), " SF");
    lcd_ln(s, 4, l);
    if (s->lcd_on) api->lcd_bar(4, 0u, 0u);
  } else {
    p = sput(l, "RSSI ");
    if (dbm < 0) *p++ = '-', dbm = -dbm;
    sput(api->dec(p, (uint32_t)dbm, 1), "dBm");
    lcd_ln(s, 4, l);
    dbm = s->dbm;
    if (s->lcd_on) api->lcd_bar(4, dbm < -141 ? 0u : dbm > -63 ? 78u : (uint32_t)(dbm + 141), 78u);
  }
  if (api->key_locked()) lcd_ln(s, 5, "LOCKED (HOLD *)");
  else if (!s->note) lcd_ln(s, 5, "*GT A/B:X PTT");
}

static void rx_packet(st_t *s) {
  uint32_t room = 0, first, n, k, fresh = 0;
  uint8_t *sf = (uint8_t *)s->api->scratch(&room), *got = sf + ST_MAX_SF * SLIM_BYTES;
  if (room < ST_MAX_SF * (SLIM_BYTES + 1u)) return;
  if ((s->rx_in[1] != ML_DATA && s->rx_in[1] != ML_WIDE) || s->rx_in[3] < 4u || s->rx_in[4] != ST_AIR_TAG) return;
  first = (uint32_t)s->rx_in[5] | ((uint32_t)s->rx_in[6] << 8);
  n = s->rx_in[7];
  if (!n || n > ST_PKT_WIDE || 4u + n * SLIM_BYTES > s->rx_in[3]) return;
  if (!first && s->rx_n && got[0] && (sf[0] != s->rx_in[8] || sf[1] != s->rx_in[9])) s->rx_n = 0;
  if (!s->rx_n) memset(got, 0, ST_MAX_SF), s->rx_from[0] = 0;
  if (s->rx_in[1] == ML_DATA && !s->rx_from[0]) memcpy(s->rx_from, s->rx_in + 46u, 5u), s->rx_from[5] = 0;
  for (k = 0; k < n && first + k < ST_MAX_SF; k++) {
    uint32_t idx = first + k;
    if (got[idx]) continue;
    memcpy(sf + idx * SLIM_BYTES, s->rx_in + 8u + k * SLIM_BYTES, SLIM_BYTES);
    got[idx] = 1u, fresh = 1;
    if (idx + 1u > s->rx_n) s->rx_n = idx + 1u;
  }
  if (!fresh) return;
  s->rx_new = 1, s->rx_last_n = (uint8_t)n, s->t_rx = s->api->ms();
  s->api->led(1);
}

static NOINL int rx_finish_play(st_t *s) {
  uint32_t room = 0, i;
  uint8_t *sf = (uint8_t *)s->api->scratch(&room), *got = sf + ST_MAX_SF * SLIM_BYTES;
  if (room < ST_MAX_SF * (SLIM_BYTES + 1u) || !s->rx_n) return 0;
  for (i = 0; i < s->rx_n; i++) {
    if (got[i]) continue;
    if (i) memcpy(sf + i * SLIM_BYTES, sf + (i - 1u) * SLIM_BYTES, SLIM_BYTES);
    else memset(sf, 0, SLIM_BYTES);
  }
  s->api->say("st play");
  if (s->api->sotto_play(sf, s->rx_n, KM_SOTTO_1200, KM_PLAY_RERUN, s->rx_from) == 0) return 1;
  s->rx_n = s->rx_new = 0;
  return 0;
}

/* ---- TX phase 1: record (PA off) + Take 10 gate + Sotto Slim -> SPI outbox ---- */
static NOINL int tx_record(st_t *s, uint32_t *out_n) {
  const k6_api_t *api = s->api;
  uint32_t room = 0, enc_b = (slim_enc_bytes() + 3u) & ~3u;
  uint8_t *base = (uint8_t *)api->scratch(&room);
  slim_enc_t *enc;
  int16_t *mic;
  int16_t blk[3u * SG_HALF];
  sg_t sg;
  uint32_t n = 0, last_open = 0, v46, t0, t_ptt, half_n, got = 0;
  uint32_t settle_h = ST_MIC_SETTLE_MS / 5u, sh = 0, half = 0;
  uint16_t r18, r7d;
  int mic_16k = 0, started = 0, half_open = 0, err = E_OK, r;
  uint8_t sf_tmp[SLIM_BYTES];

  if (!s->fl.deck) return E_DECK;
  if (room < enc_b + ST_MIC_RING * sizeof(int16_t)) return E_ROOM;
  if (api->tx_hz(ST_HOME_HZ)) return E_BAND;
  if (api->fl_erase(KM_OB_LO)) return E_OB;

  enc = (slim_enc_t *)(void *)base;
  mic = (int16_t *)(void *)(base + enc_b);
  rf_quiet(api);
  lcd_ln(s, 5, "REC..."), lcd_flush(s, 0u);

  r18 = api->fd_read(0x18u), r7d = api->fd_read(0x7Du);
  if (api->tx_on(ST_REC_MAX_MS + 2000u)) { rf_arm(s, 1); return E_REF; }
  if (api->tx_pa(0) < 0 || (api->fd_read(0x36u) & 0x0080u)) { err = E_PA; goto done; }
  api->fd_write(0x18u, (uint16_t)(r18 | ST_MIC_PGA));
  api->fd_write(0x7Du, (uint16_t)((r7d & ~0x001Fu) | (ST_MIC_GAIN & 0x1Fu)));

  r = api->level >= 22u ? api->mic(KM_MIC_OPEN_16K, mic, ST_MIC_RING) : -1;
  if (r == KM_MIC_GP0) mic_16k = 1;
  else r = api->mic(KM_MIC_OPEN, mic, ST_MIC_RING);
  if (r != KM_MIC_GP0) { err = E_MIC; goto done; }

  half_n = mic_16k ? 2u * SG_HALF : SG_HALF;
  sg_init(&sg, &s->gate, mic_16k);
  slim_enc_init(enc);
  v46 = rd32(SRAM0 + 4u * V_CTX);
  wr32(SRAM0 + 4u * V_CTX, (uint32_t)(uintptr_t)&s->fl);
  t0 = t_ptt = api->ms();

  while (n < ST_MAX_SF) {
    uint32_t now = api->ms();
    int16_t *dst = blk + (half ? SG_HALF : 0u);
    if (api->key_poll()) { err = E_CANCEL; break; }
    if (now - t0 >= ST_REC_MAX_MS) break;
    if (!(rd32(GPIOA_IDR) & PTT_PIN)) t_ptt = now;
    else if (now - t_ptt >= ST_PTT_MS) break;
    r = api->mic(KM_MIC_READ, dst + got, (int)(half_n - got));
    if (r > 0) got += (uint32_t)r;
    if (got < half_n) { api->delay_us(500u); continue; }
    got = 0;
    if (sh < settle_h) {
      sg_step(&sg, dst, sh >= settle_h - 10u ? 1 : 0);
      if (++sh == settle_h) t0 = api->ms();
      continue;
    }
    half_open |= sg_step(&sg, dst, 2);
    if (!half) { half = 1u; continue; }
    half = 0u;
    if (!started && !half_open && !s->gate.off) { half_open = 0; continue; }
    started = 1;
    if (slim_encode10(enc, blk, sf_tmp)) ob_put1(api, n++, sf_tmp);
    if (half_open) last_open = n;
    half_open = 0;
  }

  if (!err && started) {
    while (n < ST_MAX_SF && slim_flush(enc, sf_tmp)) ob_put1(api, n++, sf_tmp);
    if (!s->gate.off && last_open + 3u < n) n = last_open + 3u;
  }
  wr32(SRAM0 + 4u * V_CTX, v46);
  api->mic(KM_MIC_CLOSE, 0, 0);

done:
  api->fd_write(0x18u, r18);
  api->fd_write(0x7Du, r7d);
  api->tx_off();
  rf_arm(s, 1);
  *out_n = n;
  return err;
}

/* ---- TX phase 2: clear-channel wait + D/2400 burst + AG7EW MCW ID ---- */
static NOINL int tx_burst(st_t *s, uint32_t n) {
  const k6_api_t *api = s->api;
  uint32_t room = 0, tw = api->ms(), tc = tw, over_ms, sent = 0;
  uint8_t *pkt = (uint8_t *)api->scratch(&room), *d = pkt + ML_LEN;
  int tr = 0;

  if (!n) { api->say("st tx empty"); return E_TALK; }
  lcd_ln(s, 5, "TX..."), lcd_flush(s, 0u);
  while (api->ms() - tc < ST_CLEAR_MS) {
    if (KM_RSSI_DBM(api->fd_read(0x67u)) >= ST_CLEAR_DBM) tc = api->ms();
    if (api->ms() - tw >= ST_CLEAR_WAIT_MS) return E_BUSY;
    if (api->key_poll()) return E_CANCEL;
    api->delay_us(10000u);
  }

  /* the core counts from the start of tx_on, which takes 1.4-1.9 s itself; then 513 ms a packet and 2.7 s of ID.
     A full 16 s sent twice asks for 81.3 s, inside the core's 120 s */
  over_ms = ST_LEAD_MS + (n + ST_PKT_STD - 1u) / ST_PKT_STD * s->copies * 560u + 6000u;
  rf_quiet(api);
  if (api->tx_on(over_ms)) { rf_arm(s, 1); return E_REF; }
  if (!ST_PA) api->tx_pa(0);
  tr = rf_wait(api, ST_LEAD_MS);
  fd_list(api, PHY_D, sizeof(PHY_D) / 2u);
  while (!tr && sent < n) {
    uint32_t k = n - sent < ST_PKT_STD ? n - sent : ST_PKT_STD, cpy;
    d[0] = ST_AIR_TAG, d[1] = (uint8_t)sent, d[2] = (uint8_t)(sent >> 8), d[3] = (uint8_t)k;
    api->fl_read(KM_OB_LO + OB_DATA + sent * SLIM_BYTES, d + 4u, k * SLIM_BYTES);
    st_ml_frame(pkt, (int)(++s->seq & 0xFFu), d, (int)(4u + k * SLIM_BYTES));
    for (cpy = 0; cpy < s->copies && !tr; cpy++) tr = rf_send_pkt(api, pkt);
    sent += k;
  }
  rf_quiet(api);
  if (!tr) tr = rf_mcw(api);
  rf_quiet(api);   /* a key in the middle of the ID leaves its tone on */
  api->tx_off();
  rf_arm(s, 1);
  {
    char l[24];
    api->dec(sput(l, "st tx "), sent, 1);
    api->say(l);
  }
  return tr ? E_CUT : E_OK;
}

static NOINL void do_tx(st_t *s) {
  uint32_t n = 0;
  int err;
  s->rx_n = s->rx_new = 0;
  err = tx_record(s, &n);
  if (!err) err = tx_burst(s, n);
  note(s, ERR_MSG[err]), draw(s), lcd_flush(s, 0u);
}

int k6_main(const k6_api_t *api) {
  st_t sv, *s = &sv;
  uint32_t now;
  unsigned i;
  int ret = 0;
  if (api->level < 21) return -3;
  memset(s, 0, sizeof(*s));
  s->api = api, s->fl.api = api;
  for (i = 0; i < 12u; i++) s->sv[i] = api->fd_read(SAVED_REGS[i]);
  {
    uint32_t room = 0;
    uint8_t *sc = (uint8_t *)api->scratch(&room);
    if (room < ST_MAX_SF * (SLIM_BYTES + 1u) + 2u * ML_LEN) return -8;
    s->rx_pkt = sc + ST_MAX_SF * (SLIM_BYTES + 1u);
    s->rx_in = s->rx_pkt + ML_LEN;
  }
  s->fl.deck = find_deck(&s->fl);
  gate_load(s);
  s->copies = ST_COPIES;
  s->lcd_on = (uint8_t)(api->lcd_flush() == 0);
  if (s->lcd_on) api->lcd_big(1, 1);
  rf_arm(s, 1);
  s->t_ptt = api->ms(), s->dbm = KM_RSSI_DBM(api->fd_read(0x67u));
  say_status(s);
  draw(s), lcd_flush(s, 0u);

  while (!km_power_switch_off()) {
    uint32_t held = 0;
    int k;
    now = api->ms();
    if (ST_RUN_MS && now >= ST_RUN_MS) break;
    if (rf_poll(s)) {
      rx_packet(s);
      if (s->rx_n >= ST_MAX_SF && rx_finish_play(s)) { ret = (int)s->rx_n; break; }
      draw(s);
    }
    if (s->rx_new && !s->rx_on &&
        now - s->t_rx >= (s->rx_last_n < ST_PKT_STD ? ST_RX_END_SHORT_MS : ST_RX_END_LONG_MS)) {
      if (rx_finish_play(s)) { ret = (int)s->rx_n; break; }
      draw(s);
    }
    if (!s->rx_on) {
      if (s->rx_new && now - s->t_rx >= 200u) api->led(0);
      k = api->key_held(&held);
      if (k == '*') {
        if (s->last_k != '*') s->star = 1;
        s->last_k = '*';
      } else {
        if (s->star) {
          s->star = 0;
          if (held < 1000u) {
            s->gidx = (uint8_t)(s->gidx >= 1u && s->gidx < 4u ? s->gidx + 1u : 1u);
            s->gate = GATE_SET[s->gidx];
            draw(s), lcd_flush(s, 0u);
          }
        }
        if (k != s->last_k) {
          s->last_k = (uint8_t)k;
          if (k == 'X') break;
          if (k == 'W') s->copies = s->copies == 2u ? 1u : 2u, draw(s), lcd_flush(s, 0u);
          else if (k == 'M') say_status(s);
        }
      }
      if (rd32(GPIOA_IDR) & PTT_PIN) s->t_ptt = now, s->ptt = 0;
      else if (!s->ptt && now - s->t_ptt >= ST_PTT_MS) {
        s->ptt = 1;
        do_tx(s);
        s->t_ptt = api->ms();
      }
      if (s->note && now - s->t_note >= ST_SAY_MS) s->note = 0, draw(s);
      if (now - s->t_meter >= ST_METER_MS) s->t_meter = now, s->dbm = KM_RSSI_DBM(api->fd_read(0x67u)), draw(s);
      lcd_flush(s, ST_FLUSH_MS);
      api->delay_us(2000u);
    } else {
      api->delay_us(1000u);
    }
  }

  api->led(0);
  rf_quiet(api);
  for (i = 0; i < 12u; i++) api->fd_write(SAVED_REGS[i], s->sv[i]);
  api->lcd_big(1, 0);
  if (!ret) {
    uint32_t rel = 0;
    for (i = 0; i < 300u && rel < 3u; i++) rel = api->key_poll() ? 0u : rel + 1u, api->delay_us(10000u);
  }
  api->say("st end");
  return ret;
}

#else /* ST_HOST */
static uint8_t *host_cb;
static uint8_t *host_deck;
static uint32_t host_deck_len;

static int host_fl_read(uint32_t a, void *buf, uint32_t n) {
  if (a >= CB_ADDR && a + n <= CB_ADDR + 30720u) {
    memcpy(buf, host_cb + (a - CB_ADDR), n);
    return 0;
  }
  if (host_deck && a >= LIB_BASE + 16u && a + n <= LIB_BASE + 16u + host_deck_len) {
    memcpy(buf, host_deck + (a - (LIB_BASE + 16u)), n);
    return 0;
  }
  return -1;
}

int main(int argc, char **argv) {
  FILE *fi, *fo;
  int rate, gate_off, mic_16k, started = 0;
  uint32_t half_n, n_sf = 0, last_open = 0, open_b = 0, tot_b = 0, cap = 4096u;
  int16_t blk[3u * SG_HALF];
  uint8_t sf[SLIM_BYTES], *all_sf;
  sg_t sg;
  sg_cfg_t cfg = {16u, 50u, 5u, 0u};
  slim_enc_t *enc;
  st_fl_t fl = {0};

  if (argc < 5) return 2;
  rate = atoi(argv[3]), gate_off = atoi(argv[4]), mic_16k = rate == 16000;
  cfg.off = (uint8_t)(gate_off != 0);
  half_n = mic_16k ? 2u * SG_HALF : SG_HALF;

#ifdef ST_SPI
  {
    extern const signed char fx_cb0[], fx_cb1[], fx_cb2[], fx_cb3[];
    host_cb = (uint8_t *)malloc(30720u);
    memcpy(host_cb, fx_cb0, 512u * 20u);
    memcpy(host_cb + 512u * 20u, fx_cb1, 512u * 20u);
    memcpy(host_cb + 1024u * 20u, fx_cb2, 256u * 20u);
    memcpy(host_cb + 1280u * 20u, fx_cb3, 256u * 20u);
    if (argc >= 6) {
      FILE *fd = fopen(argv[5], "rb");
      if (!fd) return 3;
      fseek(fd, 0, SEEK_END);
      host_deck_len = (uint32_t)ftell(fd);
      fseek(fd, 0, SEEK_SET);
      host_deck = (uint8_t *)malloc(host_deck_len);
      if (fread(host_deck, 1, host_deck_len, fd) != host_deck_len) return 3;
      fclose(fd);
      fl.deck = LIB_BASE + 16u;
    }
    g_fl = &fl;
  }
#endif

  fi = fopen(argv[1], "rb");
  fo = fopen(argv[2], "wb");
  if (!fi || !fo) return 4;
  enc = (slim_enc_t *)malloc(slim_enc_bytes());
  all_sf = (uint8_t *)malloc(cap * SLIM_BYTES);
  slim_enc_init(enc);
  sg_init(&sg, &cfg, mic_16k);

  {
    uint32_t settle_h = ST_MIC_SETTLE_MS / 5u, sh = 0;
    while (fread(blk, sizeof(int16_t), half_n, fi) == half_n) {
      int open;
      if (sh < settle_h) {
        sg_step(&sg, blk, sh >= settle_h - 10u ? 1 : 0);
        sh++;
        continue;
      }
      open = sg_step(&sg, blk, 2);
      if (fread(blk + SG_HALF, sizeof(int16_t), half_n, fi) != half_n) break;
      open |= sg_step(&sg, blk + SG_HALF, 2);
      tot_b++;
      if (open) open_b++;
      if (!started && !open && !cfg.off) continue;
      started = 1;
      if (slim_encode10(enc, blk, sf) && n_sf < cap) memcpy(all_sf + n_sf++ * SLIM_BYTES, sf, SLIM_BYTES);
      if (open) last_open = n_sf;
    }
  }
  if (started) {
    while (slim_flush(enc, sf) && n_sf < cap) memcpy(all_sf + n_sf++ * SLIM_BYTES, sf, SLIM_BYTES);
    if (!cfg.off && last_open + 3u < n_sf) n_sf = last_open + 3u;
  }
  fwrite(all_sf, SLIM_BYTES, n_sf, fo);
  fprintf(stderr, "sf=%u open=%u/%u enc_bytes=%u\n", n_sf, open_b, tot_b, slim_enc_bytes());
  fclose(fi);
  fclose(fo);
  free(enc);
  free(all_sf);
  return 0;
}
#endif
