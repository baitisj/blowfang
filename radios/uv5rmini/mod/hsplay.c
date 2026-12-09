/* hsplay.c: sotto heard on the air, played into the Bluetooth headset (docs/uv5rmini-headset.md,
 * step 7). Image 8 (module level 5). The headset host is mod/hshost.c, built in (HS_APP, with
 * hfp_ag.c's HAG_PLAY); this adds:
 *
 *   - the CPU at 96 MHz while Bluetooth runs, its bus to the BK4829 checked (mod/hs_clk.h);
 *   - the link's receiver (mod/link.h: plain FSK at 2400 baud on 440.850) listening for the
 *     packets mod/hssotto.c sends: 'S', the first superframe's number (2 bytes, low first), the
 *     count (1..6), then the superframes (sotto 1200, 6 bytes each);
 *   - each talk heard, once whole, decoded by the fixed-point sotto 1200 decoder (as the K6's
 *     pager plays it) and played into the headset's earpiece.
 *
 * Why its own module: with the encoder beside it, hssotto would need 82 KB of code (the decoder's
 * codebooks and phase tables are 28 KB), past the image's 64 KB a module and its 88 KB arena.
 * The radio's PTT and the headset's button still open the voice link here (hshost.c), but a
 * talk is not sent: to talk, load mod/hssotto.c.
 *
 * Builds: -D HS_PLAYS=N ends the module once N talks have been played (a bench run: 1);
 * -D HS_RESET_END=1 ends by the watchdog's reset (as mod/hssotto.c); -D HS_PLAY_QUIET_MS (15000),
 * -D HS_PLAY_LEAD_MS (300); -D HS_CLK_MHZ (default 96).
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#define HS_APP 1
#define HAG_PLAY 1                      /* hfp_ag.c's audio to the headset */
#include "hshost.c"
#include "link.h"
#define FX_MP_ROWGEN 1                  /* the minimum-phase rows from fx_cos512, as the K6: -8 KB, the same output */
#include "../../../c/fixed/fx_tables.c"

#ifndef HS_TALK_S
#define HS_TALK_S 20                    /* the longest talk kept */
#endif
#ifndef HS_RESET_END
#define HS_RESET_END 0
#endif
#ifndef HS_PLAYS                        /* N: the module ends once N received talks have been played (0: never) */
#define HS_PLAYS 0
#endif
#ifndef HS_PLAY_QUIET_MS                /* a received talk is whole this long after its last packet: */
#define HS_PLAY_QUIET_MS 15000u         /* longer than from one over's last packet to the next over's */
#endif                                  /* first (9.4 s with the Pluto's call sign, job mini-hsplay-810bbd5-a) */
#ifndef HS_PLAY_LEAD_MS                 /* silence to the headset before a played talk */
#define HS_PLAY_LEAD_MS 300u
#endif
#define HS_Q_SF (HS_TALK_S * 25)        /* 25 superframes a second */
#if LINK_WIDE
#define HS_PKT_SF 9                     /* a full packet from a LINK_WIDE hssotto */
#else
#define HS_PKT_SF 6
#endif
#define HS_PKT_MAX 9                    /* what either sends */
#define HS_AIR_TAG 'S'
#define SLIM_BYTES 6

#include "hs_clk.h"

/* ---- the sotto 1200 decoder (fixed point, c/fixed/); its two allocations come from the
 * module's RAM (hs_calloc), afresh for each talk ---- */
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
/* the compiler's 64-bit division (the decoder's 40-bit accumulators): no C runtime in a module */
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
#define calloc hs_calloc
#define free hs_free
#include "../../../c/fixed/fx_math.c"
#include "../../../c/fixed/sotto_fx_dec.c"
#define unpack lr_unpack                /* (sotto_fx_dec.c has its own: unity build) */
#include "../../../c/fixed/sotto_fx_lr.c"
#undef unpack
#undef calloc
#undef free
#include "hsplay_core.h"

/* ---- the app ---- */
static struct sotto_lr_dec *dec;
static link_t lk;

