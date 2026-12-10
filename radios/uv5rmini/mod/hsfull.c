/* hsfull.c: the full sotto 1200 encoder on the Mini, timed (Jeff, 2026-12-09: "Is there headroom
 * to run the full sotto encoder on this device?"). The headset chain of mod/hsenc.c (the test
 * talker, CVSD as a headset sends it, the Mini's CVSD decoder; mod/hsenc_core.h), but the 8 kHz
 * result goes into sotto's full fixed-point encoder (c/fixed/sotto_fx_enc.c, its 10 ms analysis,
 * and c/fixed/sotto_fx_lr_enc.c, sotto 1200's coder with its eight-path codebook search), the
 * encoder `sotto_enc_fx -1200` runs on the PC, instead of the slim one. The slim encoder codes a
 * low voice through a headset at two to five times its pitch on some frames; the full one's
 * harmonic fit did not on the same voices (docs/uv5rmini-headset.md, step 8).
 *
 * -D HF_SLIMC=1 keeps the full analysis (pitch, voicing, envelope) and codes it with the slim
 * encoder's coder instead (c/fixed/sotto_fx_slim.c, as sotto's `slim_enc -a full`): the full
 * encoder's pitch for less time. It builds without the full encoder's shape search
 * (SOTTO_SHAPE_SEARCH=0, the slim coder quantizes the shapes), so it fits: 59 KB of code.
 * -D SOTTO_SQUISH=MASK: sotto squish, a cheaper analysis that changes the bits (c/fixed/sotto_fx_enc.c).
 *
 * It codes the talker once at every clock of HF_CLKS (MHz; 48 leaves the clock alone), the same
 * superframes every time, and says for each:
 *   hf start clk=MHZ len=MS state=B ram=B
 *   hf sf NNN + eight superframes in hex                      (the first pass only)
 *   hf end clk=MHZ sf=N hash=XXXXXXXX
 *   hf time clk=MHZ blocks=N dec=MEAN/MAX enc=MEAN/MAX us sf40=MEAN/MAX us load=P% max=P%
 * dec: the CVSD decoder per 10 ms block, enc: the encoder per 10 ms block (its superframe's
 * coding lands on one block in four), sf40: both over every 40 ms (one superframe of air), load:
 * the mean of sf40 against 40 ms, max: the busiest 40 ms against 40 ms. Times are the image's
 * 100 us ticks, so a block's MAX is within 100 us.
 * The clock: JieLi's clock code as mod/hs_clk.h ("hs clk ..." once, then at every clock
 *   hf clk sys=KHZ loops=N bus=ok|bad bad=N    (the BK4829's bus checked at that clock); with any clock but 48 the module ends by the watchdog's reset ("hf end
 * reset"), so the image comes back at the bootloader's clocks.
 *
 * mod/host/hsfull_host.c is the PC twin (the same "hf sf" and "hf end" lines); its --pcm output
 * coded by sotto's own `sotto_enc_fx -1200` gives the same superframes.
 * Nothing goes on the air, nothing is written to flash.
 *
 * -D HF_PROF=1 adds, after each pass, the time of sotto's own FX_PROF sections per block:
 *   hf prof clk=MHZ ID=US/CALLS10 ...   (us a 10 ms block, calls a block x 10; ids in sotto's c/fixed)
 * -D HF_IMAGE=1 (--level 6): the image's own squish (api->enc, image 9 on) timed instead.
 * -D HS_MS=N: the talker's length (4000 by default). -D HF_CLKS=48,96,120 (the default).
 * Link: --level 5 --jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"
#include "hsenc_core.h"
#include "bt/cvsd.c"

static const mm_api_t *A;
static void hs_say(const char *s) { A->say(s); }

/* calloc and free for the codec's create calls: a pool in the arena, emptied before every pass */
static uint8_t *hf_pool, *hf_pool_end, *hf_next;
void *calloc(size_t n, size_t size) {
  uint8_t *p = hf_next;
  size_t b = (n * size + 7u) & ~(size_t)7u;
  if ((size_t)(hf_pool_end - p) < b) return 0;
  hf_next = p + b;
  memset(p, 0, b);
  return p;
}
void free(void *p) { (void)p; }

#ifndef HF_PROF
#define HF_PROF 0
#endif
#if HF_PROF
/* -D HF_PROF=1: sotto's FX_PROF sections timed on the image's timer 2 (system/tick.c: the 24 MHz
   crystal / 512, 46,875 Hz, 16 bits, counting without interrupts), read here straight from its
   counter; per section the time inside it (nested sections count in both) and the calls. A
   section's sum of 21.3 us steps is right on average over many calls. */
