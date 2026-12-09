/* hssotto.c: the headset's voice into sotto, out on the air (docs/uv5rmini-headset.md, step 4).
 * Image 8 (module level 5). The headset host is mod/hshost.c, built in (HS_APP); this adds:
 *
 *   - the CPU at 96 MHz while Bluetooth runs, its bus to the BK4829 checked (mod/hs_clk.h);
 *   - each talk (the headset's button, AT+BVRA, or the radio's PTT) coded by the slim sotto 1200
 *     encoder as it comes in: a superframe (6 bytes) every 40 ms, up to HS_TALK_S seconds;
 *   - a talk spoken while earlier ones still go out is coded too and queued behind them (up to
 *     HS_TQ talks and HS_TALK_S seconds in all; past that "hs sotto busy" and it is not coded);
 *     no new over starts while a talk is being coded;
 *   - when the talk ends, the superframes go out as link packets (mod/link.h: plain FSK at
 *     2400 baud on 440.850, each packet twice, AG7EW in Morse at the end of every over, the
 *     image's transmit gate), six superframes a packet, up to five packets an over.
 *
 * A packet's data (ML_MAX = 40 bytes): 'S', the first superframe's number (2 bytes, low first,
 * counted from its own talk's start), the count (1..6), then the superframes; a packet never
 * carries two talks. -D LINK_WIDE=1: ML_WIDE packets of 58 bytes, the count 1..9, behind each over's
 * first packet, which stays a plain one with the call sign in it (an over cut short, by a stop or
 * the image's time, still carries an ident).
 *
 * Lines on the cable, beside hshost's and hs_clk.h's:
 *   hs sotto talk=N sf=N slim=MEAN/MAX us full=N    when a talk ends (the encoder's time, 10 ms block)
 *   hs air seq=N first=N n=N HEX                    each packet as it is handed to the link
 *   hs over r=N pkts=N bat=IDLE/KEYED               each over (r 0 sent, -2 busy channel, -3 refused)
 *   hs sotto busy                                   a talk not coded: the queue is full (once)
 *   hs sotto end overs=N pkts=N left=N
 * Builds: -D HS_PA=N the image's power step (default 0); -D HS_TALK_S (default 20);
 * -D HS_CLK_MHZ (default 96; 48 leaves the clock alone); -D HS_RESET_END=1 ends by the watchdog's
 * reset, as mod/clk.c does, so the image comes back at the bootloader's clocks whatever happened;
 * -D HS_TALKS=N ends the module once N talks have gone out (a bench run: 1).
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#include "hshost.c"
#define LINK_TXGAIN 0x00C0u             /* 3 kHz at 2400 baud (the gears' gain; docs/uv5rmini-characteristics.md) */
#define LINK_ID_RULES 1                 /* the call sign only on some overs (HS_ID_MS) */
#include "link.h"
#include "slim_mini.h"
#include "slim_small.h"
#include "../../../c/fixed/sotto_fx_slim.c"
#include "../../../c/fixed/fx_tables.c"

#ifndef HS_PA
#define HS_PA 0
#endif
#ifndef HS_TALK_S
#define HS_TALK_S 20
#endif
#ifndef HS_TALKS                        /* N: the module ends once N talks have gone out (0: at HS_SECONDS) */
#define HS_TALKS 0
#endif
#ifndef HS_RESET_END                    /* 1: end by the watchdog's reset (as mod/clk.c), so the image */
#define HS_RESET_END 0                  /* always comes back at the bootloader's clocks: a sure way back */
#endif
#ifndef HS_ID_MS                        /* the call sign: on the over that ends what waits, and on */
#define HS_ID_MS 540000u                /* any over this long after the first one without it (9 min, */
#endif                                  /* inside the 10 of 97.119); not on every over (Jeff, 12-08) */
#define HS_Q_SF (HS_TALK_S * 25)        /* 25 superframes a second */
#if LINK_WIDE
#define HS_PKT_SF 9                     /* 9 x 6 + 4 = ML_WIDE_MAX */
#define HS_PKT_TYPE ML_WIDE
#else
#define HS_PKT_SF 6                     /* 6 x 6 + 4 = ML_MAX */
#define HS_PKT_TYPE ML_DATA
#endif
#define HS_AIR_TAG 'S'

#include "hs_clk.h"

