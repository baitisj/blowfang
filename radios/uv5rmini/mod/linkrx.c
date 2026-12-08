/* linkrx: the data link with a K6 (mod/link.h, c/k6/mod/minilink.h) on the cable, without
 * Bluetooth: what the Mini hears on 440.850 is said line by line, and built --level 3 with
 * -D LINK_PING=n it sends n data packets of its own, LINK_PING_S seconds apart, which a K6
 * running minilink answers with an echo. The proof of the radio half of the Bluetooth bridge
 * (mod/ble.c -D BLE_LINK), one piece at a time.
 *
 * Lines (numbers in hex, two digits, as the K6's):
 *   link start level=2 ping=00 pa=00
 *   link rx D q=01 n=0c r=-52 w=1       a packet: type (D data, E echo), sequence, data bytes,
 *                                       level (dBm), 1: in air order, 2: its words' bytes swapped,
 *                                       3 and 4: the same with its bits inverted
 *   link d 4b3620424541434f4e203030    its data, up to 20 bytes a line
 *   link tx D q=01 r=0 bat=731/729      an over (link.h link_send's result; the battery's ten
 *                                       bits before it and keyed, mod/batt.h)
 *   link end rx=03 tx=00 bad=00 sync=0007 spur=0000 idle=0000
 *   lv -118 -71 0c=0142                 with -D LINK_LEVELS=n, every n seconds between packets:
 *                                       the weakest and the strongest level since the last line
 *                                       (dBm) and the chip's status word, to see whether the
 *                                       other radio's carrier arrives at all
 *   reg 58=3f01 59=10f8 ...             with -D LINK_TRY=n: the modem's registers as the chip holds
 *   try 1 59=10c8                       them, then every n seconds the next of six settings of
 *   try end 1 sync=0004 rx=04 bad=00    the receiver's control word (try_set below), each with
 *                                       what it heard (sync: in this setting; rx and bad: so far)
 *   try 1 58=00e9 2b=0600               with -D LINK_TRY_RX=1 as well: ten settings of the
 *                                       receiver's REG_58 (its bandwidth field) and of the
 *                                       receive audio filters in REG_2B instead, for a rate
 *                                       the chip's makers did not name (-D LINK_BAUD=4800);
 *                                       the data lines are left out, the far end's packets
 *                                       follow each other too closely there
 * -D LINK_LATE=ms: a packet's lines and the screen wait until the channel has been that long
 * without a sync or a packet (the lines of an over then come together, behind it).
 * -D LINK_GEARS=1 -D LINK_GEAR_PING=1 (with LINK_PING): each ping at the next of the link's
 * four rates, `link tx D q=01 r=0 bat=741/735 gear=2400`, and what answers is heard at it.
 * Ends after LINK_SECONDS, on a key, or when the cable says so. Returns the packets heard.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#ifndef LINK_SECONDS
#define LINK_SECONDS 120u
#endif
#ifndef LINK_PING
#define LINK_PING 0
#endif
#ifndef LINK_PING_S
#define LINK_PING_S 15u
#endif
#ifndef LINK_PA
#define LINK_PA 0u
#endif
#ifndef LINK_LATE
#define LINK_LATE 0             /* ms. At 4800 baud the next packet's sync is 113 ms behind a
                                   packet's end and the chip holds eight words (27 ms) of it:
                                   with the line said and the screen drawn in between, every
                                   second packet came with a bad check (job
                                   mini-rate-rx4800-d3000-26e143b-a, all ten receiver settings) */
#endif
#ifndef LINK_PA_SWEEP
#define LINK_PA_SWEEP 0         /* 1: ping n goes out at the nth power step of PA_SWEEP, its data
                                   "MINI PA   hh": the amplifier's bias against the level a K6 or
                                   the Pluto reads. The sweep ends with the step that reaches the
                                   image's most (image 7: the radio's own low-power bias, level 4's
                                   tx_pa_max; before: 0x20), so LINK_PING may be more than it takes.
                                   It also ends, with "link batt low", when the battery reads under
                                   LINK_BAT_MIN before a step with the amplifier on */