#define FX_PROFILE 1
#include "../../../c/fixed/fx.h"        /* its fx_prof declared before the filter below */
#define HF_NPROF 36
#ifndef HF_PMASK                        /* the analysis's sections; the coder's own (28, 36, 37) and */
#define HF_PMASK 0x86000A33Full        /* the many small calls (14, 31, 38) left out */
#endif
typedef struct {                        /* on mm_main's stack: the arena has no room to spare */
  uint32_t t[HF_NPROF], n[HF_NPROF];
  uint16_t t0[HF_NPROF];
} hf_prof_t;
static hf_prof_t *hf_pr;
static void hf_prof(int id, int start) {
  uint16_t now = (uint16_t)*(volatile uint32_t *)0x1E0604u;
  if (start) hf_pr->t0[id] = now;
  else hf_pr->t[id] += (uint16_t)(now - hf_pr->t0[id]), hf_pr->n[id]++;
}
#define fx_prof(id, start) ((HF_PMASK >> (id)) & 1u ? hf_prof(id, start) : (void)0)
#endif
#ifndef HF_IMAGE
#define HF_IMAGE 0
#endif
#if HF_IMAGE
/* -D HF_IMAGE=1 (--level 6, image 9 on): the image's own sotto squish (api->enc, system/enc.c,
   run from flash) instead of a linked copy, the same chain and lines; its state in the arena.
   The same superframes as -D HF_SLIMC=1 -D SOTTO_SQUISH=3 (hash d3072cf0). */
#if HF_PROF
#error "HF_PROF times the linked encoder's sections: not with HF_IMAGE"
#endif
#define HF_BYTES 6
#define HF_SF_MAX 16
#define HF_TAIL 8u
typedef int hf_enc_t;
static inline uint32_t hf_bytes(void) { return A->enc->state_bytes(); }
static inline int hf_open(hs_chain_t *c, hf_enc_t *h) {
  (void)h;
  hs_gen_init(&c->g);
  cvsd_enc_init(&c->ce);
  cvsd_dec_init(&c->cd);
  c->hash = 2166136261u;
  c->n_sf = 0;
  return A->enc->open(hf_pool, (uint32_t)(hf_pool_end - hf_pool));
}
/* one block in; last: then the flush. Every superframe popped into sf and hashed. */
static inline int hf_block(hs_chain_t *c, hf_enc_t *h, int last, uint8_t sf[HF_SF_MAX][HF_BYTES]) {
  int n = 0, k;
  (void)h;
  A->enc->block(c->pcm);
  if (last) A->enc->flush();
  while (n < HF_SF_MAX && A->enc->pop(sf[n])) n++;
  for (k = 0; k < n; k++) {
    uint32_t i;
    for (i = 0; i < HF_BYTES; i++) c->hash = (c->hash ^ sf[k][i]) * 16777619u;
    c->n_sf++;
  }
  return n;
}
#else
#include "hsfull_core.h"
#endif

#ifndef HS_MS
#define HS_MS 4000
#endif
#ifndef HF_CLKS
#define HF_CLKS 48, 96, 120
#endif
#ifndef HS_CLK_MHZ
#define HS_CLK_MHZ 96                   /* hs_clk.h: anything but 48 sets the tree up */
#endif
#include "hs_clk.h"

static char *hf_line_sf(char *p, uint32_t first, const uint8_t *b, uint32_t n) {
  uint32_t k;
  p = mm_put(p, "hf sf ");
  if (first < 100) *p++ = '0';
  if (first < 10) *p++ = '0';
  p = mm_int(p, (int32_t)first);
  *p++ = ' ';
  for (k = 0; k < n; k++) p = mm_hex(p, b[k], 2);
  return p;
}

static char *hf_us(char *p, uint32_t sum_ticks, uint32_t n, uint32_t max_ticks) {
  p = mm_int(p, (int32_t)(sum_ticks * 100u / (n ? n : 1u)));
  *p++ = '/';
  return mm_int(p, (int32_t)(max_ticks * 100u));
}