/* ---- the app ---- */
static slim_enc_t *enc;
static link_t lk;
static link_tx_t tx;
static uint8_t q[HS_Q_SF * SLIM_BYTES];
static uint32_t q_n, q_sent;            /* superframes queued (every talk waiting); handed to the link */
#define HS_TQ 8                         /* talks waiting at once */
static uint32_t t_at[HS_TQ], t_cnt, t_cur;   /* where each waiting talk starts in q; the one being coded */
static int16_t blk[80];
static uint32_t blk_n, talking, n_full, slim_sum, slim_max, slim_blocks, n_talks;
static uint32_t n_overs, n_pkts, seq, n_ids;
static uint32_t id_from;                /* the first over since the last call sign began */
static int id_owed;                     /* an over has gone out since the last call sign */
static int id_tried;                    /* an over of the call sign alone has been tried for it */
static int armed;

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  if (slim_enc_bytes() > ram_len) { hs_say("hs sotto no ram"); return -1; }
  enc = (slim_enc_t *)(void *)ram;
  hs_clk_start();
  return 0;
}

static void q_put(const uint8_t *sf) {
  if (q_n >= HS_Q_SF) { n_full++; return; }
  memcpy(q + q_n * SLIM_BYTES, sf, SLIM_BYTES);
  q_n++;
}

static void hs_app_pcm(const int16_t *x, int n) {
  int k;
  if (talking != 1) return;
  for (k = 0; k < n; k++) {
    blk[blk_n++] = x[k];
    if (blk_n == 80) {
      uint8_t sf[SLIM_BYTES];
      uint32_t t0 = A->ticks(), dt;
      blk_n = 0;
      if (slim_encode10(enc, blk, sf)) q_put(sf);
      dt = A->ticks() - t0;
      slim_sum += dt;
      slim_blocks++;
      if (dt > slim_max) slim_max = dt;
    }
  }
}

/* a talk is the voice link's time up (whoever opened it: the headset's button, the radio's PTT,
 * the headset itself) */
static uint32_t n_busy;
static void talk_start(void) {
  if (q_sent >= q_n) q_n = q_sent = t_cnt = 0;     /* nothing waiting: the queue from the start */
  if (t_cnt >= HS_TQ || q_n + 25u > HS_Q_SF) {     /* no room for another talk while the others go out */
    if (!n_busy++) hs_say("hs sotto busy");
    talking = 2;                                   /* (this voice link is not coded) */
    return;
  }
  slim_enc_init(enc);
  talking = 1;
  blk_n = 0;
  t_cur = t_at[t_cnt++] = q_n;
  n_full = slim_sum = slim_max = slim_blocks = 0;
  n_talks++;
}

/* the superframes that may go out: not the talk still being coded */
static uint32_t q_ready(void) { return talking == 1 ? t_cur : q_n; }

static void talk_end(void) {
  char t[96], *p;
  uint8_t sf[SLIM_BYTES];
  if (talking == 2) { talking = 0; return; }
  talking = 0;
  while (slim_flush(enc, sf)) q_put(sf);
  p = mm_int(mm_put(t, "hs sotto talk="), (int32_t)n_talks);
  p = mm_int(mm_put(p, " sf="), (int32_t)(q_n - t_cur));
  p = mm_put(p, " slim=");
  p = mm_int(p, (int32_t)(slim_sum * 100u / (slim_blocks ? slim_blocks : 1u)));
  *p++ = '/';
  p = mm_int(p, (int32_t)(slim_max * 100u));
  p = mm_int(mm_put(p, " us full="), (int32_t)n_full);
  hs_say(t);
}

static void hs_app_event(int e) { (void)e; }

/* each packet's "hs air" line (for tools/bench_hs_air.py), held while a talk is coded: about
 * 95 characters, 0.1 s of the cable at 9600 baud, and a voice packet comes every 7.5 ms (job
 * mini-hssubh-0656322-a: talk 2 lost ~600 samples a second while an over handed packets over) */
