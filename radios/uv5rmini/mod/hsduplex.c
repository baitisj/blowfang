/* hsduplex.c: SOTTO, the launcher's third app (Jeff 2026-12-12: "SOTTO (bluetooth headset <->
 * sending and receiving Sotto)", on 440.850). One module that both talks and listens, half
 * duplex: mod/hssotto.c's way out and mod/hsplay.c's way in around one headset host
 * (mod/hshost.c with HAG_PLAY), with the image's own sotto squish (api->enc, image 9 on) as the
 * encoder. Image 10 on (module level 7): it runs as a kept app, with its data.
 *
 * Why it fits: the decoder's constants (c/fixed/fx_tables.c: the codebooks, ~36 KB) are kept out
 * of the module's image (`#pragma clang section`, mod/module.ld .mm_ovl) and go to the radio as
 * the app's data (tools/mini_mod.py build --ovl, then `data`, then `store`). They are read into
 * their place behind the statics (api->app_data) before a heard talk is decoded; while a talk of
 * ours is coded the same place holds the image encoder's state (~27.7 KB). So the two never
 * run at once: a heard talk plays only when nothing of ours waits to go out, and a talk of ours
 * starts only when no heard talk plays (the radio's PTT during a play ends the play; press it
 * again to talk).
 *
 *   - Talk (the headset's button or the radio's PTT): the voice link's samples are queued as they
 *     come and coded a 10 ms block a pass at 120 MHz (6.3 ms a block on average from flash, the
 *     worst superframe ~45 ms: the queue holds HS_PCM_BLOCKS blocks so no sample is lost while
 *     one is coded); its superframes go out when the talk ends, as hssotto.c sends them (link
 *     packets 'S', plain FSK 2400 on 440.850, each twice, AG7EW in Morse by HS_ID_MS's rule).
 *   - Listen: link packets 'S' gathered into a talk as hsplay.c does; once whole it is decoded
 *     and played into the headset's earpiece.
 *
 * Lines: hshost's and hs_clk.h's, and
 *   hs sotto talk=N sf=N enc=MEAN/MAX us lost=N full=N    a talk of ours coded
 *   hs over r=N pkts=N id=N bat=...                        each over
 *   hs rx first=N n=N rssi=N / hs play sf=N got=N / hs play end ... / hs play cut
 *   hs duplex no data | no ram | no enc                    it cannot run (then it ends)
 *   hs duplex end talks=N overs=N pkts=N plays=N ids=N
 * Build (level 7; the data is the output of --ovl):
 *   mini_mod.py build mod/hsduplex.c --level 7 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o
 *     --jl-lib cpu.a:p33.c.o -o sotto.m5u --ovl sotto.ovl
 * -D HS_PA (0), -D HS_TALK_S (16), -D HS_SECONDS (43200: the app runs until MENU held).
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#define HAG_PLAY 1
#ifndef HS_SECONDS
#define HS_SECONDS 43200                /* twelve hours: the launcher's MENU held ends it */
#endif
#ifndef HS_CLK_MHZ
#define HS_CLK_MHZ 120                  /* the image's squish needs 120 MHz (image 9 refresh: 75%) */
#endif
#include "hshost.c"
#if MM_NEED_LEVEL < 7
#error "hsduplex.c is built --level 7 (image 10: api->app_data, its constants as the app's data)"
#endif
#define LINK_TXGAIN 0x00C0u             /* 3 kHz at 2400 baud (as hssotto.c) */
#define LINK_ID_RULES 1
#include "link.h"

#ifndef HS_PA
#define HS_PA 0
#endif
#ifndef HS_TALK_S
#define HS_TALK_S 16                    /* the longest talk, either way */
#endif
#ifndef HS_RESET_END
#define HS_RESET_END 0
#endif
#ifndef HS_ID_MS
#define HS_ID_MS 540000u                /* the call sign's rule, as hssotto.c (Jeff, 12-08) */
#endif
#ifndef HS_PLAY_QUIET_MS
#define HS_PLAY_QUIET_MS 15000u         /* as hsplay.c */
#endif
#ifndef HS_PLAY_LEAD_MS
#define HS_PLAY_LEAD_MS 300u
#endif
#ifndef HS_PCM_BLOCKS
#define HS_PCM_BLOCKS 12                /* 120 ms of the headset's voice waiting to be coded */
#endif
#define HS_Q_SF (HS_TALK_S * 25)        /* 25 superframes a second */
#define SLIM_BYTES 6
#define HS_PKT_SF 6
#define HS_PKT_MAX 9                    /* what a LINK_WIDE sender may put in a packet */
#define HS_AIR_TAG 'S'

