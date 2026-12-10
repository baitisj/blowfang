/* micprobe.c: does the Mini's microphone reach the MCU? (Jeff, 2026-12-08: "probe ADC and mic").
 *
 * The microphone is believed to go to the BK4829's own mic input only. This module looks for
 * any road to the AC695N, with no hardware change, while a tone plays near the radio (the
 * bench's Pluto sends it on 445.850 and the IC-7100's speaker plays it):
 *
 *   1. the pins: every port's OUT IN DIR DIE PU PD and the USB pins' CON0/CON1 as the image left
 *      them ("mp port ..."), so what each pin is doing is on record;
 *   2. the chip's 10-bit converter (JieLi's adc_api.h channels, facts only) on the pins that
 *      can take it and that nothing of ours drives: PA1 (line in 0 R), PA5, PB10 (line in 2 R),
 *      PC6 (JieLi's MIC_HW_IO, the audio codec's microphone pin) and DP (one of the K-plug
 *      cable's two lines: the jack's microphone contact is the cable's data line into the
 *      radio, so the internal microphone may sit on it), PB3 (the battery) as a control. A pin
 *      the image drives (DIR 0) is only read as it is, never turned round; an input is read as
 *      it is and again with its pulls and digital input off, then put back as found. DP's pulls
 *      and direction (CON0 bits 2, 4, 6) likewise;
 *   3. the BK4829's own microphone level: register 0x64 (the chip's voice amplitude, a 20 ms
 *      meter that followed the room's sound on the K6, 2026-11-21) with the chip's mic ADC and
 *      TX DSP bits (register 0x30 bits 2 and 1) on in receive. The image refuses register 0x30
 *      except its two receive values, so these two bits are written over the chip's bus pins,
 *      under the K6's micadc.h rule (Jeff, 2026-11-19, "module writes the chip bus"): only
 *      bits 2 and 1 change, only in receive with the amplifier idle, read back after, cleared
 *      before the module returns. Nothing transmits from it: the amplifier and the transmit
 *      bits are untouched.
 *
 * Timing: the module sends its cue, the call AG7EW in Morse at amplifier step 1 (far under the
 * radio's low power) where it listens (440.850); the bench's `pluto cue` hears it and plays
 * the tone pattern on 445.850 one second after. From the call's end the module records REC_MS
 * of windows: each window takes a 20 ms burst on every pin (the mean, the AC level and the
 * amplitude at TONE_HZ and at REF_HZ, from the converter's own measured rate) and reads 0x64
 * four times. Lines are kept in RAM and said after the recording ("mr ..."), so saying costs no
 * window time.
 *
 * -D MP_CABLE_OUT=1: for the cable pulled (it shorts or loads the jack's microphone line):
 * the screen says PULL CABLE / THEN MENU; MENU starts the scan, the cue and the recording with
 * the cable out; then PLUG CABLE / THEN MENU, and only then is anything said. Without it the
 * whole run is hands-free with the cable in.
 *
 * Level 3 (tx_on for the cue). Returns the count of recorded windows.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"

#if MM_NEED_LEVEL < 3
#error "build with --level 3 or more (the cue uses tx_on)"
#endif
#ifndef MP_CABLE_OUT
#define MP_CABLE_OUT 0
#endif
#ifndef REC_MS
#define REC_MS 45000u                   /* the recording, from the cue's end */
#endif
#ifndef TONE_HZ
#define TONE_HZ 1000u                   /* the bench's tone */
#endif
#ifndef REF_HZ
#define REF_HZ 1370u                    /* a reference bin, off the tone and its harmonics */
#endif
#ifndef BURST_MS
#define BURST_MS 20u
#endif
#ifndef WAIT_MS
#define WAIT_MS 1800000u                /* cable out: 30 minutes for each MENU */
#endif
#ifndef CUE_PA
#define CUE_PA 1u                       /* the cue's amplifier step */
#endif
#ifndef NO_CUE
#define NO_CUE 0                        /* 1: no call (the simulator, or a run with no Pluto) */
#endif

#define REG32(a) (*(volatile uint32_t *)(a))
#define ADC_CON REG32(0x1E3100u)
#define ADC_RES REG32(0x1E3104u)
#define ADC_DONE (1u << 7)
#define PORT(b, o) REG32((b) + (o))
#define P_OUT 0x00u
#define P_IN  0x04u
#define P_DIR 0x08u
#define P_DIE 0x0Cu
#define P_PU  0x10u
#define P_PD  0x14u
#define PA 0x1E5000u
#define PB 0x1E5040u
#define PC 0x1E5080u
#define USB_CON0 REG32(0x1E5100u)
#define USB_CON1 REG32(0x1E5104u)
#define DP_DIR_IN (1u << 2)
#define DP_PD (1u << 4)
#define DP_PU (1u << 6)

