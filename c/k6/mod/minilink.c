/* minilink: the K6's end of a data link with the UV-5R Mini (Jeff, 2026-12-07: "send and
   receive data between the K6 through the UV5R Mini by way of serial bluetooth"). The Mini
   bridges its Bluetooth serial pipe to this radio: what a phone or PC writes there goes out
   from the Mini as a packet, and what this radio sends comes out of the pipe.

   The packet is c/k6/mod/minilink.h's: 64 bytes through the FD6818's own FSK modem, PHY D
   (plain FSK at 2400 baud, the pager's fast rung: the Mini's BK4829 cannot read the FFSK
   tones gw.c uses), behind 64 bytes of preamble. The module listens on the pager's frequency,
   which must be 440.850 MHz, and

   - says every packet it hears on the cable, its data in hex;
   - answers a ML_DATA packet with a ML_ECHO carrying "E:" and the bytes it heard (ML_ECHO_ON),
     so the far end sees its own data come back through both radios;
   - sends a ML_DATA packet of its own, "K6 BEACON nn", every ML_BEACON_S seconds, ML_BEACONS
     times (0: never), for a far end that can only listen.

   An over is gw.c's: the channel clear for ML_CLEAR_MS (under ML_CLEAR_DBM, or under the last
   packet heard less ML_CLEAR_UNDER dB when the far end is weaker), tx_on, a lead, the packet twice, then
   AG7EW in MCW on the tone oscillator, as every transmission identifies. ML_PA 0 (the default)
   turns the PA off right after tx_on, as rangetx_lo does: only the chip's leak goes out, which
   is plenty across a bench and the lowest power the K6 has. A key held ends the module, and a
   key pressed during an over keys down at once. It listens for ML_SECONDS; with ML_QUIET_S
   it returns as soon as that many seconds have passed since the last packet it heard (and
   answered), so a bench job need not wait out the rest.

   Lines (the cable's "K6 MOD say"; numbers in hex, two digits):
     ml start hz=440850000 beacon=20 pa=0
     ml rx D q=01 n=0c r=-52 w=1         a packet: its type (D, E), sequence, data bytes, the
                                         level (dBm), 1: in air order, 2: its words' bytes swapped,
                                         3 and 4: the same with its bits inverted
     ml d 4b3620424541434f4e203031      its data, up to 20 bytes a line
     ml tx E q=01 r=0                    an over: 0, -2 the channel stayed busy, -3 tx_on
                                         refused, -4 a key ended it
     ml end rx=03 tx=05 bad=00           packets heard, overs sent, packets whose check failed
   Returns the packets heard, or -3 (an image without the transmitter), -6 (not on 440.850).

   Build: python -m modem.k6 mod out.wav c/k6/mod/minilink.c --api-level 3 --key-file KEY.
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 3
#include "../k6_mod.h"
#include "minilink.h"
K6_MODULE_NAME("MINI LINK");

#ifndef ML_SECONDS
#define ML_SECONDS 300          /* how long it listens */
#endif
#ifndef ML_QUIET_S
#define ML_QUIET_S 0            /* once a packet was heard: end when this many s pass with no other
                                   (0: listen for all of ML_SECONDS). For a test in one bench job:
                                   the module returns soon after the far end has finished */
#endif
#ifndef ML_BEACON_S
#define ML_BEACON_S 0           /* a packet of its own this often, s (0: never) */
#endif
#ifndef ML_BEACONS
#define ML_BEACONS 10
#endif
#ifndef ML_ECHO_ON
#define ML_ECHO_ON 1
#endif
#ifndef ML_PA
#define ML_PA 0                 /* 0: the PA off while keyed, only the chip's leak */
#endif
#ifndef ML_ALT
#define ML_ALT 0                /* 1, for a bench: overs with an even sequence number go out the
                                   plain way, the chip's own 16 bytes of preamble and sync */
#endif
#define ML_CLEAR_DBM -90
#define ML_CLEAR_UNDER 6        /* dB: the channel counts as busy down to this far under the last
                                   packet heard, when that is lower than ML_CLEAR_DBM (the Mini
                                   with its amplifier off reads -93 here, and its over goes on
                                   for seconds after the packet: its second copy and the ID) */