#include "hs_clk.h"

/* ---- the sotto 1200 decoder, as hsplay.c; its constants kept out of the image ---- */
static uint8_t *hs_pool;
static uint32_t hs_pool_n, hs_pool_len;
static void *hs_calloc(size_t n, size_t sz) {
  uint32_t b = (uint32_t)((n * sz + 7u) & ~(size_t)7u);
  void *p;
  if (hs_pool_n + b > hs_pool_len) return 0;
  p = hs_pool + hs_pool_n;
  memset(p, 0, b);
  hs_pool_n += b;
  return p;
}
static void hs_free(void *p) { (void)p; }
uint64_t __udivdi3(uint64_t n, uint64_t d);
uint64_t __udivdi3(uint64_t n, uint64_t d) {
  uint64_t q = 0, r = 0;
  int i;
  if (!(n >> 32) && !(d >> 32)) return (uint32_t)n / (uint32_t)d;
  for (i = 63; i >= 0; i--) {
    r = r << 1 | (n >> i & 1u);
    if (r >= d) r -= d, q |= (uint64_t)1 << i;
  }
  return q;
}
#define FX_MP_ROWGEN 1
#pragma clang section rodata=".mm_ovl"
#include "../../../c/fixed/fx_tables.c"
#pragma clang section rodata=""
#define calloc hs_calloc
#define free hs_free
#include "../../../c/fixed/fx_math.c"
#include "../../../c/fixed/sotto_fx_dec.c"
#define unpack lr_unpack
#include "../../../c/fixed/sotto_fx_lr.c"
#undef unpack
#undef calloc
#undef free
#include "hsplay_core.h"

extern uint8_t __mm_ovl_start[], __mm_ovl_end[];

/* the shared place: the decoder's constants (DEC) or the encoder's state (ENC) */
enum { PL_NONE, PL_DEC, PL_ENC };
static int place;
static uint32_t place_n;                /* the bigger of the two */

static link_t lk;
static link_tx_t tx;

/* one buffer of superframes for both ways: ours waiting to go out, or a heard talk (a heard
 * packet is taken only when nothing of ours waits) */
static uint8_t q[HS_Q_SF * SLIM_BYTES], r_got[(HS_Q_SF + 7) / 8];
static uint32_t q_n, q_sent;            /* ours: coded, handed to the link */
static uint32_t r_n, r_new, t_rx, r_last_n; /* heard */

/* ---- the way out ---- */
static int16_t pq[HS_PCM_BLOCKS * 80];
static uint32_t pq_in, pq_out, pq_lost;
static uint32_t talking, n_talks, n_full, e_sum, e_max, e_blocks;
static uint32_t n_overs, n_pkts, seq, n_ids, id_from, n_plays;
static int id_owed, id_tried, armed, playing;
static int settle;                      /* a play's voice link still closing: not a talk */

#define say hs_say

static int use_enc(void) {
  if (place == PL_ENC) return 0;
  place = PL_NONE;
  if (A->enc->open(__mm_ovl_start, place_n)) return -1;
  place = PL_ENC;
  return 0;
}

static int use_dec(void) {
  uint32_t n = (uint32_t)(__mm_ovl_end - __mm_ovl_start);
  if (place == PL_DEC) return 0;
  place = PL_NONE;
  if (A->app_data(0, __mm_ovl_start, n) != n) return -1;
  place = PL_DEC;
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
    if (pq_in - pq_out >= HS_PCM_BLOCKS * 80u) { pq_lost++; continue; }
    pq[pq_in++ % (HS_PCM_BLOCKS * 80u)] = x[k];
  }
}