/* the BK4829's bus (system/rf.c): chip select PC1, clock PA10, data PC0 */
#define BUS_CS 1u
#define BUS_CLK 10u
#define BUS_DATA 0u
#define MIC_BITS 0x0006u                /* register 0x30: bit 2 the mic ADC, bit 1 the TX DSP */
#define STATE_RX 0xBFF1u

#define HZ 440850000u
#define MCW_UNIT_MS 48u                 /* 25 wpm, 800 Hz on tone 1, as mod/link.h */
#define MCW_WORD 8260u
#define MCW_ON 0xBC00u

typedef struct {
  const char *name;
  uint32_t ch;                          /* the converter's channel */
  uint32_t port;                        /* 0: DP */
  uint32_t pin;
} pin_t;

#ifndef MP_AF
#define MP_AF 0                         /* 1: the receiver's audio, not the mic: see below */
#endif
#if MP_AF
/* -D MP_AF=1: does the BK4829's receive audio reach a converter pin? The Pluto sends the tone
 * on the channel the Mini listens to (440.850) after the cue; the chip's audio and amplifier
 * are switched on (api->speaker), the mic bits stay off, and every converter pin that is not a
 * clock, a display line or the chip's bus is read (inputs released as before, outputs as found) */
static const pin_t PINS[] = {
  {"pa1", 0x0u, PA, 1u},
  {"pa5", 0x1u, PA, 5u},
  {"pa6", 0x2u, PA, 6u},
  {"pa12", 0x4u, PA, 12u},
  {"pb8", 0x8u, PB, 8u},
  {"pb10", 0x9u, PB, 10u},
  {"pc4", 0xAu, PC, 4u},
  {"pc5", 0xDu, PC, 5u},
  {"pc6", 0xBu, PC, 6u},
};
#else
static const pin_t PINS[] = {
  {"pa1", 0x0u, PA, 1u},
  {"pa5", 0x1u, PA, 5u},
  {"pb10", 0x9u, PB, 10u},
  {"pc6", 0xBu, PC, 6u},
  {"dp", 0xCu, 0u, 0u},
  {"pb3", 0x6u, PB, 3u},
};
#endif
#define NPINS (sizeof PINS / sizeof PINS[0])

/* sin, a quarter of 256 steps, Q14 */
static const int16_t QSIN[64] = {
  0, 402, 804, 1205, 1606, 2006, 2404, 2801, 3196, 3590, 3981, 4370, 4756, 5139, 5520, 5897,
  6270, 6639, 7005, 7366, 7723, 8076, 8423, 8765, 9102, 9434, 9760, 10080, 10394, 10702, 11003, 11297,
  11585, 11866, 12140, 12406, 12665, 12916, 13160, 13395, 13623, 13842, 14053, 14256, 14449, 14635, 14811, 14978,
  15137, 15286, 15426, 15557, 15679, 15791, 15893, 15986, 16069, 16143, 16207, 16261, 16305, 16340, 16364, 16379,
};

static const mm_api_t *A;
static char *txt;                       /* the kept lines */
static uint32_t txt_n, txt_cap;
static uint16_t *buf;                   /* one burst */
static uint32_t buf_cap;
static uint32_t fs;                     /* conversions a second */
static uint32_t inc_tone, inc_ref;      /* phase steps (2^32 a turn) */
static uint32_t lost;                   /* conversions that never ended */

static int32_t sin256(uint32_t ph) {    /* ph: the top 8 bits of the phase */
  uint32_t q = ph & 63u;
  switch ((ph >> 6) & 3u) {
    case 0: return QSIN[q];
    case 1: return q ? QSIN[64 - q] : 16384;
    case 2: return -QSIN[q];
    default: return q ? -QSIN[64 - q] : -16384;
  }
}

static uint64_t udiv64(uint64_t n, uint32_t d) {
  uint64_t q = 0, r = 0;
  if (!d) return 0;
  for (int i = 63; i >= 0; i--) {
    r = (r << 1) | ((n >> i) & 1u);
    if (r >= d) {
      r -= d;
      q |= (uint64_t)1 << i;
    }
  }
  return q;
}

