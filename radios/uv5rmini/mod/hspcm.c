/* hspcm.c: the headset's own voice, kept as it came over the air and sent up the cable after each
 * talk (docs/uv5rmini-headset.md, "Capturing the headset's voice"). For the pitch work: the 8 kHz
 * samples the sotto encoder sees, from a real headset, with nothing on the air. Needs image 8
 * (module level 5); the host is mod/hshost.c.
 *
 * Each voice link's CVSD bytes (one byte is one 8 kHz sample) are copied into the module's RAM
 * from the link's first packet, as long as they fit (about 8 s). hfp_ag.c's decoder starts afresh
 * on each voice link, so the PC's decoder (bt/cvsd.c, tools/hs_pcm_dump.py) gives back exactly
 * the samples the radio had, and mod/host/hsenc_host's chain codes them to the same superframes.
 * After the voice link closes, the bytes go up the cable as base64 lines, one per pass, ~85 ms
 * each at 9600 baud (about 2 minutes for 8 s); a talk while lines are owed is not kept (the
 * screen says WAIT), and the lines pause while a voice link is up. The module transmits nothing.
 *
 * Lines on the cable (besides hshost.c's):
 *   hs cap start ram=N sec=S          the room, in bytes and whole seconds
 *   hs cap talk=K n=N full=F fnv=XXXXXXXX     a voice link closed: K-th kept, N bytes, F: it ran out of room
 *   hs raw K OFFSET BASE64            48 bytes of talk K at byte OFFSET (the last line shorter)
 *   hs raw end talk=K n=N fnv=XXXXXXXX        all of talk K sent (FNV-1a of its N bytes)
 *   hs cap skip total=N               voice links while lines were owed: not kept
 *   hs cap end kept=K skipped=N cut=C     C: lines still owed at the end
 * Builds: -D HS_SECONDS=N (default 1500); -D HS_CAP_LIMIT=N: at most N bytes a talk (default:
 * all the room).
 * SPDX-License-Identifier: MIT */
#ifndef HS_SECONDS
#define HS_SECONDS 1500
#endif
#define HS_APP 1
#define HAG_RAW 1                       /* hfp_ag.c hands each voice packet's bytes to hag_raw */
#include "hshost.c"

#ifndef HS_CAP_LIMIT
#define HS_CAP_LIMIT 0x7FFFFFFF
#endif
#define HS_RAW_LINE 48                  /* bytes a line: 64 base64 characters */

static uint8_t *c_buf;
static uint32_t c_len, c_n, c_fnv, d_at, d_n, d_shown, n_kept, n_skip, n_skip_said;
static int c_on, c_full, c_done;        /* c_done: a closed talk whose lines are owed */

static uint32_t fnv1a(const uint8_t *p, uint32_t n) {
  uint32_t h = 2166136261u;
  while (n--) h = (h ^ *p++) * 16777619u;
  return h;
}

static void hag_raw(const uint8_t *p, int n) {
  if (!p) {                                        /* a new voice link */
    if (c_on || c_done) { n_skip++; return; }     /* (said after the lines: none while voice is up) */
    c_on = 1;
    c_n = 0;
    c_full = 0;
    return;
  }
  if (!c_on || c_done) return;
  while (n-- > 0) {
    if (c_n >= c_len) { c_full = 1; return; }
    c_buf[c_n++] = *p++;
  }
}

static void cap_screen(const char *l1, const char *l2) {
  const char *l[3];
  l[0] = "HEADSET PCM";
  l[1] = l1;
  l[2] = l2;
  A->lines(l, 3);
}

static int hs_app_start(uint8_t *ram, uint32_t ram_len) {
  char t[64], *p;
  c_buf = ram;
  c_len = ram_len < (uint32_t)HS_CAP_LIMIT ? ram_len : (uint32_t)HS_CAP_LIMIT;
  p = mm_int(mm_put(t, "hs cap start ram="), (int32_t)c_len);
  mm_int(mm_put(p, " sec="), (int32_t)(c_len / 8000u));
  hs_say(t);
  return c_len < 8000u ? -1 : 0;                   /* less than a second: not worth a run */
}

static void hs_app_pcm(const int16_t *x, int n) { (void)x; (void)n; }
static void hs_app_event(int e) { (void)e; }

static void raw_line(void) {
  static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  char t[112], *p;
  uint32_t n = d_n - d_at < HS_RAW_LINE ? d_n - d_at : HS_RAW_LINE, k;
  const uint8_t *s = c_buf + d_at;
  p = mm_int(mm_put(t, "hs raw "), (int32_t)n_kept);
  p = mm_int(mm_put(p, " "), (int32_t)d_at);
  *p++ = ' ';
  for (k = 0; k < n; k += 3) {
    uint32_t v = (uint32_t)s[k] << 16 | (k + 1 < n ? (uint32_t)s[k + 1] << 8 : 0u) |
                 (k + 2 < n ? (uint32_t)s[k + 2] : 0u);
    *p++ = b64[v >> 18 & 63u];
    *p++ = b64[v >> 12 & 63u];
    *p++ = k + 1 < n ? b64[v >> 6 & 63u] : '=';
    *p++ = k + 2 < n ? b64[v & 63u] : '=';
  }
  *p = 0;
  hs_say(t);
  d_at += n;
}

static int hs_app_poll(uint32_t ms) {
  char t[80], *p;
  int st = hag_state();
  (void)ms;
  if (st == HAG_TALK) return 0;                    /* nothing on the cable while voice is up */
  if (c_on) {                                      /* the voice link closed: keep what came */
    c_on = 0;
    if (!c_n) return 0;                            /* (a link with no packets: nothing to send) */
    c_done = 1;
    n_kept++;
    d_at = 0;
    d_n = c_n;
    d_shown = 0;
    c_fnv = fnv1a(c_buf, c_n);
    p = mm_int(mm_put(t, "hs cap talk="), (int32_t)n_kept);
    p = mm_int(mm_put(p, " n="), (int32_t)c_n);
    p = mm_int(mm_put(p, " full="), c_full);
    mm_hex(mm_put(p, " fnv="), c_fnv, 8);
    hs_say(t);
    return 1;
  }
  if (!c_done) return 0;
  if (d_at < d_n) {
    uint32_t pct = d_at * 10u / d_n;
    if (pct != d_shown || d_at == 0) {             /* the screen, every tenth */
      char s[12];
      d_shown = pct;
      mm_int(mm_put(s, "SEND "), (int32_t)(pct * 10u));
      cap_screen(s, "WAIT");
    }
    raw_line();
    return 1;
  }
  p = mm_int(mm_put(t, "hs raw end talk="), (int32_t)n_kept);
  p = mm_int(mm_put(p, " n="), (int32_t)d_n);
  mm_hex(mm_put(p, " fnv="), c_fnv, 8);
  hs_say(t);
  if (n_skip != n_skip_said) {
    n_skip_said = n_skip;
    mm_int(mm_put(t, "hs cap skip total="), (int32_t)n_skip);
    hs_say(t);
  }
  c_done = 0;
  hs_screen(st);                                   /* back to READY / PTT OR BUTTON */
  return 0;
}

static void hs_app_end(void) {
  char t[64], *p;
  p = mm_int(mm_put(t, "hs cap end kept="), (int32_t)n_kept);
  p = mm_int(mm_put(p, " skipped="), (int32_t)n_skip);
  mm_int(mm_put(p, " cut="), (int32_t)(c_done ? d_n - d_at : 0u));
  hs_say(t);
}