#define ML_CLEAR_MIN_DBM -110   /* and never lower than this, which is still over the floor */
#define ML_CLEAR_MS 500
#define ML_CLEAR_WAIT_MS 15000
#define ML_OVER_MS 8000         /* tx_on's limit: lead, 2 packets, the ID (about 3.7 s) */
#define ML_LEAD_MS 500
#define MCW_UNIT_MS 48          /* 25 wpm */
#define MCW_WORD 8260           /* 800 Hz on tone 1 (x 10.32444) */
#define MCW_ON 0xBC00           /* REG_70: tone 1 on, gain 60 */

/* FD6818 registers (BK4819 numbering) and values, as the pager's own FSK path and gw.c */
#define R_IRQ 0x02
#define R_STATUS 0x0C
#define R_IRQ_EN 0x3F
#define R_FSK_CFG 0x58
#define R_FSK_CTRL 0x59
#define R_FIFO 0x5F
#define R_TONE 0x70
#define R_TONE1 0x71
#define IRQ_TX_DONE 0x8000
#define IRQ_RX_DONE 0x2000
#define IRQ_RX_FULL 0x1000
#define IRQ_RX_SYNC 0x0002
#define CTRL_BASE 0x00F8        /* 16 preamble bytes, 4-byte sync, no scrambler */
#define CTRL_CLR 0xC000
#define CTRL_CLR_RX 0x4000
#define CTRL_RX_EN 0x1000
#define CTRL_TX_EN 0x0800

typedef struct {
  const k6_api_t *api;
  uint8_t rx[ML_LEN], tx[ML_LEN], in[ML_LEN];
  uint8_t rxn, rx_on, seq;
  uint32_t t_sync, t_rd, n_rx, n_tx, n_bad;
  int r2b;                              /* REG_2B as the module found it */
  int quiet;                            /* the channel is busy from this level up, dBm */
  char ln[64];
} ml_t;

/* PHY D (plain FSK, 2400 baud), listening for 64-byte packets: register, value */
static const uint16_t PHY_D[] = {
    R_IRQ_EN,   0,
    R_FSK_CTRL, CTRL_BASE,
    R_FSK_CFG,  ML_REG58,
    0x72,       ML_REG72,
    0x5A,       0x076B,         /* the sync word */
    0x5B,       0x3E36,
    0x5C,       0x5625,         /* the chip's CRC off */
    0x5D,       0x3F00,         /* 64 bytes */
    0x5E,       0x0203,         /* RX almost full at 3 words */
};
/* for a packet on the air (minilink.h): the chip's own sync word made four more bytes of
   preamble, the FIFO's bytes, the deviation */
static const uint16_t SEND[] = {
    0x5A,       0x5555,
    0x5B,       0x5555,
    0x5D,       (ML_AIR - 1) << 8,
    R_TONE,     ML_TXGAIN,
};
#if ML_ALT
static const uint16_t SEND_PLAIN[] = {
    0x5A,       0x076B,
    0x5B,       0x3E36,
    0x5D,       0x3F00,
    R_TONE,     ML_TXGAIN,
};
#endif
/* listen for the next packet */
static const uint16_t ARM[] = {
    R_FSK_CTRL, CTRL_BASE | CTRL_CLR_RX,
    R_FSK_CTRL, CTRL_BASE | CTRL_RX_EN,
    R_IRQ,      0,
    R_IRQ_EN,   IRQ_RX_DONE | IRQ_RX_FULL | IRQ_RX_SYNC,
};
/* the modem off, the tone oscillator off */
static const uint16_t QUIET[] = {
    R_FSK_CTRL, CTRL_BASE,
    R_IRQ_EN,   0,
    R_FSK_CFG,  0,
    R_TONE,     0,
    R_TONE1,    0,
};
/* A G 7 E W: a leading 1, then a bit an element (1 dash) */
static const uint8_t ID[5] = {5, 14, 56, 2, 11};

static char *put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  return p;
}

static char *hex2(char *p, uint32_t v) {
  *p++ = "0123456789abcdef"[(v >> 4) & 15];
  *p++ = "0123456789abcdef"[v & 15];
  return p;
}