#endif
#ifndef LINK_BAT_MIN
#define LINK_BAT_MIN 150u       /* on the stock firmware's 8-bit scale (reading >> 2): between this
                                   radio's second and third threshold of six (145, 155) */
#endif
#ifndef LINK_PA_FIRST
#define LINK_PA_FIRST 0         /* with LINK_PA_SWEEP: the first ping's place in PA_SWEEP, to run
                                   the sweep in parts and look at the levels in between */
#endif
#ifndef LINK_GEAR_PING
#define LINK_GEAR_PING 0        /* 1 (with -D LINK_GEARS=1, not with a sweep): ping n goes out at
                                   the nth gear of link.h's four, from 2400 up and round to 1200,
                                   its data "MINI GR nnnn", and the module then listens at that
                                   rate until the next: a far end that follows the rate
                                   (pluto_bench.py tnc --baud auto --echo) answers each at its own */
#endif
#ifndef LINK_DEV_SWEEP
#define LINK_DEV_SWEEP 0        /* 1 (not with LINK_PA_SWEEP): ping n goes out with the nth gain of
                                   DEV_SWEEP in REG_70, its data "MINI DEV  hh", all at LINK_PA: the
                                   data's deviation against the gain, read on the Pluto (which needs
                                   the amplifier on: -D LINK_PA=104). The sweep ends with its last
                                   gain, so LINK_PING may be more than it takes */
#endif
#ifndef LINK_DIAG
#define LINK_DIAG 0             /* 1, for the bench: the chip's registers at the start; what each
                                   of the first four overs left changed; and every packet that
                                   did not open, kept raw and said at the end with the ms since
                                   the receiver was last armed (lines reg, reg+, ok, bad, raw) */
#endif
#ifndef LINK_LEVELS
#define LINK_LEVELS 0u
#endif
#ifndef LINK_TRY
#define LINK_TRY 0u
#endif
#ifndef LINK_TRY_RX
#define LINK_TRY_RX 0
#endif
#if LINK_TRY
static uint16_t try_ctrl = 0x00F8u;                 /* REG_59 without its command bits, as link.h's */
#define SRX_CTRL_BASE try_ctrl
#if LINK_TRY_RX
static uint16_t try_58 = 0x00E9u, try_2b = 0x0400u; /* the receiver's REG_58 and REG_2B bits, as link.h's */
#define LINK_REG58 try_58
#define LINK_2B_OR try_2b
#endif
#endif
#include "link.h"

static const mm_api_t *A;
static link_t L;

static void show(void) {
  static char rx[11] = "RX 00", tx[11] = "TX 00";
  const char *const text[4] = {"MINI LINK", rx, tx, "KEY ENDS"};
  mm_hex(rx + 3, L.n_rx, 2);
  mm_hex(tx + 3, L.n_tx, 2);
  A->lines(text, 4);
}

static void tell(int way) {
  char t[64], *p = mm_put(t, "link rx ");
  int n = L.pkt[3];
  *p++ = L.pkt[1] == ML_ECHO ? 'E' : L.pkt[1] == ML_DATA ? 'D' : '?';
  p = mm_hex(mm_put(p, " q="), L.pkt[2], 2);
  p = mm_hex(mm_put(p, " n="), (uint32_t)n, 2);
  p = mm_int(mm_put(p, " r="), L.peak2 / 2);
  p = mm_int(mm_put(p, " w="), way);
  A->say(t);
  for (int i = 0; i < n && !LINK_TRY_RX; i += 20) {
    p = mm_put(t, "link d ");
    for (int k = i; k < n && k < i + 20; k++) p = mm_hex(p, L.pkt[4 + k], 2);
    A->say(t);
  }
  L.peak2 = -400;
}

