/* ssbtalk_core.h: one over of live SSB, sent from a timer interrupt, 8,000 slots a second. The loop
 * makes the writes (mod/ssblive_core.h) and puts them in a ring; the interrupt takes them out, so
 * the loop may be late (Bluetooth, CVSD) as long as the ring holds something. No hardware in it:
 * the PC tests it as it is (mod/host/ssbtalk_host.c).
 *
 *   st_put(&t, w, n)       n writes (a multiple of 8, ssblive_core.h's order) into the ring; 0: no room
 *   st_begin(&t, bias)     the loop, keyed and with the modulator started: an over from its lead
 *   st_slot(&t, due)       the interrupt: due slots have passed (1; more when it came late)
 *   t.phase == ST_DONE     the over is out: the loop stops the interrupt and keys down
 *
 * An over: the carrier parked and muted for ST_LEAD slots; the voice; then, when the talk has
 * ended (t.ended) and the ring is empty, a gap and AG7EW as CW inside the SSB. A talk longer than
 * ST_VOICE slots goes on in another over; the bound leaves room for the call sign inside
 * the image's 10 s in every over, so the last one always carries it. After ST_CAP slots nothing
 * is written whatever happens: the image may have keyed down.
 *
 * The includer defines ST_WRITE(reg, v): one write to the BK4829. Only 0x70 and 0x36 are written:
 * 0x36 with the bias given to st_begin and ssblive_core.h's ladder codes, or muted.
 * SPDX-License-Identifier: MIT */
#ifndef SSBTALK_CORE_H
#define SSBTALK_CORE_H
#include <stdint.h>

#ifndef ST_RING
#define ST_RING 16384u                  /* two seconds; a power of two */
#endif
#ifndef ST_LEAD
#define ST_LEAD 2400u                   /* 300 ms: the modulator settles, and the ring's head start */
#endif
#define ST_GAP 2400u                    /* 300 ms of silence before the call sign */
#define ST_UNIT 320u                    /* 40 ms a Morse unit */
#define ST_PARK 160u                    /* into a Morse gap: the carrier under the passband */
#define ST_UNITS 52u
#define ST_CAP 77600u                   /* 9.7 s, inside the over's 9.9 */
#define ST_VOICE ((ST_CAP - ST_LEAD - ST_GAP - ST_UNITS * ST_UNIT - 800u) & ~63u)
#define ST_G_NOTE 28u                   /* the call sign's note: 697 Hz over the dial (mod/fmssb.c) */
#define ST_MUTE 64u                     /* at or under 72 the amplifier is off */
#define ST_GAIN 0xD7u

enum {
  ST_IDLE,
  ST_IN_LEAD,
  ST_IN_VOICE,
  ST_IN_GAP,
  ST_IN_ID,
  ST_DONE,
};

typedef struct {
  volatile uint32_t in, out;            /* the ring: the loop moves in, the interrupt out */
  volatile uint32_t phase, ended;
  uint32_t bias, n, total, was;         /* n: slots into the phase; total: into the over */
  uint32_t voice, late, dry, low;       /* the over's counts: slots of voice, skipped, empty; the
                                           fewest writes that waited in the ring while the talk went on */
  uint32_t ided;                        /* the call sign went out whole */
  uint8_t ring[ST_RING];
} st_t;

static const uint32_t ST_CW[2] = {
  0x5771771Du,                          /* AG7EW, a bit a unit, first one lowest (mod/fmssb.c) */
  0x0001DD11u,
};

static inline uint32_t st_held(const st_t *t) { return t->in - t->out; }

static int st_put(st_t *t, const uint8_t *w, uint32_t n) {
  uint32_t i, at = t->in;
  if (ST_RING - (at - t->out) < n) return 0;
  for (i = 0; i < n; i++) t->ring[(at + i) & (ST_RING - 1u)] = w[i];
  __asm__ volatile("" ::: "memory");
  t->in = at + n;
  return 1;
}

static void st_begin(st_t *t, uint32_t bias) {
  t->bias = bias;
  t->n = t->total = t->was = 0;
  t->voice = t->late = t->dry = t->ided = 0;
  t->low = ST_RING;
  t->phase = ST_IN_LEAD;
}

static inline void st_go(st_t *t, uint32_t phase) {
  t->phase = phase;
  t->n = 0;
}

static inline uint32_t st_muted(const st_t *t) {
  return (t->bias < ST_MUTE ? 0u : ST_MUTE) << 8 | ST_GAIN;
}

/* one slot; send: 0 when its time is over (what it would have written is skipped) */
static void st_one(st_t *t, int send) {
  if (t->phase == ST_IDLE || t->phase == ST_DONE) return;
  if (++t->total >= ST_CAP) {
    st_go(t, ST_DONE);
    return;
  }
  if (t->phase == ST_IN_LEAD) {
    if (++t->n >= ST_LEAD) st_go(t, ST_IN_VOICE);
  } else if (t->phase == ST_IN_VOICE) {
    uint32_t held = st_held(t), v;
    if (!t->ended && held < t->low) t->low = held;
    if (t->total > ST_LEAD + ST_VOICE || (!held && t->ended)) {
      ST_WRITE(0x36u, st_muted(t));
      /* more of the talk waits: another over, and the call sign in the last one */
      st_go(t, held || !t->ended ? ST_DONE : ST_IN_GAP);
      return;
    }
    if (!held) {                        /* the loop fell behind: the carrier holds */
      t->dry++;
      return;
    }
    v = t->ring[t->out & (ST_RING - 1u)];
    if (!send) t->late++;
    else if ((t->out & 7u) == 0u) ST_WRITE(0x36u, t->bias << 8 | v);
    else ST_WRITE(0x70u, 0x80u | v);
    t->out++;
    t->n++;
    t->voice++;
  } else if (t->phase == ST_IN_GAP) {
    if (t->n == 0u) ST_WRITE(0x70u, 0x80u);
    if (++t->n >= ST_GAP) st_go(t, ST_IN_ID);
  } else {
    uint32_t u = t->n / ST_UNIT, k = t->n % ST_UNIT, on;
    if (u >= ST_UNITS) {
      t->ided = 1;
      st_go(t, ST_DONE);
      return;
    }
    on = ST_CW[u >> 5] >> (u & 31u) & 1u;
    if (on) {
      if (!t->was && k == 0u) ST_WRITE(0x70u, 0x80u | ST_G_NOTE);
      if (!t->was && k == 1u) {
        ST_WRITE(0x36u, t->bias << 8 | ST_GAIN);
        t->was = 1;
      }
    } else if (t->was) {
      if (k == 0u) ST_WRITE(0x36u, st_muted(t));
      if (k == ST_PARK) {
        ST_WRITE(0x70u, 0x80u);
        t->was = 0;
      }
    }
    t->n++;
  }
}

/* skipped slots: only the voice's writes are dropped; the lead, the gap and the call sign go on */
static void st_slot(st_t *t, uint32_t due) {
  while (due > 1u) {
    st_one(t, t->phase != ST_IN_VOICE);
    due--;
  }
  if (due) st_one(t, 1);
}
#endif