/* -dbm in decimal, without a divide: levels are -1 to -199 */
static char *level(char *p, int dbm) {
  uint32_t v = (uint32_t)(dbm < 0 ? -dbm : dbm), h, t;
  if (dbm < 0) *p++ = '-';
  if (v > 199) v = 199;
  h = (v * 41u) >> 12;                  /* v / 100, for v up to 199 */
  v -= h * 100u;
  t = (v * 205u) >> 11;                 /* v / 10, for v up to 99 */
  v -= t * 10u;
  if (h) *p++ = (char)('0' + h);
  if (h || t) *p++ = (char)('0' + t);
  *p++ = (char)('0' + v);
  return p;
}

static void say(ml_t *c, char *p) {
  *p = 0;
  c->api->say(c->ln);
}

static int rssi(ml_t *c) { return KM_RSSI_DBM(c->api->fd_read(0x67)); }

static void fd(ml_t *c, int reg, int v) { c->api->fd_write((uint8_t)reg, (uint16_t)v); }

static void fd_list(ml_t *c, const uint16_t *t, int n) {
  while (n > 0) {
    fd(c, t[0], t[1]);
    t += 2;
    n -= 2;
  }
}

static void rf_rearm(ml_t *c) {
  fd_list(c, ARM, sizeof ARM / 2);
  c->rx_on = 0;
  c->rxn = 0;
}

/* the receiver's set-up. REG_2B: no DC cancellation after the demodulator and no 300 Hz
   high-pass, as the pager listens to D/2400 (pager.rs AF_DC_CANCEL, AF_HPF_OFF) */
static void rf_arm(ml_t *c) {
  fd(c, 0x2B, (c->r2b & ~0x4000) | 0x0400);
  fd_list(c, PHY_D, sizeof PHY_D / 2);
  rf_rearm(c);
}

static void rf_take(ml_t *c, int n) {
  if (n > 32 - c->rxn) n = 32 - c->rxn;
  while (n-- > 0) {
    uint32_t w = c->api->fd_read(R_FIFO);
    c->rx[2 * c->rxn] = (uint8_t)w;     /* the low byte came first on air */
    c->rx[2 * c->rxn + 1] = (uint8_t)(w >> 8);
    c->rxn++;
  }
  c->t_rd = c->api->ms();
}

/* Poll the FSK receiver (gw.c's rf_poll): 1 or 2 (ml_open's) when c->in holds a packet of ours.
   Words come off the 8-word FIFO 3 at a time on its almost-full interrupt, the rest at RX-done,
   and by time if the interrupt stalls. */
static int rf_poll(ml_t *c) {
  const k6_api_t *api = c->api;
  uint32_t f = 0, now = api->ms();
  int ok = 0;
  if (api->fd_read(R_STATUS) & 1) {
    fd(c, R_IRQ, 0);
    f = api->fd_read(R_IRQ);
  } else {
    api->delay_us(1000);                /* (a word takes 6.7 ms; the FIFO holds 8) */
  }
  if (f & IRQ_RX_SYNC) {
    c->rx_on = 1;
    c->rxn = 0;
    c->t_sync = c->t_rd = now;
  }
  if (!c->rx_on) {
    if (f & IRQ_RX_DONE) rf_rearm(c);
    return 0;
  }
  /* an almost-full this soon after a read is spurious (the pager's Y_GUARD, gw.c) */
  if ((f & IRQ_RX_FULL) && (!c->rxn || now - c->t_rd >= 10)) rf_take(c, 3);
  else if (now - c->t_rd > 27 && (((now - c->t_sync) * 154) >> 10) > (uint32_t)c->rxn + 1)
    rf_take(c, 1);                      /* 4 word times and no interrupt: one by time */
  if (f & IRQ_RX_DONE) rf_take(c, 8);
  if (c->rxn < 32 && !(f & IRQ_RX_DONE) && now - c->t_sync < 500) return 0;
  if (c->rxn >= 32) {
    ok = ml_open(c->rx, c->in);
    if (!ok) c->n_bad++;
  }
  rf_rearm(c);
  return ok;
}

/* wait ms; a key pressed while keyed ends the over (the TX rules): -4 */
static int rf_wait(ml_t *c, uint32_t ms) {
  uint32_t t0 = c->api->ms();
  while (c->api->ms() - t0 < ms) {
    if (c->api->key_down()) return -4;
    c->api->delay_us(4000);
  }
  return 0;
}