/* one block of waiting voice coded: 1 when there was one */
static int code_block(void) {
  int16_t b[80];
  uint8_t sf[SLIM_BYTES];
  uint32_t k, t0, dt;
  if (pq_in - pq_out < 80u) return 0;
  for (k = 0; k < 80u; k++) b[k] = pq[pq_out++ % (HS_PCM_BLOCKS * 80u)];
  t0 = A->ticks();
  A->enc->block(b);
  while (A->enc->pop(sf)) q_put(sf);
  dt = A->ticks() - t0;
  e_sum += dt;
  e_blocks++;
  if (dt > e_max) e_max = dt;
  return 1;
}

static void talk_start(void) {
  if (q_sent < q_n || use_enc()) { talking = 2; say("hs sotto busy"); return; }   /* (not coded) */
  q_n = q_sent = 0;
  r_n = r_new = 0;                                 /* (a heard talk not yet played is dropped) */
  memset(r_got, 0, sizeof r_got);
  pq_in = pq_out = pq_lost = 0;
  n_full = e_sum = e_max = e_blocks = 0;
  talking = 1;
  n_talks++;
}

static void talk_end(void) {
  char t[96], *p;
  uint8_t sf[SLIM_BYTES];
  if (talking == 2) { talking = 0; return; }
  while (code_block()) {}
  A->enc->flush();
  while (A->enc->pop(sf)) q_put(sf);
  talking = 0;
  p = mm_int(mm_put(t, "hs sotto talk="), (int32_t)n_talks);
  p = mm_int(mm_put(p, " sf="), (int32_t)q_n);
  p = mm_put(p, " enc=");
  p = mm_int(p, (int32_t)(e_sum * 100u / (e_blocks ? e_blocks : 1u)));
  *p++ = '/';
  p = mm_int(p, (int32_t)(e_max * 100u));
  p = mm_int(mm_put(p, " us lost="), (int32_t)pq_lost);
  mm_int(mm_put(p, " full="), (int32_t)n_full);
  say(t);
}

/* the next packet of ours: its data in d, its length back */
static int next_packet(uint8_t *d, uint32_t max) {
  uint32_t n = q_n - q_sent;
  if (!n) return 0;
  if (n > max) n = max;
  d[0] = HS_AIR_TAG;
  d[1] = (uint8_t)q_sent;
  d[2] = (uint8_t)(q_sent >> 8);
  d[3] = (uint8_t)n;
  memcpy(d + 4, q + q_sent * SLIM_BYTES, n * SLIM_BYTES);
  q_sent += n;
  return 4 + (int)(n * SLIM_BYTES);
}

/* an over going on, or one to start: 1 while busy */
static int send_step(void) {
  uint8_t d[4 + HS_PKT_SF * SLIM_BYTES];
  int n;
  if (tx.st != LT_IDLE) {
    tx.no_id = !tx.id_only && !(q_sent >= q_n || A->ms() - id_from >= HS_ID_MS);
    if (q_sent < q_n && tx.st < LT_ID_LEAD && !tx.has_next && tx.pkts < tx.many) {
      n = next_packet(d, HS_PKT_SF);
      link_tx_add(&tx, ML_DATA, (int)(++seq & 0xFFu), d, n);
    }
    if (link_tx_step(A, &lk, &tx)) return 1;
    {
      char t[80], *p;
      p = mm_int(mm_put(t, "hs over r="), tx.r);
      p = mm_int(mm_put(p, " pkts="), tx.id_only ? 0 : tx.pkts);
      p = mm_put(p, tx.r == 0 && !tx.no_id ? " id=1" : " id=0");
      link_tx_bat(p, tx.bat_idle, tx.bat_tx);
      say(t);
    }
    n_overs++;
    if (!tx.id_only) n_pkts += (uint32_t)tx.pkts;
    if (tx.r == 0 && !tx.no_id) { id_owed = 0; n_ids++; }
    if (!bus_ok && clk_up) hs_clk(HS_CLK_MHZ * 1000000u);
    if (tx.r < 0) q_sent = q_n;                    /* refused or a busy channel: dropped */
    return q_sent < q_n;
  }
  if (hs_stopped || talking || (q_sent >= q_n && !(id_owed && !id_tried))) return 0;
  if (!bus_ok && clk_up) hs_clk(48000000u);
  if (q_sent >= q_n) {                             /* the last over went without the call sign */
    id_tried = 1;
    say("hs id only");
    link_tx_id(A, &tx, HS_PA);
    return 1;
  }
  seq++;
  n = next_packet(d, (ML_MAX - 4) / SLIM_BYTES);   /* an over's first: a plain packet */
  if (!id_owed) { id_owed = 1; id_tried = 0; id_from = A->ms(); }
  link_tx_begin(A, &tx, ML_DATA, (int)(seq & 0xFFu), d, n, HS_PA);
  link_tx_many(&tx);
  return 1;
}