/* one pass of the talker at the clock now set; 0, or -1 no RAM, -2 stopped from the cable */
static int hf_pass(uint32_t mhz, int lines) {
  static hs_chain_t c;
  static hf_enc_t h;
  uint8_t sf[HF_SF_MAX][HF_BYTES], line[8 * HF_BYTES];
  uint32_t blocks = HS_MS / 10u, b, in_line = 0, k;
  uint32_t t_dec = 0, t_enc = 0, max_dec = 0, max_enc = 0, w = 0, w_sum = 0, w_max = 0, w_n = 0;
  char t[224], *p;

  hf_next = hf_pool;
  p = mm_int(mm_put(t, "hf start clk="), (int32_t)mhz);
  p = mm_int(mm_put(p, " len="), HS_MS);
  p = mm_int(mm_put(p, " state="), (int32_t)hf_bytes());
  mm_int(mm_put(p, " ram="), (int32_t)(hf_pool_end - hf_pool));
  A->say(t);
#if HF_PROF
  memset(hf_pr, 0, sizeof *hf_pr);
#endif
  if (hf_open(&c, &h)) return -1;
  for (b = 0; b < blocks + HF_TAIL; b++) {
    uint32_t t0, t1, t2;
    int got;
    if (A->poll()) return -2;
    hs_air(&c);                         /* the headset's side: not counted */
    t0 = A->ticks();
    hs_decode(&c);
    t1 = A->ticks();
    got = hf_block(&c, &h, b == blocks + HF_TAIL - 1u, sf);
    t2 = A->ticks();
    t_dec += t1 - t0;
    t_enc += t2 - t1;
    if (t1 - t0 > max_dec) max_dec = t1 - t0;
    if (t2 - t1 > max_enc) max_enc = t2 - t1;
    w += t2 - t0;
    if ((b & 3u) == 3u) {               /* 40 ms: one superframe of air */
      w_sum += w;
      if (w > w_max) w_max = w;
      w_n++;
      w = 0;
    }
    for (k = 0; k < (uint32_t)got && lines; k++) {
      memcpy(line + in_line * HF_BYTES, sf[k], HF_BYTES);
      if (++in_line == 8) {
        hf_line_sf(t, c.n_sf - (uint32_t)got + k + 1u - 8u, line, sizeof line);
        A->say(t);
        in_line = 0;
      }
    }
  }
  if (in_line) {
    hf_line_sf(t, c.n_sf - in_line, line, in_line * HF_BYTES);
    A->say(t);
  }
  p = mm_int(mm_put(t, "hf end clk="), (int32_t)mhz);
  p = mm_int(mm_put(p, " sf="), (int32_t)c.n_sf);
  mm_hex(mm_put(p, " hash="), c.hash, 8);
  A->say(t);
  p = mm_int(mm_put(t, "hf time clk="), (int32_t)mhz);
  p = mm_int(mm_put(p, " blocks="), (int32_t)(blocks + HF_TAIL));
  p = hf_us(mm_put(p, " dec="), t_dec, blocks + HF_TAIL, max_dec);
  p = hf_us(mm_put(p, " enc="), t_enc, blocks + HF_TAIL, max_enc);
  p = hf_us(mm_put(p, " us sf40="), w_sum, w_n, w_max);
  p = mm_int(mm_put(p, " us load="), (int32_t)(w_sum * 100u / (w_n ? w_n : 1u) / 400u));
  p = mm_int(mm_put(p, "% max="), (int32_t)(w_max * 100u / 400u));
  mm_put(p, "%");
  A->say(t);
#if HF_PROF
  /* hf prof clk=MHZ ID=US/CALLS ...: per 10 ms block, us and calls x 10 (a tenth of a call) */
  p = mm_int(mm_put(t, "hf prof clk="), (int32_t)mhz);
  for (k = 0; k < HF_NPROF; k++) {
    if (!hf_pr->n[k]) continue;
    if (p - t > 180) {
      A->say(t);
      p = mm_int(mm_put(t, "hf prof clk="), (int32_t)mhz);
    }
    *p++ = ' ';
    p = mm_int(p, (int32_t)k);
    *p++ = '=';
    p = mm_int(p, (int32_t)(hf_pr->t[k] * 64u / 3u / (blocks + HF_TAIL)));
    *p++ = '/';
    p = mm_int(p, (int32_t)(hf_pr->n[k] * 10u / (blocks + HF_TAIL)));
  }
  A->say(t);
#endif
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const uint32_t clks[] = {HF_CLKS};
  uint32_t i;
  int rc = 0, set_up = 0;
  uint16_t id48;
#if HF_PROF
  hf_prof_t prof;
  hf_pr = &prof;
#endif
  A = api;
  id48 = A->fd_read(0x00);
  hf_pool = ram;
  hf_pool_end = ram + ram_len;
  for (i = 0; i < sizeof clks / sizeof clks[0] && rc == 0; i++) {
    if (clks[i] != 48u && !set_up) {
      hs_clk_start();                   /* the tree, HS_CLK_MHZ, the bus check, "hs clk" */
      set_up = 1;
    }
    if (set_up) {                       /* the new clock, and the BK4829's bus at it (the image's */
      char t[96], *p;                   /* own reads after the module), as hs_clk.h checks it */
      int ok;
      hs_clk(clks[i] * 1000000u);
      ok = hs_bus_check(id48);
      p = mm_int(mm_put(t, "hf clk sys="), (int32_t)((u32)clk_get("sys") / 1000u));
      p = mm_int(mm_put(p, " loops="), (int32_t)hs_loops_per_ms());
      p = mm_put(mm_put(p, " bus="), ok ? "ok" : "bad");
      mm_int(mm_put(p, " bad="), (int32_t)bus_bad);
      A->say(t);
    }
    rc = hf_pass(clks[i], i == 0 && !HF_PROF);     /* profiled: the hash alone (room) */
  }
  if (clk_up) {
    hs_clk(48000000u);
    hs_say("hf end reset");
    A->delay_us(300000);                /* the lines out at 9600 baud first */
    for (;;) {}                         /* no more feeding: the watchdog resets (mod/hang.c) */
  }
  return rc;
}