/* the packet in c->tx on the air; plain: without the FIFO's preamble and sync (ML_ALT) */
static int rf_send_packet(ml_t *c, int plain) {
  int i = 0, r;
#if ML_ALT
  if (plain) {
    fd_list(c, SEND_PLAIN, sizeof SEND_PLAIN / 2);
    i = ML_PRE + 4;
  } else
#endif
    fd_list(c, SEND, sizeof SEND / 2);
  (void)plain;
  fd(c, R_IRQ_EN, IRQ_TX_DONE);
  fd(c, R_FSK_CTRL, CTRL_BASE | CTRL_CLR);
  fd(c, R_FSK_CTRL, CTRL_BASE);
  for (; i < ML_AIR; i += 2)            /* the low byte goes out first */
    fd(c, R_FIFO, ml_air(c->tx, i) | ml_air(c->tx, i + 1) << 8);
  if ((r = rf_wait(c, 20)) != 0) return r;
  fd(c, R_FSK_CTRL, CTRL_BASE | CTRL_TX_EN);
  for (i = 0; i < 200 && !(c->api->fd_read(R_STATUS) & 1); i++)
    if ((r = rf_wait(c, 5)) != 0) return r;
  fd(c, R_IRQ, 0);
  fd(c, R_FSK_CTRL, CTRL_BASE);
  return rf_wait(c, 60);
}

/* AG7EW in MCW on the tone oscillator */
static int rf_mcw(ml_t *c) {
  int r, i;
  fd(c, R_TONE1, MCW_WORD);
  if ((r = rf_wait(c, 200)) != 0) return r;
  for (i = 0; i < 5; i++) {
    int code = ID[i], b;
    for (b = 7; !(code >> b); b--) {}
    while (b--) {
      fd(c, R_TONE, MCW_ON);
      if ((r = rf_wait(c, ((code >> b) & 1 ? 3 : 1) * MCW_UNIT_MS)) != 0) return r;
      fd(c, R_TONE, 0);
      if ((r = rf_wait(c, (b ? 1 : 3) * MCW_UNIT_MS)) != 0) return r;
    }
  }
  return 0;
}

/* One over: the packet in c->tx (framed and whitened) twice, then the ID */
static int rf_over(ml_t *c, int type, int seq) {
  const k6_api_t *api = c->api;
  uint32_t t0, clear;
  int r = 0, i;
  char *p;
  t0 = clear = api->ms();
  while (!r && api->ms() - clear < ML_CLEAR_MS) {
    if (rssi(c) >= c->quiet) clear = api->ms();
    if (api->ms() - t0 > ML_CLEAR_WAIT_MS) r = -2;
    if (api->key_down()) r = -4;
    api->delay_us(10000);
  }
  if (!r && api->tx_on(ML_OVER_MS) != 0) r = -3;
  if (!r) {
    if (!ML_PA) api->tx_pa(0);
    r = rf_wait(c, ML_LEAD_MS);
    fd_list(c, PHY_D, sizeof PHY_D / 2);
    for (i = 0; i < 2 && !r; i++) r = rf_send_packet(c, ML_ALT && !(seq & 1));
    fd_list(c, QUIET, sizeof QUIET / 2);
    if (!r) r = rf_mcw(c);
    fd_list(c, QUIET, sizeof QUIET / 2);
    api->tx_off();
    c->n_tx++;
  }
  p = put(c->ln, "ml tx ");
  *p++ = type == ML_ECHO ? 'E' : 'D';
  p = hex2(put(p, " q="), (uint32_t)seq);
  p = put(p, " r=");
  if (r) *p++ = '-';
  *p++ = (char)('0' - r);
  say(c, p);
  rf_arm(c);
  return r;
}

/* the packet in c->in, on the cable */
static void tell(ml_t *c, int way, int dbm) {
  char *p = put(c->ln, "ml rx ");
  int n = c->in[3], i, k;
  *p++ = c->in[1] == ML_ECHO ? 'E' : c->in[1] == ML_DATA ? 'D' : '?';
  p = hex2(put(p, " q="), c->in[2]);
  p = hex2(put(p, " n="), (uint32_t)n);
  p = level(put(p, " r="), dbm);
  p = put(p, " w=");
  *p++ = (char)('0' + way);
  say(c, p);
  for (i = 0; i < n; i += 20) {
    p = put(c->ln, "ml d ");
    for (k = i; k < n && k < i + 20; k++) p = hex2(p, c->in[4 + k]);
    say(c, p);
  }
}