static uint32_t isqrt64(uint64_t v) {
  uint64_t r = 0, b = (uint64_t)1 << 62;
  while (b > v) b >>= 2;
  while (b) {
    if (v >= r + b) {
      v -= r + b;
      r = (r >> 1) + b;
    } else {
      r >>= 1;
    }
    b >>= 2;
  }
  return (uint32_t)r;
}

/* a line: kept for later (keep) or said now */
static void out(const char *s, int keep) {
  if (!keep) {
    A->say(s);
    return;
  }
  while (*s && txt_n + 2 < txt_cap) txt[txt_n++] = *s++;
  if (txt_n + 1 < txt_cap) txt[txt_n++] = '\n';
}

static void flush(void) {
  char line[200];
  uint32_t i = 0, n = 0;
  while (i < txt_n) {
    char c = txt[i++];
    if (c == '\n' || n == sizeof line - 1) {
      line[n] = 0;
      A->say(line);
      n = 0;
      if (A->poll()) return;
    } else {
      line[n++] = c;
    }
  }
}

/* ---- the converter ---- */
static void adc_start(uint32_t ch) {
  ADC_CON = 6u | 15u << 12 | (ch & 15u) << 8 | 1u << 3 | 1u << 6;
  ADC_CON |= 1u << 4;
  ADC_CON |= 1u << 6;
}

static uint32_t adc_next(void) {
  uint32_t v, k = 0;
  while (!(ADC_CON & ADC_DONE)) {
    if (++k > 20000u) {
      lost++;
      ADC_CON |= 1u << 6;
      return 0;
    }
  }
  v = ADC_RES & 0x3FFu;
  ADC_CON |= 1u << 6;
  return v;
}

/* the conversions a second, timed on the image's 100 us ticks over 4096 of them (PB3) */
static void adc_rate(void) {
  uint32_t was = ADC_CON, t0, dt;
  adc_start(6u);
  adc_next();
  adc_next();
  t0 = A->ticks();
  for (int i = 0; i < 4096 && !lost; i++) adc_next();
  dt = lost ? 0 : A->ticks() - t0;
  ADC_CON = was;
  fs = dt ? (uint32_t)udiv64((uint64_t)4096u * 10000u, dt) : 0;
  inc_tone = fs ? (uint32_t)udiv64((uint64_t)TONE_HZ << 32, fs) : 0;
  inc_ref = fs ? (uint32_t)udiv64((uint64_t)REF_HZ << 32, fs) : 0;
}

typedef struct {
  uint16_t mean, lo, hi;                /* counts */
  uint16_t rms, tone, ref;              /* counts x 100 */
} burst_t;

/* the amplitude at a phase step, counts x 100, about the burst's mean */
static uint32_t amp(uint32_t n, uint32_t mean, uint32_t inc) {
  int64_t i = 0, q = 0;
  uint32_t ph = 0;
  for (uint32_t k = 0; k < n; k++) {
    int32_t d = (int32_t)buf[k] - (int32_t)mean;
    i += (int64_t)d * sin256(ph >> 24);
    q += (int64_t)d * sin256((ph >> 24) + 64u);
    ph += inc;
  }
  i >>= 8;
  q >>= 8;
  /* 2 |I + jQ| / n, Q14 back out, x 100 */
  return (uint32_t)udiv64((uint64_t)isqrt64((uint64_t)(i * i + q * q)) * 200u, n) >> 6;
}

static void burst(uint32_t ch, uint32_t n, burst_t *b) {
  uint32_t sum = 0, lo = 0x3FFu, hi = 0, mean;
  uint64_t ss = 0;
  if (n > buf_cap) n = buf_cap;
  adc_start(ch);
  adc_next();
  adc_next();
  for (uint32_t k = 0; k < n; k++) {
    uint32_t v = lost > 8u ? 0 : adc_next();   /* a converter that stopped: no 4 s hang */
    buf[k] = (uint16_t)v;
    sum += v;
    if (v < lo) lo = v;
    if (v > hi) hi = v;
  }
  mean = sum / n;
  for (uint32_t k = 0; k < n; k++) {
    int32_t d = (int32_t)buf[k] - (int32_t)mean;
    ss += (uint64_t)((int64_t)d * d);
  }
  b->mean = (uint16_t)mean;
  b->lo = (uint16_t)lo;
  b->hi = (uint16_t)hi;
  b->rms = (uint16_t)isqrt64(udiv64(ss * 10000u, n));
  b->tone = (uint16_t)amp(n, mean, inc_tone);
  b->ref = (uint16_t)amp(n, mean, inc_ref);
}

