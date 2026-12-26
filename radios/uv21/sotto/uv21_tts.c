/* uv21_tts: the radio speaks with Sotto-Micro, the 8 KB neural voice (sotto c/tts/stts_net.c and
 * c/tts/voices/micro.stts, blowfang docs/k6-sotto-tts.md; its token half in SPI flash): phoneme ids in, 8 kHz speech out of
 * sotto's own synthesiser (sotto_dec_synth_raw, the decoder the radio already links for sotto
 * 1200), integers only, in the firmware's 12 KB arena. uv21_sotto.c plays it (uv21_say) through
 * the receiver's PWM path; the bench (tts_bench.c, tests/test_uv21_tts.py) runs the same code on
 * the emulated Cortex-M4 and checks it against the host build bit for bit.
 *
 * What it says: phoneme ids that came over the cable, or a frequency, from the words in
 * uv21_tts_words.h (sotto's front end wrote their ids: radios/uv21/sotto/tts_words.py).
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <string.h>
#include "tts/stts_net.h"
#include "fixed/fx.h"
#include "uv21_tts.h"
#include "uv21_tts_words.h"

struct sotto_dec *sotto_dec_create(void);
void sotto_dec_destroy(struct sotto_dec *d);
void sp_dec_pool(void *mem, unsigned bytes);
unsigned sp_dec_need(void);

/* the voice in two pieces (radios/uv21/sotto/tts_voice.py): its header and part B in the image, part A
   (the token side, 4,080 B) in SPI flash at UV21_TTS_SPI, written once by mod/ttsspi.c */
extern const unsigned char uv21_tts_hdr[32];
extern const unsigned char uv21_tts_b[];
extern const unsigned uv21_tts_a_len, uv21_tts_a_crc, uv21_tts_b_len;
void uv21_tts_spi_read(uint32_t off, uint8_t *buf, uint32_t n);   /* the firmware's (base/sotto.c) */

/* the arena: this state, the network's, a region that holds part A while the token stack runs and
   the decoder's pool after, then the token rows (nothing in .bss: it would come off the stack;
   uv21_tts_frame and uv21_tts_hash take the same ram) */
struct tts {
  stts_t *s;
  struct sotto_dec *dec;
  int16_t *tokx;
  uint8_t dur[UV21_TTS_MAXTOK];
  uint8_t ids[UV21_TTS_MAXTOK];
  stts_params_t p[2];
  int have, frames, left;
  int tail, quiet;                 /* the frames of the final "." and EOS; quiet ones in a row there */
  uint32_t hash;
};

/* The voice learnt Kokoro's silences: about 240 ms at the start of BOS, and 200 ms over the final
   "." and EOS (review, docs/sotto-tts-c-port-review.md 4.1). The radio skips the BOS frames
   before the first one at LEAD_DB or louder (in uv21_tts_start, before the audio starts, so
   playback never waits on skipped frames), and in the final "." and EOS stops at the third frame
   in a row at or under TAIL_DB. Both far below the speech (its vowels near +75 dB). */
#define LEAD_DB (-10 * 256)
#define TAIL_DB (-50 * 256)

static uint32_t align8(uint32_t v) { return (v + 7u) & ~7u; }

static uint32_t crc32(const uint8_t *p, uint32_t n) {
  uint32_t c = ~0u;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; k++) c = c & 1 ? (c >> 1) ^ 0xEDB88320u : c >> 1;
  }
  return ~c;
}

int uv21_tts_start(uint8_t *ram, uint32_t ram_len, const uint8_t *ids, int n) {
  uint32_t need = sp_dec_need(), alen = uv21_tts_a_len;
  uint32_t region = need > alen ? need : alen;
  if (n < 2 || n > UV21_TTS_MAXTOK || ram_len < sizeof(struct tts)) return -4;
  struct tts *T = (struct tts *)ram;
  memset(T, 0, sizeof *T);
  ram += align8(sizeof *T), ram_len -= align8(sizeof *T);
  T->s = (stts_t *)ram;
  uint8_t *a = ram + align8(sizeof(stts_t));
  uint32_t at = align8((uint32_t)(a - ram) + region);
  if (at > ram_len) return -2;
  uv21_tts_spi_read(0, a, alen);
  if (crc32(a, alen) != uv21_tts_a_crc) return -5;     /* part A isn't in SPI flash (ttsspi) */
  int r = stts_init_parts(T->s, uv21_tts_hdr, a, alen, uv21_tts_b, uv21_tts_b_len);
  if (r) return r;
  if (at + (uint32_t)n * (uint32_t)T->s->d * 2u > ram_len) return -2;
  T->tokx = (int16_t *)(ram + at);
  memcpy(T->ids, ids, (size_t)n);
  T->frames = stts_start(T->s, T->ids, n, T->tokx, T->dur);   /* the last use of part A */
  sp_dec_pool(a, need);
  T->dec = sotto_dec_create();
  if (!T->dec) return -2;
  T->left = T->frames;
  T->tail = T->dur[n - 1] + (T->ids[n - 2] == 3 ? T->dur[n - 2] : 0);   /* "." then EOS */
  T->hash = 2166136261u;
  for (int k = 0; k < T->dur[0] && T->left > 0; k++) {  /* the leading silence */
    int16_t o[STTS_NOUT];
    if (!stts_frame(T->s, o)) break;
    T->left--;
    stts_params(o, &T->p[0]);
    if (T->p[0].en >= LEAD_DB) {                       /* the first frame it plays */
      T->have = 1;
      break;
    }
  }
  return T->frames;
}