static void screen(ml_t *c) {
  char *p;
  if (c->api->level < 6) return;
  c->api->lcd_text(0, "MINI LINK  440.850");
  p = hex2(put(c->ln, "RX "), c->n_rx);
  p = hex2(put(p, "  TX "), c->n_tx);
  *p = 0;
  c->api->lcd_text(2, c->ln);
  c->api->lcd_text(5, "HOLD A KEY: END");
  c->api->lcd_flush();
}

__attribute__((noinline)) static int run(const k6_api_t *api, ml_t *c) {
  static const char BEACON[] = "K6 BEACON ";
  uint8_t d[ML_MAX];
  uint32_t t0, t_beacon, t_heard = 0, beacons = 0, held = 0;
  uint8_t *z = (uint8_t *)c;
  unsigned i;
  int way, n, peak = -160, lv;
  char *p;
  for (i = 0; i < sizeof *c; i++) z[i] = 0;
  c->api = api;
  p = put(c->ln, "ml start hz=440850000 beacon=");
  p = hex2(p, ML_BEACON_S);
  p = put(p, " pa=");
  *p++ = (char)('0' + ML_PA);
  say(c, p);
  screen(c);
  c->r2b = api->fd_read(0x2B);
  c->quiet = ML_CLEAR_DBM;
  rf_arm(c);
  t0 = api->ms();
  t_beacon = t0 + 3000;
  while (api->ms() - t0 < ML_SECONDS * 1000u) {
    if (ML_QUIET_S && c->n_rx && api->ms() - t_heard >= ML_QUIET_S * 1000u) break;
    if (api->key_down()) {
      if (++held > 200) break;          /* about a quarter second of a key */
    } else {
      held = 0;
    }
    lv = rssi(c);
    if (c->rx_on && lv > peak) peak = lv;
    way = rf_poll(c);
    if (way) {
      c->n_rx++;
      tell(c, way, peak);
      c->quiet = peak - ML_CLEAR_UNDER < ML_CLEAR_DBM ? peak - ML_CLEAR_UNDER : ML_CLEAR_DBM;
      if (c->quiet < ML_CLEAR_MIN_DBM) c->quiet = ML_CLEAR_MIN_DBM;
      peak = -160;
      screen(c);
      if (ML_ECHO_ON && c->in[1] == ML_DATA) {
        n = c->in[3];
        d[0] = 'E', d[1] = ':';
        if (n > ML_MAX - 2) n = ML_MAX - 2;
        for (i = 0; i < (unsigned)n; i++) d[2 + i] = c->in[4 + i];
        ml_frame(c->tx, ML_ECHO, c->in[2], d, n + 2);
        if (rf_over(c, ML_ECHO, c->in[2]) == -4) break;
        screen(c);
      }
      t_heard = api->ms();              /* (behind the echo: the quiet counts from its end) */
    } else if (ML_BEACON_S && beacons < ML_BEACONS && !c->rx_on &&
               (int32_t)(api->ms() - t_beacon) >= 0) {
      n = 0;
      while (BEACON[n]) d[n] = (uint8_t)BEACON[n], n++;
      d[n++] = (uint8_t)"0123456789abcdef"[(beacons >> 4) & 15];
      d[n++] = (uint8_t)"0123456789abcdef"[beacons & 15];
      c->seq++;
      ml_frame(c->tx, ML_DATA, c->seq, d, n);
      if (rf_over(c, ML_DATA, c->seq) == -4) break;
      beacons++;
      t_beacon = api->ms() + ML_BEACON_S * 1000u;
      screen(c);
    }
  }
  fd_list(c, QUIET, sizeof QUIET / 2);
  fd(c, 0x2B, c->r2b);
  p = hex2(put(c->ln, "ml end rx="), c->n_rx);
  p = hex2(put(p, " tx="), c->n_tx);
  p = hex2(put(p, " bad="), c->n_bad);
  say(c, p);
  return (int)c->n_rx;
}

int k6_main(const k6_api_t *api) {
  ml_t st;
  if (api->level < 3) return -3;
  if (api->rx_hz() != ML_HZ) return -6;
  return run(api, &st);
}