/* a pin's set-up, to change for a reading and put back as found */
typedef struct { uint32_t dir, die, pu, pd, con0; } pinstate_t;

static int is_input(const pin_t *p) {
  if (!p->port) return (USB_CON0 & DP_DIR_IN) != 0;
  return (PORT(p->port, P_DIR) >> p->pin) & 1u;
}

static void save(const pin_t *p, pinstate_t *s) {
  if (!p->port) {
    s->con0 = USB_CON0;
    return;
  }
  s->dir = PORT(p->port, P_DIR);
  s->die = PORT(p->port, P_DIE);
  s->pu = PORT(p->port, P_PU);
  s->pd = PORT(p->port, P_PD);
}

/* an input's pulls and digital input off (DP: an input, pulls off) */
static void release(const pin_t *p) {
  uint32_t m = 1u << p->pin;
  if (!p->port) {
    USB_CON0 = (USB_CON0 | DP_DIR_IN) & ~(DP_PU | DP_PD);
    return;
  }
  PORT(p->port, P_PU) &= ~m;
  PORT(p->port, P_PD) &= ~m;
  PORT(p->port, P_DIE) &= ~m;
}

static void restore(const pin_t *p, const pinstate_t *s) {
  uint32_t m = 1u << p->pin;
  if (!p->port) {
    USB_CON0 = s->con0;
    return;
  }
  PORT(p->port, P_PU) = (PORT(p->port, P_PU) & ~m) | (s->pu & m);
  PORT(p->port, P_PD) = (PORT(p->port, P_PD) & ~m) | (s->pd & m);
  PORT(p->port, P_DIE) = (PORT(p->port, P_DIE) & ~m) | (s->die & m);
  PORT(p->port, P_DIR) = (PORT(p->port, P_DIR) & ~m) | (s->dir & m);
}

/* a reading of one pin: as found (released 0), or released if it is an input. -> 0: skipped
 * (released asked of a driven pin) */
static int read_pin(const pin_t *p, int released, uint32_t n, burst_t *b) {
  pinstate_t s;
  uint32_t was = ADC_CON;
  int in = is_input(p);
  if (released && !in && p->port) return 0;
  save(p, &s);
  if (released) release(p);
  burst(p->ch, n, b);
  restore(p, &s);
  ADC_CON = was;
  return 1;
}

static char *put_burst(char *p, const burst_t *b, int full) {
  if (full) {
    p = mm_int(mm_put(p, " m="), b->mean);
    p = mm_int(mm_put(p, " lo="), b->lo);
    p = mm_int(mm_put(p, " hi="), b->hi);
    p = mm_int(mm_put(p, " rms="), b->rms);
    p = mm_int(mm_put(p, " t="), b->tone);
    p = mm_int(mm_put(p, " r="), b->ref);
  } else if (MP_AF) {                   /* shorter: nine pins on one line */
    p = mm_int(mm_put(p, " "), b->rms);
    p = mm_int(mm_put(p, ","), b->tone);
  } else {
    p = mm_int(mm_put(p, " "), b->mean);
    p = mm_int(mm_put(p, ","), b->rms);
    p = mm_int(mm_put(p, ","), b->tone);
    p = mm_int(mm_put(p, ","), b->ref);
  }
  return p;
}

static void ports(int keep) {
  static const uint32_t base[3] = {PA, PB, PC};
  char t[128], *p;
  for (int k = 0; k < 3; k++) {
    p = mm_put(t, "mp port ");
    *p++ = (char)('a' + k);
    *p = 0;
    p = mm_hex(mm_put(p, " out="), PORT(base[k], P_OUT), 4);
    p = mm_hex(mm_put(p, " in="), PORT(base[k], P_IN), 4);
    p = mm_hex(mm_put(p, " dir="), PORT(base[k], P_DIR), 4);
    p = mm_hex(mm_put(p, " die="), PORT(base[k], P_DIE), 4);
    p = mm_hex(mm_put(p, " pu="), PORT(base[k], P_PU), 4);
    p = mm_hex(mm_put(p, " pd="), PORT(base[k], P_PD), 4);
    out(t, keep);
  }
  p = mm_hex(mm_put(t, "mp usb con0="), USB_CON0, 8);
  p = mm_hex(mm_put(p, " con1="), USB_CON1, 8);
  p = mm_hex(mm_put(p, " adc="), ADC_CON, 8);
  out(t, keep);
}