static void raw(const stts_params_t *p, fx_rawframe_t *r) {
  r->wo = p->wo, r->en = p->en, r->v[0] = p->v[0], r->v[1] = p->v[1];
  memcpy(r->rk, p->rk, sizeof r->rk);
}

/* the next 20 ms (160 samples); 0 once all are out. A frame plays once the next is known (its
   odd half glides into it), so the network runs a frame ahead of the synthesiser. */
int uv21_tts_frame(uint8_t *ram, int16_t pcm[160]) {
  struct tts *T = (struct tts *)ram;
  int16_t o[STTS_NOUT];
  for (;;) {
    int ok = T->left > 0 && stts_frame(T->s, o);
    if (ok) {
      T->left--;
      stts_params(o, &T->p[T->have & 1]);
      if (T->left < T->tail) {                         /* in EOS: the trailing silence */
        T->quiet = T->p[T->have & 1].en <= TAIL_DB ? T->quiet + 1 : 0;
        if (T->quiet > 2) ok = 0, T->left = 0;
      }
    }
    if (!T->have && !ok) return 0;
    if (T->have) {
      fx_rawframe_t a, b;
      raw(&T->p[(T->have - 1) & 1], &a);
      if (ok) raw(&T->p[T->have & 1], &b);
      sotto_dec_synth_raw(T->dec, &a, ok ? &b : 0, pcm);
      for (int i = 0; i < 160; i++) {
        uint16_t v = (uint16_t)pcm[i];
        T->hash = (T->hash ^ (v & 0xFFu)) * 16777619u;
        T->hash = (T->hash ^ (v >> 8)) * 16777619u;
      }
      T->have = ok ? T->have + 1 : 0;
      return 1;
    }
    T->have = 1;
  }
}

uint32_t uv21_tts_hash(const uint8_t *ram) { return ((const struct tts *)ram)->hash; }

/* the decoder back to its pool (sp_free empties it), so the next uv21_tts_start finds it free:
   the pool counts what it lent until everything comes back, and nothing else here empties it */
void uv21_tts_end(uint8_t *ram) {
  struct tts *T = (struct tts *)ram;
  if (T->dec) sotto_dec_destroy(T->dec), T->dec = 0;
}

/* the ids of "four four zero point eight five megahertz." for hz: the MHz digits, "point" and the
   kHz digits with trailing zeros dropped (one kept), BOS and EOS around */
int uv21_tts_freq_ids(uint32_t hz, uint8_t *ids, int max) {
  char d[16];
  int nd = 0, n = 0;
  uint32_t mhz = hz / 1000000u, khz = (hz % 1000000u + 500u) / 1000u;
  if (khz >= 1000u) mhz++, khz -= 1000u;
  char t[12];
  int nt = 0;
  do t[nt++] = (char)('0' + mhz % 10u), mhz /= 10u; while (mhz && nt < 11);
  while (nt) d[nd++] = t[--nt];
  d[nd++] = '.';
  d[nd++] = (char)('0' + khz / 100u), d[nd++] = (char)('0' + khz / 10u % 10u), d[nd++] = (char)('0' + khz % 10u);
  while (d[nd - 1] == '0' && d[nd - 2] != '.') nd--;
  if (max < 2) return -1;
  ids[n++] = 0;
  for (int i = 0; i <= nd; i++) {
    const uint8_t *w = i == nd ? TTSW_MEGAHERTZ : d[i] == '.' ? TTSW_POINT : TTSW_DIGIT[d[i] - '0'];
    int len = w[0];
    if (n + len + 2 > max) return -1;
    if (i) ids[n++] = 2;                       /* a word space */
    memcpy(ids + n, w + 1, (size_t)len);
    n += len;
  }
  ids[n++] = 3;                                /* "." */
  ids[n++] = 1;
  return n;
}