#if LINK_LATE
#define LATE_N 12               /* (an over carries ten) */
static struct {
  uint8_t pkt[ML_LEN];
  int16_t peak2;
  uint8_t way;
} late[LATE_N];
static int lates;

/* the packets kept back, said now (between packets only: L.pkt is theirs for the while) */
static void late_out(void) {
  if (!lates) return;
  for (int i = 0; i < lates; i++) {
    for (int k = 0; k < ML_LEN; k++) L.pkt[k] = late[i].pkt[k];
    L.peak2 = late[i].peak2;
    tell(late[i].way);
  }
  lates = 0;
  show();
}

static void late_keep(int way) {
  if (lates == LATE_N) late_out();
  for (int k = 0; k < ML_LEN; k++) late[lates].pkt[k] = L.pkt[k];
  late[lates].peak2 = (int16_t)L.peak2;
  late[lates++].way = (uint8_t)way;
  L.peak2 = -400;
}
#endif

#if LINK_DIAG
#define DIAG_N 12
static const uint8_t DIAG_REG[24] = {0x2B, 0x30, 0x33, 0x37, 0x3D, 0x3F, 0x40, 0x43, 0x47, 0x51, 0x52, 0x58,
                                     0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x70, 0x71, 0x72, 0x73, 0x7D, 0x7E};
static uint16_t diag_r0[24], diag_rn[4][24];
static struct {
  uint32_t ms;
  uint16_t got;
  int16_t lv;
  uint8_t raw[ML_LEN];
} diag_bad[DIAG_N];
static uint32_t diag_bads, diag_overs, diag_oks, diag_t_arm, diag_ok_ms[DIAG_N];

static void diag_read(uint16_t *r) {
  for (int i = 0; i < 24; i++) r[i] = A->fd_read(DIAG_REG[i]);
}

/* the registers of r, eight a line; with base only those that differ from it */
static void diag_regs(const char *head, const uint16_t *r, const uint16_t *base) {
  char t[96], *p = mm_put(t, head);
  int n = 0;
  for (int i = 0; i < 24; i++) {
    if (base && r[i] == base[i]) continue;
    p = mm_hex(mm_put(p, " "), DIAG_REG[i], 2);
    p = mm_hex(mm_put(p, "="), r[i], 4);
    if (++n == 8) {
      A->say(t);
      p = mm_put(t, head);
      n = 0;
    }
  }
  if (n || base) A->say(t);
}

static void diag_end(void) {
  char t[96], *p;
  for (uint32_t i = 0; i < diag_overs; i++) {
    p = mm_hex(mm_put(t, "reg+ "), i + 1, 1);
    diag_regs(t, diag_rn[i], diag_r0);
  }
  for (uint32_t i = 0; i < diag_oks; i++) {
    p = mm_int(mm_put(t, "ok ms="), (int32_t)diag_ok_ms[i]);
    A->say(t);
  }
  for (uint32_t i = 0; i < diag_bads; i++) {
    p = mm_hex(mm_put(t, "bad "), i + 1, 1);
    p = mm_int(mm_put(p, " ms="), (int32_t)diag_bad[i].ms);
    p = mm_int(mm_put(p, " got="), diag_bad[i].got);
    p = mm_int(mm_put(p, " r="), diag_bad[i].lv / 2);
    A->say(t);
    for (int k = 0; k < ML_LEN; k += 32) {
      p = mm_hex(mm_put(t, "raw "), i + 1, 1);
      *p++ = ' ';
      for (int j = k; j < k + 32; j++) p = mm_hex(p, diag_bad[i].raw[j], 2);
      A->say(t);
    }
  }
}
#endif

#if LINK_TRY
/* For the bench: the receiver's control word REG_59 in turn. Its preamble field decides which
 * packets a BK4829 finds (docs/uv21-sotto1200.md: at 15 never the first after silence when the
 * sender's preamble is 16 bytes, at 12 or 4 every time, at a price later in a burst), and bit
 * 10 turns the received bits over, should the chip's sync search mind the polarity after all. */