/* every pin once, 64 ms each way: where its level sits */
static void scan(int keep) {
  char t[128], *p;
  burst_t b;
  uint32_t n = fs * 64u / 1000u;
  for (uint32_t k = 0; k < NPINS; k++) {
    for (int rel = 0; rel < 2; rel++) {
      if (!read_pin(&PINS[k], rel, n, &b)) continue;
      p = mm_put(mm_put(t, "mp scan "), PINS[k].name);
      p = mm_put(p, rel ? " released" : is_input(&PINS[k]) ? " input" : " driven");
      p = put_burst(p, &b, 1);
      out(t, keep);
      A->poll();
    }
  }
}

/* ---- the chip's mic bits over its bus (micadc.h's rule) ---- */
static void bus_pin(uint32_t port, uint32_t pin, int level) {
  uint32_t m = 1u << pin;
  if (level) PORT(port, P_OUT) |= m;
  else PORT(port, P_OUT) &= ~m;
  PORT(port, P_DIR) &= ~m;
}

static void bus_write(uint32_t reg, uint32_t v) {
  uint32_t word = (reg & 0x7Fu) << 16 | (v & 0xFFFFu);
  bus_pin(PC, BUS_CS, 0);
  A->delay_us(3);
  for (int i = 23; i >= 0; i--) {
    bus_pin(PA, BUS_CLK, 0);
    bus_pin(PC, BUS_DATA, (word >> i) & 1u);
    A->delay_us(3);
    bus_pin(PA, BUS_CLK, 1);
    A->delay_us(3);
  }
  bus_pin(PC, BUS_CS, 1);
  A->delay_us(3);
  bus_pin(PA, BUS_CLK, 0);
  bus_pin(PC, BUS_DATA, 0);
}

/* the mic bits on or off. -> 1 done (read back), 0 already so, -1 not in receive with the
 * amplifier idle, or no read-back */
static int mic_bits(int on) {
  uint32_t now = A->fd_read(0x30), want = on ? now | MIC_BITS : now & ~MIC_BITS;
  if ((now & ~MIC_BITS) != STATE_RX || (A->fd_read(0x36) & 0x0080u)) return -1;
  if (want == now) return 0;
  bus_write(0x30, want);
  return A->fd_read(0x30) == want ? 1 : -1;
}

/* ---- the cue: AG7EW in Morse at pa 1 where the image listens (pa 0 is not heard by the
 * bench's Pluto: the 12-07 power sweep; 1 to 32 all came in at about -68 dBFS, far under the
 * radio's low power) ---- */
static const char CALL[] = "AG7EW";
static uint32_t morse(char c) {         /* elements, first in bit 0; bit 8 + count in 4..7 */
  switch (c) {                          /* 1 = dah */
    case 'A': return 2u << 4 | 0x2u;    /* .- */
    case 'G': return 3u << 4 | 0x3u;    /* --. */
    case '7': return 5u << 4 | 0x03u;   /* --... */
    case 'E': return 1u << 4 | 0x0u;    /* . */
    case 'W': return 3u << 4 | 0x6u;    /* .-- */
    default: return 0;
  }
}

static void wait_ms(uint32_t ms) {
  uint32_t t0 = A->ms();
  while (A->ms() - t0 < ms) A->delay_us(1000);
}

static int cue(void) {
  int on;
  A->tune(HZ, 1);
  A->fd_write(0x71, MCW_WORD);
  A->fd_write(0x70, 0);
  on = A->tx_on(8000, CUE_PA);
  if (on) return on;
  wait_ms(200);
  for (const char *c = CALL; *c; c++) {
    uint32_t m = morse(*c), n = (m >> 4) & 15u;
    for (uint32_t e = 0; e < n; e++) {
      A->fd_write(0x70, MCW_ON);
      wait_ms(((m >> e) & 1u ? 3u : 1u) * MCW_UNIT_MS);
      A->fd_write(0x70, 0);
      wait_ms(MCW_UNIT_MS);
    }
    wait_ms(2u * MCW_UNIT_MS);
  }
  A->tx_off();
  A->fd_write(0x71, 0);
  A->tune(HZ, 1);
  return 0;
}

/* ---- keys and screen ---- */
static void show(const char *a, const char *b) {
  const char *l[4] = {"MIC PROBE", a, b, ""};
  A->lines(l, 3);
}