/* ---- the way in (hsplay.c's, with the shared buffer) ---- */
static struct sotto_lr_dec *dec;
static hp_t hp;
static uint32_t p_lead, p_done, t_play, p_sum, p_max, p_blocks;
static int16_t p_pcm[160];
static int p_pcm_n, p_pcm_at;

static void rx_take(uint32_t ms) {
  uint32_t first = lk.pkt[5] | (uint32_t)lk.pkt[6] << 8, n = lk.pkt[7], k, fresh = 0;
  char t[48], *p;
  if (q_sent < q_n || talking) return;             /* ours first: the buffer is theirs */
  if (n > HS_PKT_MAX || 4 + n * SLIM_BYTES > lk.pkt[3]) n = 0;
  if (first == 0 && n && r_n && (r_got[0] & 1u) && memcmp(q, lk.pkt + 8, SLIM_BYTES)) {
    r_n = 0;                                       /* a new talk's first packet */
    memset(r_got, 0, sizeof r_got);
  }
  for (k = 0; k < n && first + k < HS_Q_SF; k++) {
    uint32_t i = first + k;
    if (r_got[i >> 3] & (1u << (i & 7u))) continue;
    memcpy(q + i * SLIM_BYTES, lk.pkt + 8 + k * SLIM_BYTES, SLIM_BYTES);
    r_got[i >> 3] |= (uint8_t)(1u << (i & 7u));
    fresh = 1;
    if (i + 1 > r_n) r_n = i + 1;
  }
  if (!fresh) return;
  r_new = 1;
  t_rx = ms;
  r_last_n = n;
  p = mm_int(mm_put(t, "hs rx first="), (int32_t)first);
  p = mm_int(mm_put(p, " n="), (int32_t)n);
  mm_int(mm_put(p, " rssi="), lk.peak2);
  say(t);
}

static void play_start(uint32_t ms) {
  char t[48], *p;
  uint32_t k, got = 0;
  r_new = 0;
  if (use_dec()) { say("hs duplex no data"); r_n = 0; return; }
  hs_pool_n = 0;
  if (!(dec = sotto_lr_dec_create())) { say("hs duplex no ram"); r_n = 0; return; }
  for (k = 0; k < r_n; k++) got += (r_got[k >> 3] >> (k & 7u)) & 1u;
  hp_init(&hp, dec, q, r_got, r_n);
  p_done = 0;
  p_lead = HS_PLAY_LEAD_MS * 8u;
  p_sum = p_max = p_blocks = 0;
  p_pcm_n = p_pcm_at = 0;
  t_play = ms;
  playing = 1;
  link_off(A, &lk);                                /* (deaf while playing) */
  armed = 0;
  hag_play(1);
  p = mm_int(mm_put(t, "hs play sf="), (int32_t)r_n);
  mm_int(mm_put(p, " got="), (int32_t)got);
  say(t);
}

static void play_done(const char *why) {
  char t[96], *p;
  playing = 0;
  settle = 1;
  hag_play(0);
  p = mm_put(t, why);
  p = mm_int(mm_put(p, " sf="), (int32_t)hp.at);
  p = mm_int(mm_put(p, " dec="), (int32_t)(p_sum * 100u / (p_blocks ? p_blocks : 1u)));
  *p++ = '/';
  p = mm_int(p, (int32_t)(p_max * 100u));
  p = mm_int(mm_put(p, " us under="), (int32_t)hag_out_under());
  mm_hex(mm_put(p, " hash="), hp.hash, 8);
  say(t);
  n_plays++;
  r_n = 0;
  memset(r_got, 0, sizeof r_got);
}