#ifndef HS_AIR_HELD
#define HS_AIR_HELD 32                  /* a talk's coding outlasts ~15 packets at most */
#endif
#ifndef HS_AIR_IN_OVER                  /* 0: no line while an over is keyed (the fast link's overs */
#define HS_AIR_IN_OVER 1                /* carry ~20 packets in the image's 10 s: a 100 ms line between */
#endif                                  /* them would push the call sign past it) */
static uint8_t a_pkt[HS_AIR_HELD][3 + HS_PKT_SF * SLIM_BYTES], a_seq[HS_AIR_HELD];
static uint32_t a_n, a_out, a_lost, a_last;
/* one held line, when no talk is coded and no call sign is keyed, one every half second while an
 * over is on (as the lines went before), all at once when no over is */
#define HS_LINES_HELD 4                 /* other lines held the same way ("hs over", ~45 characters) */
static char l_held[HS_LINES_HELD][64];
static uint32_t l_n, l_out;
static void say_later(const char *t) {
  if (talking != 1) { hs_say(t); return; }
  if (l_n - l_out < HS_LINES_HELD) {
    char *d = l_held[l_n++ % HS_LINES_HELD];
    int i;
    for (i = 0; i < 63 && t[i]; i++) d[i] = t[i];
    d[i] = 0;
  }
}
/* "hs air seq=255 first=65535 n=9 " is 31 characters, then two hex digits a byte (a wide
 * packet's line is ~140: job mini-hswide-6a9bff2-a overran a 120-byte line and hung at the end) */
#define HS_AIR_LINE (40 + HS_PKT_SF * SLIM_BYTES * 2 + 1)
_Static_assert(HS_AIR_LINE <= 206, "the image's say() keeps 206 characters of a line");
static void air_line(uint32_t ms) {
  char t[HS_AIR_LINE], *p;
  const uint8_t *e = a_pkt[a_out % HS_AIR_HELD];
  uint32_t k, first = e[0] | (uint32_t)e[1] << 8;
  if (tx.st != LT_IDLE && (!HS_AIR_IN_OVER || tx.st >= LT_ID_LEAD || ms - a_last < 500u)) return;
  a_last = ms;
  if (l_out != l_n) { hs_say(l_held[l_out++ % HS_LINES_HELD]); return; }
  if (a_out == a_n) return;
  p = mm_int(mm_put(t, "hs air seq="), (int32_t)a_seq[a_out % HS_AIR_HELD]);
  p = mm_int(mm_put(p, " first="), (int32_t)first);
  p = mm_put(mm_int(mm_put(p, " n="), (int32_t)e[2]), " ");
  for (k = 0; k < e[2] * SLIM_BYTES; k++) p = mm_hex(p, e[3 + k], 2);
  hs_say(t);
  a_out++;
}

/* the next packet of what is waiting, as link packet number pseq: its data in d, its length back */
static int next_packet(uint8_t *d, uint32_t pseq, uint32_t max) {
  uint32_t n = q_ready() - q_sent, k, base = 0, end = q_ready(), first;
  if (!n) return 0;
  for (k = 0; k < t_cnt; k++) {                    /* the talk this packet is of: its numbers from 0 */
    if (t_at[k] <= q_sent) base = t_at[k];
    else if (t_at[k] < end) end = t_at[k];
  }
  n = end - q_sent;
  if (n > max) n = max;
  first = q_sent - base;
  d[0] = HS_AIR_TAG;
  d[1] = (uint8_t)first;
  d[2] = (uint8_t)(first >> 8);
  d[3] = (uint8_t)n;
  memcpy(d + 4, q + q_sent * SLIM_BYTES, n * SLIM_BYTES);
  if (a_n - a_out < HS_AIR_HELD) {                 /* its line later (air_line) */
    memcpy(a_pkt[a_n % HS_AIR_HELD], d + 1, 3 + n * SLIM_BYTES);
    a_seq[a_n++ % HS_AIR_HELD] = (uint8_t)pseq;
  } else a_lost++;
  q_sent += n;
  return 4 + (int)(n * SLIM_BYTES);
}