/* MENU pressed and let go. -> 1, 0 at the time out or the cable's stop */
static int menu(void) {
  uint32_t t0 = A->ms();
  int down = 0;
  while (A->ms() - t0 < WAIT_MS) {
    uint32_t k = A->keys() & 0xFFu;
    if (k == MM_KEY_MENU) down = 1;
    else if (down && k == MM_KEY_NONE) return 1;
    if (A->poll()) return 0;
    A->delay_us(20000);
  }
  return 0;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[200], *p;
  burst_t b[NPINS];
  uint32_t n, t0, windows = 0;
  int keep = MP_CABLE_OUT, rc, mic;

  A = api;
  buf = (uint16_t *)ram;
  buf_cap = 4096u;
  txt = (char *)ram + buf_cap * 2u;
  txt_cap = ram_len > buf_cap * 2u + 1024u ? ram_len - buf_cap * 2u - 512u : 0;
  txt_n = 0;

  adc_rate();
  p = mm_int(mm_put(t, "mp start fs="), (int32_t)fs);
  p = mm_int(mm_put(p, " tone="), TONE_HZ);
  p = mm_int(mm_put(p, " ref="), REF_HZ);
  p = mm_int(mm_put(p, " rec="), REC_MS);
  p = mm_int(mm_put(p, " cable_out="), MP_CABLE_OUT);
  p = mm_hex(mm_put(p, " r30="), api->fd_read(0x30), 4);
  p = mm_hex(mm_put(p, " r7d="), api->fd_read(0x7D), 4);
  p = mm_int(mm_put(p, " bat="), (int32_t)(api->level >= 4 ? api->batt() : 0));
  api->say(t);
  ports(0);
  scan(0);
  if (!fs) return -2;

  if (MP_CABLE_OUT) {
    show("PULL CABLE", "THEN MENU");
    api->say("mp armed: pull the cable, then MENU");
    if (!menu()) return -3;
    show("LISTENING", "QUIET");
    ports(1);
    scan(1);
  } else {
    show("LISTENING", "CABLE IN");
  }

  rc = NO_CUE ? 1 : cue();
  p = mm_int(mm_put(t, "mp cue "), rc);
  out(t, keep);
  mic = MP_AF ? 0 : mic_bits(1);
  if (MP_AF) api->speaker(1);
  p = mm_int(mm_put(t, "mp mic bits "), mic);
  p = mm_hex(mm_put(p, " r30="), api->fd_read(0x30), 4);
  out(t, 1);

  n = fs * BURST_MS / 1000u;
  out(MP_AF ? "mr ms r64avg r64max | per pin: rms,tone (x100)" : "mr ms r64avg r64max | per pin: mean,rms,tone,ref (x100 but mean)", 1);
  p = mm_put(t, "mr pins");
  for (uint32_t k = 0; k < NPINS; k++) p = mm_put(mm_put(p, " "), PINS[k].name);
  out(t, 1);
  t0 = api->ms();
  while (api->ms() - t0 < REC_MS) {
    uint32_t r64s = 0, r64m = 0, ms = api->ms() - t0;
    for (uint32_t k = 0; k < NPINS; k++) {
      read_pin(&PINS[k], !PINS[k].port || is_input(&PINS[k]), n, &b[k]);   /* DP released: the jack's line */
      if (k % 2u == 1u) {
        uint32_t r = api->fd_read(0x64) & 0x7FFFu;
        r64s += r;
        if (r > r64m) r64m = r;
      }
    }
    p = mm_int(mm_put(t, "mr "), (int32_t)ms);
    p = mm_hex(mm_put(p, " "), r64s / (NPINS / 2u), 4);
    p = mm_hex(mm_put(p, " "), r64m, 4);
    *p++ = ' ';
    *p++ = '|';
    *p = 0;
    for (uint32_t k = 0; k < NPINS; k++) p = put_burst(p, &b[k], 0);
    out(t, 1);
    windows++;
    if (api->poll()) break;
  }
  if (MP_AF) api->speaker(0);
  mic = MP_AF ? 0 : mic_bits(0);
  p = mm_int(mm_put(t, "mp end windows="), (int32_t)windows);
  p = mm_int(mm_put(p, " mic_off="), mic);
  p = mm_hex(mm_put(p, " r30="), api->fd_read(0x30), 4);
  p = mm_int(mm_put(p, " lost="), (int32_t)lost);
  p = mm_int(mm_put(p, " kept="), (int32_t)txt_n);
  out(t, 1);

  if (MP_CABLE_OUT) {
    show("PLUG CABLE", "THEN MENU");
    if (!menu()) return -4;
    show("SENDING", "");
  }
  flush();
  api->say("mp done");
  return (int)windows;
}