static void play_step(uint32_t ms) {
  if (A->keys() & (MM_PTT_A | MM_PTT_B)) { play_done("hs play cut"); return; }
  if (hag_state() != HAG_TALK) {
    if (ms - t_play >= 10000u) play_done("hs play fail");
    return;
  }
  t_play = ms;
  while (p_lead && hag_out_room() > 0) {
    static const int16_t z[64];
    p_lead -= (uint32_t)hag_out(z, p_lead < 64u ? (int)p_lead : 64);
  }
  if (p_lead) return;
  if (p_pcm_at < p_pcm_n) {
    p_pcm_at += hag_out(p_pcm + p_pcm_at, p_pcm_n - p_pcm_at);
    return;
  }
  if (hag_out_room() < 160) return;
  if (p_done) {
    if (hag_out_room() >= (int)HAG_OUT_N) play_done("hs play end");
    return;
  }
  {
    uint32_t t0 = A->ticks(), dt;
    p_pcm_n = hp_next(&hp, p_pcm) ? 160 : 0;
    p_done = !p_pcm_n;
    dt = A->ticks() - t0;
    p_sum += dt;
    p_blocks++;
    if (dt > p_max) p_max = dt;
  }
  p_pcm_at = hag_out(p_pcm, p_pcm_n);
}

/* ---- the host's hooks ---- */
static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  uint32_t ovl = (uint32_t)(__mm_ovl_end - __mm_ovl_start), enc;
  uint8_t *top;
  if (!A->enc || !A->app_data) { say("hs duplex no enc"); return -1; }
  enc = (A->enc->state_bytes() + 7u) & ~7u;
  place_n = enc > ovl ? enc : ovl;
  top = __mm_ovl_start + place_n;
  if (top < ram || top > ram + ram_len) { say("hs duplex no ram"); return -1; }
  hs_pool = top;                                   /* the decoder's own state behind the place */
  hs_pool_len = (uint32_t)(ram + ram_len - top);
  if (A->app_data(0, 0, 0) != ovl) { say("hs duplex no data"); return -1; }
  hs_clk_start();
  link_arm(A, &lk);
  armed = 1;
  return 0;
}

static void hs_app_event(int e) { (void)e; }

static int hs_app_poll(uint32_t ms) {
  int voice;
  if (playing) { play_step(ms); return 0; }
  if (settle && hag_state() != HAG_TALK) settle = 0;
  voice = hag_state() == HAG_TALK && !settle;
  if (voice && !talking) talk_start();
  else if (!voice && talking) talk_end();
  if (talking == 1) { code_block(); return 0; }
  if (send_step()) return 1;
  if (hs_stopped) return 0;
  if (!armed) { link_arm(A, &lk); armed = 1; }
  if (link_poll(A, &lk) && (lk.pkt[1] == ML_DATA || lk.pkt[1] == ML_WIDE) && lk.pkt[3] >= 4
      && lk.pkt[4] == HS_AIR_TAG)
    rx_take(ms);
  lk.peak2 = -400;
  if (r_new && hag_state() == HAG_READY &&
      ms - t_rx >= (r_last_n < HS_PKT_SF ? HS_PLAY_QUIET_MS / 4u : HS_PLAY_QUIET_MS))
    play_start(ms);
  return 0;
}

static void hs_app_end(void) {
  char t[80], *p;
  if (playing) hag_play(0);
  if (tx.st != LT_IDLE) link_tx_end(A, &lk, &tx, -4);
  if (id_owed && !hs_stopped) {
    if (!bus_ok && clk_up) hs_clk(48000000u);
    say("hs id only");
    link_tx_id(A, &tx, HS_PA);
    while (link_tx_step(A, &lk, &tx)) A->delay_us(1000);
    if (tx.r == 0) { id_owed = 0; n_ids++; }
  }
  if (armed) link_off(A, &lk);
  if (clk_up) clk_set("sys", 48000000);
  p = mm_int(mm_put(t, "hs duplex end talks="), (int32_t)n_talks);
  p = mm_int(mm_put(p, " overs="), (int32_t)n_overs);
  p = mm_int(mm_put(p, " pkts="), (int32_t)n_pkts);
  p = mm_int(mm_put(p, " plays="), (int32_t)n_plays);
  p = mm_int(mm_put(p, " ids="), (int32_t)n_ids);
  if (id_owed) p = mm_put(p, " id owed");
  say(t);
  if (HS_RESET_END && clk_up) {
    say("hs end reset");
    A->delay_us(300000);
    for (;;) {}
  }
}