/* ---- received sotto to the headset: link packets ('S', first, n, superframes) gathered into
 * a talk; once HS_PLAY_QUIET_MS have passed with no new one (or a short last packet was heard
 * and HS_PLAY_QUIET_MS / 4 have passed: a talk's last packet carries fewer than six), the voice
 * link is opened (hag_play: no +BVRA, no talk event) and the talk decoded in 20 ms halves into
 * it, behind HS_PLAY_LEAD_MS of silence. Missing superframes are concealed (good = 0).
 * Lines: hs rx first=N n=N rssi=DBMx2   each new packet
 *        hs play sf=N got=N              the voice link asked for
 *        hs play end sf=N dec=MEAN/MAX us under=N hash=XXXXXXXX   (FNV-1a of the samples out)
 *        hs play fail st=N               no voice link in 10 s: the talk is dropped */
static uint8_t r_sf[HS_Q_SF * SLIM_BYTES], r_got[(HS_Q_SF + 7) / 8];
static uint32_t r_n, r_new, t_rx, r_last_n, n_plays;
static hp_t hp;
static uint32_t p_lead, p_done, t_play, p_sum, p_max, p_blocks;
static int playing;
static int16_t p_pcm[160];
static int p_pcm_n, p_pcm_at;

/* each packet's "hs rx" line waits until the channel has been quiet HS_RX_LATE_MS: a ~30 ms line
 * on the 9600-baud cable between packets loses the next one at 4800 baud (the next sync comes
 * ~110 ms after a packet, less with a short preamble: linkrx.c LINK_LATE, chat.c CHAT_QUIET_MS) */
#ifndef HS_RX_LATE_MS
#define HS_RX_LATE_MS 300u
#endif
#define HS_RX_HELD 48
static uint16_t rl_first[HS_RX_HELD];
static uint8_t rl_cnt[HS_RX_HELD];
static int16_t rl_rssi[HS_RX_HELD];
static uint32_t rl_n, rl_out, t_quiet;

static int rx_step(uint32_t ms) {
  int way = link_poll(A, &lk);
  if (way && (lk.pkt[1] == ML_DATA || lk.pkt[1] == ML_WIDE) && lk.pkt[3] >= 4 && lk.pkt[4] == HS_AIR_TAG) {
    uint32_t first = lk.pkt[5] | (uint32_t)lk.pkt[6] << 8, n = lk.pkt[7], k, fresh = 0;
    if (n > HS_PKT_MAX || 4 + n * SLIM_BYTES > lk.pkt[3]) n = 0;
    if (first == 0 && n && r_n && (r_got[0] & 1u) && memcmp(r_sf, lk.pkt + 8, SLIM_BYTES)) {
      r_n = 0;                                     /* a new talk's first packet: the old one is dropped */
      memset(r_got, 0, sizeof r_got);
    }
    for (k = 0; k < n && first + k < HS_Q_SF; k++) {
      uint32_t i = first + k;
      if (r_got[i >> 3] & (1u << (i & 7u))) continue;
      memcpy(r_sf + i * SLIM_BYTES, lk.pkt + 8 + k * SLIM_BYTES, SLIM_BYTES);
      r_got[i >> 3] |= (uint8_t)(1u << (i & 7u));
      fresh = 1;
      if (i + 1 > r_n) r_n = i + 1;
    }
    if (fresh) {
      r_new = 1;
      t_rx = ms;
      r_last_n = n;
      if (rl_n - rl_out < HS_RX_HELD) {           /* its line once the channel is quiet */
        uint32_t j = rl_n++ % HS_RX_HELD;
        rl_first[j] = (uint16_t)first;
        rl_cnt[j] = (uint8_t)n;
        rl_rssi[j] = (int16_t)lk.peak2;
      }
    }
    lk.peak2 = -400;
  }
  if (lk.rx.in_pkt) t_quiet = ms;
  if (rl_out != rl_n && ms - t_quiet >= HS_RX_LATE_MS) {   /* one held line a pass */
    char t[64], *p;
    uint32_t j = rl_out++ % HS_RX_HELD;
    p = mm_int(mm_put(t, "hs rx first="), (int32_t)rl_first[j]);
    p = mm_int(mm_put(p, " n="), (int32_t)rl_cnt[j]);
    mm_int(mm_put(p, " rssi="), rl_rssi[j]);
    hs_say(t);
  }
  if (r_new && hag_state() == HAG_READY &&
      ms - t_rx >= (r_last_n < HS_PKT_SF ? HS_PLAY_QUIET_MS / 4u : HS_PLAY_QUIET_MS)) {
    char t[48], *p;
    uint32_t k, got = 0;
    for (k = 0; k < r_n; k++) got += (r_got[k >> 3] >> (k & 7u)) & 1u;
    r_new = 0;
    hs_pool_n = 0;                                 /* the decoder afresh for each talk */
    dec = sotto_lr_dec_create();
    hp_init(&hp, dec, r_sf, r_got, r_n);
    p_done = 0;
    p_lead = HS_PLAY_LEAD_MS * 8u;
    p_sum = p_max = p_blocks = 0;
    p_pcm_n = p_pcm_at = 0;
    t_play = ms;
    playing = 1;
    link_off(A, &lk);                              /* (deaf while playing) */
    hag_play(1);
    p = mm_int(mm_put(t, "hs play sf="), (int32_t)r_n);
    mm_int(mm_put(p, " got="), (int32_t)got);
    hs_say(t);
  }
  return 0;
}