#if LINK_TRY_RX
#define TRY_N 10
#else
#define TRY_N 6
#endif
static void try_regs(const char *head, const uint8_t *r, int n) {
  char t[96], *p = mm_put(t, head);
  for (int i = 0; i < n; i++) {
    p = mm_hex(mm_put(p, " "), r[i], 2);
    p = mm_hex(mm_put(p, "="), A->fd_read(r[i]), 4);
  }
  A->say(t);
}
#if LINK_TRY_RX
/* REG_58's receive bandwidth field (bits 3:1; the makers name 0 for FSK at 1200, 4 for 2400, 1
 * and 2 for tone modes, the rest nothing), and before those the link's own setting with more
 * of the receive audio's filters off: REG_2B bit 10 the 300 Hz high-pass (always off here), bit
 * 9 the 3 kHz low-pass, bit 8 the de-emphasis. */
static void try_set(int v) {
  static const uint16_t r58[TRY_N] = {0x00E9,
                                      0x00E9,
                                      0x00E9,
                                      0x00E1,
                                      0x00E3,
                                      0x00E5,
                                      0x00E7,
                                      0x00EB,
                                      0x00ED,
                                      0x00EF};
  static const uint16_t r2b[TRY_N] = {0x0400,
                                      0x0600,
                                      0x0700,
                                      0x0700,
                                      0x0700,
                                      0x0700,
                                      0x0700,
                                      0x0700,
                                      0x0700,
                                      0x0700};
  static const uint8_t shown[2] = {0x58, 0x2B};
  char t[16];
  try_58 = r58[v];
  try_2b = r2b[v];
  if (L.armed) A->fd_write(0x2B, L.r2b);            /* the filter bits of the setting before are not kept */
  link_arm(A, &L);
  mm_hex(mm_put(t, "try "), (uint32_t)v, 1);
  try_regs(t, shown, 2);
}
#else
static void try_set(int v) {
  static const uint16_t ctrl[TRY_N] = {0x00F8, 0x00C8, 0x04F8, 0x04C8, 0x0048, 0x0448};
  static const uint8_t shown[1] = {0x59};
  char t[16];
  try_ctrl = ctrl[v];                               /* (bit 3: the 4-byte sync) */
  link_arm(A, &L);
  mm_hex(mm_put(t, "try "), (uint32_t)v, 1);
  try_regs(t, shown, 1);
}
#endif
static void try_end(int v) {
  char t[64], *p = mm_hex(mm_put(t, "try end "), (uint32_t)v, 1);
  p = mm_hex(mm_put(p, " sync="), L.rx.syncs, 4);
  p = mm_hex(mm_put(p, " rx="), L.n_rx, 2);
  p = mm_hex(mm_put(p, " bad="), L.n_bad, 2);
  A->say(t);
}
#endif

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[80], *p;
  uint32_t t0, t_poll;
#if LINK_LEVELS
  uint32_t t_lv, t_said;
  int lo = 0, hi = -400;
#endif
#if LINK_TRY
  uint32_t t_try;
  int v = 0;
#endif
#if LINK_LATE
  uint32_t t_late = 0;
#endif
#if LINK_PING
  uint32_t t_ping, pings = 0;
#endif
  (void)ram;
  (void)ram_len;
  A = api;
  p = mm_int(mm_put(t, "link start level="), api->level);
  p = mm_hex(mm_put(p, " ping="), LINK_PING, 2);
  p = mm_hex(mm_put(p, " pa="), LINK_PA, 2);
  if (LINK_BAUD != ML_BAUD) mm_hex(mm_put(mm_int(mm_put(p, " baud="), (int32_t)LINK_BAUD), " 72="), SR_72, 4);
  api->say(t);
  link_arm(api, &L);
#if LINK_DIAG
  diag_read(diag_r0);
  diag_regs("reg", diag_r0, 0);
  diag_t_arm = api->ms();