static int hs_app_poll(uint32_t ms) {
  uint8_t d[4 + HS_PKT_SF * SLIM_BYTES];
  int n, voice = hag_state() == HAG_TALK;
  (void)ms;
  if (voice && !talking) talk_start();             /* (also while an over of an earlier talk is on) */
  else if (!voice && talking) talk_end();
  if (!talking && (a_out != a_n || l_out != l_n)) air_line(A->ms());   /* (no voice to miss) */
  if (tx.st != LT_IDLE) {                          /* an over is on */
    tx.no_id = !tx.id_only && !((!talking && q_sent >= q_n) || A->ms() - id_from >= HS_ID_MS);
    if (q_sent < q_ready() && tx.st < LT_ID_LEAD && !tx.has_next && tx.pkts < tx.many) {
      n = next_packet(d, ++seq, HS_PKT_SF);        /* the next packet behind the one going out */
      link_tx_add(&tx, HS_PKT_TYPE, (int)(seq & 0xFFu), d, n);
    }
    if (link_tx_step(A, &lk, &tx)) return 1;
    {
      char t[80], *p;
      p = mm_int(mm_put(t, "hs over r="), tx.r);
      p = mm_int(mm_put(p, " pkts="), tx.id_only ? 0 : tx.pkts);
      p = mm_put(p, tx.r == 0 && !tx.no_id ? " id=1" : " id=0");
      link_tx_bat(p, tx.bat_idle, tx.bat_tx);
      say_later(t);
    }
    n_overs++;
    if (!tx.id_only) n_pkts += (uint32_t)tx.pkts;
    if (tx.r == 0 && !tx.no_id) { id_owed = 0; n_ids++; }
    if (!bus_ok && clk_up) hs_clk(HS_CLK_MHZ * 1000000u);
    if (tx.r < 0) q_sent = q_ready();              /* refused or a busy channel: what was ready is dropped */
    if (q_sent >= q_n && !talking && (!id_owed || id_tried) && HS_TALKS > 0 && n_talks >= HS_TALKS) {
      hs_say("hs sotto talks done");
      hag_close();
      B->end(0);
    }
    return q_sent < q_n;
  }
  if (hs_stopped) return 0;                        /* (no new over once the cable said stop) */
  if (talking || (q_sent >= q_n && !(id_owed && !id_tried))) return 0;   /* (no new over while a talk is coded) */
  if (!bus_ok && clk_up) hs_clk(48000000u);
  if (!armed) { link_arm(A, &lk); armed = 1; }     /* (the clear-channel check listens) */
  if (q_sent >= q_n) {                             /* the last over went without the ID */
    id_tried = 1;
    hs_say("hs id only");
    link_tx_id(A, &tx, HS_PA);
    return 1;
  }
  n = next_packet(d, ++seq, (ML_MAX - 4) / SLIM_BYTES);   /* an over's first: a plain packet, AG7EW in it */
  if (!id_owed) { id_owed = 1; id_tried = 0; id_from = A->ms(); }
  link_tx_begin(A, &tx, ML_DATA, (int)(seq & 0xFFu), d, n, HS_PA);
  link_tx_many(&tx);
  return 1;
}

static void hs_app_end(void) {
  char t[80], *p;
  if (tx.st != LT_IDLE) link_tx_end(A, &lk, &tx, -4);
  if (armed && id_owed && !hs_stopped) {           /* ended with overs out and no ID after them (not on the
                                                      cable's stop: the ID's 3.9 s don't fit its 2 s grace,
                                                      job mini-hsjeff-33d251c-a; the end line says "id owed") */
    if (!bus_ok && clk_up) hs_clk(48000000u);
    hs_say("hs id only");
    link_tx_id(A, &tx, HS_PA);
    while (link_tx_step(A, &lk, &tx)) A->delay_us(1000);
    if (tx.r == 0) { id_owed = 0; n_ids++; }
  }
  while (a_out != a_n || l_out != l_n) air_line(a_last + 500u);
  if (a_lost) { mm_int(mm_put(t, "hs air lines lost="), (int32_t)a_lost); hs_say(t); }
  if (armed) link_off(A, &lk);
  if (clk_up) clk_set("sys", 48000000);
  p = mm_int(mm_put(t, "hs sotto end overs="), (int32_t)n_overs);
  p = mm_int(mm_put(p, " pkts="), (int32_t)n_pkts);
  p = mm_int(mm_put(p, " left="), (int32_t)(q_n - q_sent));
  p = mm_int(mm_put(p, " ids="), (int32_t)n_ids);
  if (id_owed) p = mm_put(p, " id owed");
  hs_say(t);
  if (HS_RESET_END && clk_up) {
    hs_say("hs end reset");
    A->delay_us(300000);                           /* the lines out at 9600 baud first */
    for (;;) {}                                    /* no more feeding: the watchdog resets (mod/hang.c) */
  }
}