static void play_done(const char *why) {
  char t[96], *p;
  playing = 0;
  hag_play(0);
  p = mm_put(t, why);
  p = mm_int(mm_put(p, " sf="), (int32_t)hp.at);
  p = mm_int(mm_put(p, " dec="), (int32_t)(p_sum * 100u / (p_blocks ? p_blocks : 1u)));
  *p++ = '/';
  p = mm_int(p, (int32_t)(p_max * 100u));
  p = mm_int(mm_put(p, " us under="), (int32_t)hag_out_under());
  mm_hex(mm_put(p, " hash="), hp.hash, 8);
  hs_say(t);
  n_plays++;
  r_n = 0;
  memset(r_got, 0, sizeof r_got);
  link_arm(A, &lk);
  if (HS_PLAYS > 0 && n_plays >= HS_PLAYS) {
    hs_say("hs play done");
    hag_close();
    B->end(0);
  }
}

/* one step of a play: at most one 20 ms half decoded a pass */
static int play_step(uint32_t ms) {
  if (hag_state() != HAG_TALK) {
    if (ms - t_play >= 10000u) {                   /* the voice link never came, or went */
      char t[32];
      mm_int(mm_put(t, "hs play fail st="), hag_state());
      hs_say(t);
      play_done("hs play end");
    }
    return 0;
  }
  t_play = ms;
  while (p_lead && hag_out_room() > 0) {           /* the lead: silence */
    static const int16_t z[64];
    p_lead -= (uint32_t)hag_out(z, p_lead < 64u ? (int)p_lead : 64);
  }
  if (p_lead) return 0;
  if (p_pcm_at < p_pcm_n) {                        /* the last half, what did not fit */
    p_pcm_at += hag_out(p_pcm + p_pcm_at, p_pcm_n - p_pcm_at);
    return 0;
  }
  if (hag_out_room() < 160) return 0;
  if (p_done) {                                    /* all decoded: once the headset has it all, close */
    if (hag_out_room() >= (int)HAG_OUT_N) play_done("hs play end");
    return 0;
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
  return 0;
}

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  hs_pool = ram;
  hs_pool_len = ram_len;
  if (!(dec = sotto_lr_dec_create())) { hs_say("hs play no ram"); return -1; }
  hs_clk_start();
  link_arm(A, &lk);                                /* listening from the start */
  return 0;
}

static void hs_app_pcm(const int16_t *x, int n) { (void)x; (void)n; }   /* (the headset's mic: unused here) */
static void hs_app_event(int e) { (void)e; }

static int hs_app_poll(uint32_t ms) {
  if (playing) return play_step(ms);
  return rx_step(ms);
}

static void hs_app_end(void) {
  char t[48];
  if (playing) hag_play(0);
  link_off(A, &lk);
  if (clk_up) clk_set("sys", 48000000);
  mm_int(mm_put(t, "hs play plays="), (int32_t)n_plays);
  hs_say(t);
  if (HS_RESET_END && clk_up) {
    hs_say("hs end reset");
    A->delay_us(300000);                           /* the lines out at 9600 baud first */
    for (;;) {}                                    /* no more feeding: the watchdog resets (mod/hang.c) */
  }
}