#endif
#if LINK_TRY
  {
    static const uint8_t a[9] = {0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x72, 0x3F};
    static const uint8_t b[9] = {0x30, 0x31, 0x24, 0x43, 0x47, 0x7E, 0x2B, 0x74, 0x75};
    try_regs("reg", a, 9);
    try_regs("reg", b, 9);
    try_set(0);
  }
#endif
  show();
  t0 = t_poll = api->ms();
#if LINK_TRY
  t_try = t0;
#endif
#if LINK_LEVELS
  t_lv = t_said = t0;
#endif
#if LINK_PING
  t_ping = t0 + 3000u;
#endif
  for (;;) {
    uint32_t now = api->ms();
#if LINK_DIAG
    uint32_t was_bad = L.n_bad;
#endif
    int way = link_poll(api, &L);
#if LINK_DIAG
    if (way && diag_oks < DIAG_N) diag_ok_ms[diag_oks++] = now - diag_t_arm;
    if (L.n_bad != was_bad && diag_bads < DIAG_N) {
      diag_bad[diag_bads].ms = now - diag_t_arm;
      diag_bad[diag_bads].got = (uint16_t)L.rx.got;
      diag_bad[diag_bads].lv = (int16_t)L.peak2;
      for (int i = 0; i < ML_LEN; i++) diag_bad[diag_bads].raw[i] = L.rx.raw[i];
      diag_bads++;
    }
#endif
#if LINK_LATE
    if (way) late_keep(way);
    if (way || L.rx.in_pkt) t_late = now;
    if (lates && now - t_late >= LINK_LATE) late_out();
#else
    if (way) {
      tell(way);
      show();
    }
#endif
#if LINK_LEVELS
    if (now - t_lv >= 5u && !L.rx.in_pkt) {          /* a level every 5 ms, a short line of them */
      int lv = mm_rssi2(api);
      t_lv = now;
      if (lv < lo) lo = lv;
      if (lv > hi) hi = lv;
      if (now - t_said >= LINK_LEVELS * 1000u) {
        t_said = now;
        p = mm_int(mm_put(t, "lv "), lo / 2);
        p = mm_int(mm_put(p, " "), hi / 2);
        p = mm_hex(mm_put(p, " 0c="), api->fd_read(0x0C), 4);
        api->say(t);
        lo = 0, hi = -400;
      }
    }
#endif
#if LINK_TRY
    if (now - t_try >= LINK_TRY * 1000u && !L.rx.in_pkt && v < TRY_N - 1) {
      t_try = now;
#if LINK_LATE
      late_out();
#endif
      try_end(v);
      try_set(++v);
    }
#endif
    if (now - t_poll >= 20u && !L.rx.in_pkt) {
      t_poll = now;
      if (api->poll() || (api->keys() & 0x3FFu) != MM_KEY_NONE || now - t0 >= LINK_SECONDS * 1000u) break;
    }
#if LINK_PING
    if (pings < LINK_PING && !L.rx.in_pkt && (int32_t)(now - t_ping) >= 0) {
      uint32_t q, said_pa = LINK_PA;                 /* the over's number and step, as its line says them */
#if LINK_PA_SWEEP
      static const uint8_t PA_SWEEP[] = {0,   1,   2,   4,   8,   12,  16,  24,  32,  40,  48,  56,  64,
                                         72,  80,  88,  96,  104, 112, 120, 128, 136, 144, 152, 160, 168,
                                         176, 184, 192, 200, 208, 216, 224, 232, 240, 248, 255};
      static uint8_t d[12] = "MINI PA   ";
      uint32_t at = pings + LINK_PA_FIRST, pa, most = MM_TX_PA_MAX;
      int r;
#if MM_NEED_LEVEL >= 4
      most = api->tx_pa_max();
#endif
      pa = PA_SWEEP[at < sizeof PA_SWEEP ? at : sizeof PA_SWEEP - 1];
      if (pa && (batt_now(api) >> 2) < LINK_BAT_MIN) {
        api->say("link batt low");
        pings = LINK_PING;
        continue;
      }
      pings++;
      if (pa >= most) {                              /* the image's most: the sweep's last step */
        pa = most;
        pings = LINK_PING;
      }
      q = at + 1u;
      mm_hex((char *)d + 10, pa, 2);
      said_pa = pa;
      r = link_send(api, &L, ML_DATA, (int)q, d, 12, pa);
#elif LINK_DEV_SWEEP
      static const uint8_t DEV_SWEEP[] = {16,
                                          24,
                                          32,
                                          40,
                                          48,
                                          56,
                                          64,
                                          80,
                                          96,
                                          127};
      static uint8_t d[12] = "MINI DEV  ";
      uint32_t at = pings, gain;
      int r;
      gain = DEV_SWEEP[at < sizeof DEV_SWEEP ? at : sizeof DEV_SWEEP - 1];
      pings++;
      if (at + 1u >= sizeof DEV_SWEEP) pings = LINK_PING;
      q = at + 1u;
      mm_hex((char *)d + 10, gain, 2);
      said_pa = gain;
      link_txgain = (uint16_t)(0x0080u | gain);
      r = link_send(api, &L, ML_DATA, (int)q, d, 12, LINK_PA);
      link_txgain = LINK_TXGAIN;
#elif LINK_GEAR_PING
      static uint8_t d[12] = "MINI GR     ";
      const link_gear_t *g = &LINK_GEAR[(pings + LINK_GEAR_HOME) % LINK_GEAR_N];
      int r;
      pings++;
      q = pings;
      for (uint32_t k = 0, b = g->baud; k < 4; k++, b /= 10u) d[11 - k] = (uint8_t)('0' + b % 10u);
      said_pa = g->baud;
      link_gear(g->baud, g->reg72, g->txgain);       /* (the over's end arms the receiver at it) */
      r = link_send(api, &L, ML_DATA, (int)q, d, 12, LINK_PA);
#else
      static uint8_t d[12] = "MINI PING ";
      int r;
      pings++;
      q = pings;
      mm_hex((char *)d + 10, pings, 2);
      r = link_send(api, &L, ML_DATA, (int)pings, d, 12, LINK_PA);
#endif
      p = mm_hex(mm_put(t, "link tx D q="), q, 2);
      p = mm_int(mm_put(p, " r="), r);
      p = link_tx_bat(p, L.bat_idle, L.bat_tx);
      if (LINK_PA_SWEEP) mm_hex(mm_put(p, " pa="), said_pa, 2);
      if (LINK_DEV_SWEEP) mm_hex(mm_put(p, " gain="), said_pa, 2);
      if (LINK_GEAR_PING) mm_int(mm_put(p, " gear="), (int32_t)said_pa);
      api->say(t);
      show();
      if (r == -4) break;
#if LINK_DIAG
      if (diag_overs < 4) diag_read(diag_rn[diag_overs++]);
      diag_t_arm = api->ms();
#endif
      t_ping = api->ms() + LINK_PING_S * 1000u;
    } else
#endif
      api->delay_us(500);
  }
  link_off(api, &L);
#if LINK_LATE
  late_out();
#endif
#if LINK_TRY
  try_end(v);
#endif
#if LINK_DIAG
  diag_end();
#endif
  p = mm_hex(mm_put(t, "link end rx="), L.n_rx, 2);
  p = mm_hex(mm_put(p, " tx="), L.n_tx, 2);
  p = mm_hex(mm_put(p, " bad="), L.n_bad, 2);
  p = mm_hex(mm_put(p, " sync="), L.rx.syncs, 4);
  p = mm_hex(mm_put(p, " spur="), L.rx.spur, 4);
  p = mm_hex(mm_put(p, " idle="), L.rx.idle_done, 4);
  api->say(t);
  return (int)L.n_rx;
}
