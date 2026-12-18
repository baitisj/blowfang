/* afsk_tx.h: PigAlarm's over as Bell 202 AFSK (1200 baud, 1200/2200 Hz) from the BK4829's tone
 * generator, with a 100 Hz CTCSS tone under it: for Jeff's cross-band repeater (input 440.850 MHz,
 * 100 Hz CTCSS; output 145.750 MHz), whose voice audio path drops the chip FSK of link.h (the K6
 * never found a sync through it, job pig2m-3) but passes AFSK (pigalarm docs/RADIO_RELAY.md,
 * "Stage 2"). The K6 hears it with blowfang's APRS receiver (c/k6/mod/aprsclk.c, FSK_PLAIN).
 *
 * A packet is an AX.25 UI frame, as APRS sends: to PIG, from AG7EW-<ssid>, no path, control 03,
 * PID F0, the data (PigAlarm's "PIG ALERT TEMP=..." line) as the information field, the FCS
 * (CRC-16/X.25). On the air: AFSK_FLAGS opening flags, the frame bit-stuffed, two closing flags,
 * NRZI (a 0 bit changes the tone), the bits least significant first.
 *
 * An over: the channel clear (link.h's half second), tx_on, the CTCSS tone on (REG_07, REG_51)
 * and AFSK_LEAD_MS of it alone (the repeater decodes it and keys its own transmitter), the packet
 * AFSK_COPIES times, then AG7EW in Morse on the tone generator, still under the CTCSS (so the
 * repeater carries the ID too), tx_off. The over's call sign is in every packet (the source
 * address) and in the Morse at its end (97.119).
 *
 * The tones: tone 1 (REG_71, the frequency word, f x 10.32444; REG_70 bit 15 and its gain in
 * bits 14:8), its word and gain written at every change of tone, so the phase runs on. The
 * repeater's audio path loses some of the highs (pig2m-8: packets pre-emphasised by the sender
 * read 11 of 12, flat ones 4 to 8), so the 2200 Hz tone goes out louder than the 1200 Hz one:
 * AFSK_GAIN_MARK and AFSK_GAIN_SPACE (afsk_gain_mark / afsk_gain_space at run time, for a sweep).
 * The transmitter compresses the tone generator hard: gains 0x06 to 0x40 all came out at 2.0 to
 * 4.0 kHz deviation, the space near 4 kHz whatever its gain (the Pluto's captures, pigafsk-7, -8),
 * plus 0.9 kHz of CTCSS. 0x18 / 0x24 gave 2.9 / 4.0 kHz, the space 2.7 dB up, the cleanest bit
 * clock of the ladder off the air, and through the repeater the K6 read it as often as any.
 * The 2200 Hz tone comes out some 4 dB over the 1200 Hz at one gain (the transmitter's own
 * pre-emphasis), and the compander (REG_31 bit 3) is already off (it reads 0, pigafsk-14), so
 * the squeeze is further on; the deviation can't be brought under about 4 kHz from here.
 * The bench measured a change's two writes at about 590 us of the 833 us bit (pigafsk-3, "w3=738":
 * 246 us left to wait). Tone 2 for the space would make a change one write, but the two
 * generators' phases run apart, so every change would jump the phase: blowfang's APRS decoder
 * read 1 of 4 such packets in the host model, against 4 of 4 for one generator (whose phase
 * runs on, or even restarts at 0, at each change).
 *
 * The bit clock: the module API has the timer's 100 us ticks and delay_us. A packet (about half
 * a second) is sent in one go: each bit waits by delay_us for what is left of its 833.3 us after
 * the register writes, timed against the ticks during the lead (afsk_time: the packet's own bits
 * run dry, the tone off, until the rate is right). What runs beside it waits that half second:
 * with AFSK_CLI (the default) the CPU's interrupts are held off for the packet too, so the
 * Bluetooth controller's interrupts (about 34 a second with the P4 linked, job pigafsk-1) can't
 * land inside bits and move their edges. The link's supervision timeout outlasts a packet
 * (0.7 s); the ticks and delay_us run off a timer, not an interrupt (the image itself runs with
 * interrupts off).
 *
 * The caller (pignus.c -D PIG_AFSK=1): afsk_tx_begin, then afsk_tx_step about every ms until it
 * gives 0, the result in x->r as link.h's (0 sent, -2 the channel stayed busy, -3 refused).
 * Needs link.h (link_t, link_arm, link_quiet, srx_off, the ID's letters) and a level 3 image.
 * SPDX-License-Identifier: MIT */
#ifndef PIG_AFSK_TX_H
#define PIG_AFSK_TX_H
#include "link.h"

#ifndef AFSK_GAIN_MARK
#define AFSK_GAIN_MARK 0x18u            /* REG_70 tone 1 gain (bits 14:8) for 1200 Hz */
#endif
#ifndef AFSK_GAIN_SPACE
#define AFSK_GAIN_SPACE 0x24u           /* and for 2200 Hz (pigafsk-11/12, below) */
#endif
#ifndef AFSK_FLAGS
#define AFSK_FLAGS 40                   /* opening flags: 267 ms (the K6 wants 8 or more) */
#endif
#ifndef AFSK_COPIES
#define AFSK_COPIES 3                   /* through the repeater the K6 read about half the copies */
#endif
#ifndef AFSK_LEAD_MS
#define AFSK_LEAD_MS 600u               /* CTCSS alone before the first packet */
#endif
#ifndef AFSK_GAP_MS
#define AFSK_GAP_MS 100u                /* between copies: the tone off, the carrier and CTCSS on */
#endif
#ifndef AFSK_SSID
#define AFSK_SSID 0
#endif
#ifndef AFSK_CTCSS_DHZ
#define AFSK_CTCSS_DHZ 1000u            /* the CTCSS tone, 0.1 Hz: 100.0 Hz (Jeff's repeater) */
#endif
#ifndef AFSK_CTCSS_51
#define AFSK_CTCSS_51 0x904Au           /* REG_51: CxCSS transmit on, CTCSS, its gain */
#endif
#ifndef AFSK_CLI
#define AFSK_CLI 1                      /* 1: interrupts held off while a packet goes out */
#endif
#if AFSK_CLI && !defined(NUS_HOST)
static inline uint32_t afsk_icfg(void) {
  uint32_t v;
  __asm__ volatile("%0 = icfg" : "=r"(v));
  return v;
}
static inline void afsk_icfg_set(uint32_t v) { __asm__ volatile("csync\n\ticfg = %0\n\tcsync" :: "r"(v) : "memory"); }
#define AFSK_HOLD(v) do { (v) = afsk_icfg(); __asm__ volatile("cli" ::: "memory"); } while (0)
#define AFSK_LET(v) afsk_icfg_set(v)
#else
#define AFSK_HOLD(v) ((v) = 0)
#define AFSK_LET(v) ((void)(v))
#endif
#define AFSK_W_MARK 12389u              /* 1200 Hz x 10.32444 */
#define AFSK_W_SPACE 22714u             /* 2200 Hz */
#define AFSK_REG07 ((AFSK_CTCSS_DHZ * 206488u + 50000u) / 100000u)   /* 100.0 Hz: 2065 */
#define AFSK_INFO_MAX 48
#define AFSK_FRAME_MAX (16 + AFSK_INFO_MAX + 2)
/* the line bits: flags, the frame with a stuffed bit at most every 5, two flags */
#define AFSK_BITS_MAX (AFSK_FLAGS * 8 + AFSK_FRAME_MAX * 8 + AFSK_FRAME_MAX * 8 / 5 + 16 + 8)

static uint16_t afsk_gain_mark = AFSK_GAIN_MARK, afsk_gain_space = AFSK_GAIN_SPACE;
static int afsk_ssid = AFSK_SSID;
static int afsk_dest_ssid;            /* PIG-<n>: the caller's sequence & 15, so a receiver drops repeats */

enum { AT_IDLE, AT_CLEAR, AT_LEAD, AT_PKT, AT_GAP, AT_ID_LEAD, AT_ID };

typedef struct {
  uint8_t tone[(AFSK_BITS_MAX + 7) / 8]; /* bit i: 1 = 2200 Hz (space) for line bit i */
  int nbits;
  uint32_t t0, t, clear, pa, dur;
  int st, copy, letter, left, on, r;
  uint16_t r51, r07;                    /* put back at the over's end */
  int32_t wait_chg, wait_same;          /* delay_us in thirds of a us: a bit with the tone changed, without */
  uint16_t tick_step, pkt_ms;           /* the ticks' smallest step seen; the last packet's ms */
  int16_t trim;                         /* thirds of a us a bit the dry runs took off (afsk_time) */
  uint8_t raw;                          /* 1: the bits on the image's timer 2 itself (AFSK_RAW) */
  uint16_t bat_idle, bat_tx;
} afsk_tx_t;

/* CRC-16/X.25 (the AX.25 FCS) */
static inline uint16_t afsk_fcs(const uint8_t *b, int n) {
  uint16_t c = 0xFFFFu;
  while (n--) {
    c ^= *b++;
    for (int k = 0; k < 8; k++) c = (uint16_t)(c & 1u ? (c >> 1) ^ 0x8408u : c >> 1);
  }
  return (uint16_t)~c;
}

/* an AX.25 address: six characters shifted left, then the SSID byte */
static inline uint8_t *afsk_addr(uint8_t *p, const char *call, int ssid, int last) {
  int i = 0;
  for (; i < 6 && call[i]; i++) *p++ = (uint8_t)(call[i] << 1);
  for (; i < 6; i++) *p++ = (uint8_t)(' ' << 1);
  *p++ = (uint8_t)(0x60u | ((unsigned)ssid & 15u) << 1 | (last ? 1u : 0u));
  return p;
}

/* the UI frame with its FCS into f: its length */
static inline int afsk_frame(uint8_t *f, const uint8_t *data, int n, int ssid) {
  uint8_t *p = afsk_addr(f, "PIG", afsk_dest_ssid, 0);
  p = afsk_addr(p, "AG7EW", ssid, 1);
  *p++ = 0x03;
  *p++ = 0xF0;
  if (n > AFSK_INFO_MAX) n = AFSK_INFO_MAX;
  for (int i = 0; i < n; i++) *p++ = data[i];
  uint16_t c = afsk_fcs(f, (int)(p - f));
  *p++ = (uint8_t)c;
  *p++ = (uint8_t)(c >> 8);
  return (int)(p - f);
}

/* the line: NRZI tones for flags, the stuffed frame, flags. Starts on the mark. */
typedef struct {
  afsk_tx_t *x;
  int sp, ones;
} afsk_line_t;

static inline void afsk_put(afsk_line_t *l, int bit) {
  afsk_tx_t *x = l->x;
  if (!bit) l->sp ^= 1;                 /* NRZI: a 0 changes the tone */
  if (x->nbits < AFSK_BITS_MAX) {
    if (l->sp) x->tone[x->nbits >> 3] |= (uint8_t)(1u << (x->nbits & 7));
    else x->tone[x->nbits >> 3] &= (uint8_t)~(1u << (x->nbits & 7));
    x->nbits++;
  }
}

static inline void afsk_flag(afsk_line_t *l) {
  for (int k = 0; k < 8; k++) afsk_put(l, (0x7E >> k) & 1);
  l->ones = 0;
}

static inline void afsk_line(afsk_tx_t *x, const uint8_t *data, int n, int ssid) {
  uint8_t f[AFSK_FRAME_MAX];
  afsk_line_t l = {x, 0, 0};
  int len = afsk_frame(f, data, n, ssid);
  x->nbits = 0;
  for (int i = 0; i < AFSK_FLAGS; i++) afsk_flag(&l);
  for (int i = 0; i < len; i++)
    for (int k = 0; k < 8; k++) {
      int b = (f[i] >> k) & 1;
      afsk_put(&l, b);
      if (b && ++l.ones == 5) afsk_put(&l, 0), l.ones = 0;   /* a stuffed 0 after five 1s */
      else if (!b) l.ones = 0;
    }
  afsk_flag(&l);
  afsk_flag(&l);
}

static inline void afsk_tx_begin(const mm_api_t *api, afsk_tx_t *x, const uint8_t *data, int n, uint32_t pa) {
  afsk_line(x, data, n, afsk_ssid);
  x->t0 = x->t = x->clear = api->ms();
  x->pa = pa;
  x->st = AT_CLEAR;
  x->copy = 0;
  x->r = 0;
  x->bat_idle = x->bat_tx = 0;
}

#ifndef AFSK_CAL_N
#define AFSK_CAL_N 120
#endif
#ifndef AFSK_STEER
#define AFSK_STEER 12                   /* bits between looks at the ticks in a packet; 0: none */
#endif
/* a packet's bits from the line: the tone's word and gain written at each change, then a
   delay_us for what is left of the bit (the thirds of a us carried on). dry: the same writes
   with the tone off (REG_70 0), for afsk_time */
/* The image's timer 2 (radios/uv5rmini/system/tick.c: the 24 MHz crystal / 512, 46,875 Hz, 16
   bits), read straight: a bit is 46875 / 1200 = 39.0625 of its counts, 625 sixteenths, so each
   bit's edge is due at a count from the packet's start, within a count (21 us), and nothing
   drifts. delay_us can't do that: it is counted in those 21 us steps from wherever the timer
   stands, and keyed it polls the image (the cable, the keys), which every 100 ms or so took
   some 0.4 ms (pigafsk-9 and -10: the Pluto's capture read back bit by bit, a bit gained or
   lost about every 120). The timer is only read. AFSK_RAW 0, or a timer the image found
   stopped (the ticks then step by 10), times the bits by delay_us as calibrated below. */
#ifndef AFSK_RAW
#define AFSK_RAW 1
#endif
#ifdef NUS_HOST
uint16_t afsk_host_t2(void);
#define AFSK_T2() afsk_host_t2()
#else
#define AFSK_T2() ((uint16_t)*(volatile uint32_t *)0x1E0604u)
#endif
#define AFSK_T2_BIT16 625u              /* sixteenths of a count a bit */

static inline void afsk_bits(const mm_api_t *api, afsk_tx_t *x, int n, int dry) {
  uint32_t acc = 0, d, k0;
  if (x->raw) {
    uint32_t el16 = 0, due16 = 0;
    uint16_t last = AFSK_T2(), now;
    int cur = -1;
    for (int i = 0; i < n; i++) {
      int s = (x->tone[i >> 3] >> (i & 7)) & 1;
      if (s != cur) {
        api->fd_write(0x71, s ? AFSK_W_SPACE : AFSK_W_MARK);
        api->fd_write(0x70, dry ? 0u : (uint16_t)(0x8000u | (uint32_t)(s ? afsk_gain_space : afsk_gain_mark) << 8));
        cur = s;
      }
      due16 += AFSK_T2_BIT16;
      do {
        now = AFSK_T2();
        el16 += (uint32_t)(uint16_t)(now - last) * 16u;
        last = now;
      } while (el16 < due16);
    }
    return;
  }
  k0 = api->ticks();
  int32_t adj = 0;                      /* thirds of a us a bit, from the ticks (AFSK_STEER) */
  int cur = -1;
  for (int i = 0; i < n; i++) {
    if (AFSK_STEER && x->tick_step == 1 && i && i % AFSK_STEER == 0) {
      /* the ticks against the bits so far: half the difference made up over the next block, so
         the packet can't drift off the grid (a tick is 100 us: no bit waits on one) */
      int32_t late3 = (int32_t)(3u * 100u * (api->ticks() - k0)) - i * 2500;
      adj = -late3 / (2 * AFSK_STEER);
    }
    int s = (x->tone[i >> 3] >> (i & 7)) & 1;
    int chg = s != cur;
    if (chg) {
      api->fd_write(0x71, s ? AFSK_W_SPACE : AFSK_W_MARK);
      api->fd_write(0x70, dry ? 0u : (uint16_t)(0x8000u | (uint32_t)(s ? afsk_gain_space : afsk_gain_mark) << 8));
      cur = s;
    }
    {
      int32_t w = (chg ? x->wait_chg : x->wait_same) + adj;
      acc += (uint32_t)(w > 0 ? w : 0);
    }
    d = acc / 3u;
    acc -= d * 3u;
    api->delay_us(d);
  }
}

/* what a bit waits by delay_us after its writes (or none) to fill 833.3 us. First the writes'
   and delay_us's own time, the tone off, over AFSK_CAL_N bits each way; then the packet's own
   first AFSK_TRIM_N bits run dry twice, each run's error taken off every bit, since the loop
   around the writes costs time too: with the first step alone the bits came out 0.44 % long
   (1194.7 baud: the Mini's own ms, 529 for 632 bits, and the Pluto's capture, read back bit by
   bit in pigafsk-9, an extra bit every 120 or so), and no receiver read a packet. All timed by
   the ticks when they are seen to step by one (the 100 us the API says), else by the ms clock;
   x->tick_step says what the ticks did, x->trim what the dry runs took off. All of it runs
   inside the lead, the CTCSS on (about 0.5 s). */

#ifndef AFSK_TRIM_N
#define AFSK_TRIM_N 160
#endif
static inline uint32_t afsk_us(const mm_api_t *api, const afsk_tx_t *x, uint32_t ms0, uint32_t k0) {
  return x->tick_step == 1 ? (api->ticks() - k0) * 100u : (api->ms() - ms0) * 1000u;
}

static inline void afsk_time(const mm_api_t *api, afsk_tx_t *x) {
  enum { N = AFSK_CAL_N, D = 700 };
  uint32_t ic, t, chg, same, k0, k1;
  int n = x->nbits < AFSK_TRIM_N ? x->nbits : AFSK_TRIM_N;
  AFSK_HOLD(ic);                        /* (timed as the packets run: interrupts held off) */
  x->tick_step = 0xFFFF;
  for (k0 = api->ticks(), t = 0; t < 200; t++) {
    api->delay_us(10);
    k1 = api->ticks();
    if (k1 != k0 && k1 - k0 < x->tick_step) x->tick_step = (uint16_t)(k1 - k0);
    k0 = k1;
  }
  x->trim = 0;
  x->wait_chg = x->wait_same = 0;
  x->raw = (uint8_t)(AFSK_RAW && x->tick_step == 1);
  if (x->raw) {                                  /* timed by the timer itself: nothing to learn */
    AFSK_LET(ic);
    return;
  }
  t = api->ms(), k0 = api->ticks();
  for (int i = 0; i < N; i++) {                  /* the writes of a change of tone, the tone off */
    api->fd_write(0x71, AFSK_W_MARK);
    api->fd_write(0x70, 0);
    api->delay_us(D);
  }
  chg = afsk_us(api, x, t, k0);
  t = api->ms(), k0 = api->ticks();
  for (int i = 0; i < N; i++) api->delay_us(D);
  same = afsk_us(api, x, t, k0);
  /* in thirds of a us: a bit is 2500 of them exactly */
  x->wait_chg = 3 * D + (int32_t)(N * 2500u - 3u * chg) / N;
  x->wait_same = 3 * D + (int32_t)(N * 2500u - 3u * same) / N;
  for (int r = 0; r < 2 && n > 0; r++) {
    int32_t e;
    t = api->ms(), k0 = api->ticks();
    afsk_bits(api, x, n, 1);
    e = ((int32_t)(3u * afsk_us(api, x, t, k0)) - n * 2500) / n;   /* thirds of a us a bit too long */
    x->wait_chg -= e;
    x->wait_same -= e;
    x->trim = (int16_t)(x->trim + e);
  }
  AFSK_LET(ic);
  if (x->wait_chg < 0) x->wait_chg = 0;
  if (x->wait_same < 0) x->wait_same = 0;
}

/* one packet, waited out (about half a second) */
static inline void afsk_play(const mm_api_t *api, afsk_tx_t *x) {
  uint32_t ic;
  AFSK_HOLD(ic);
  afsk_bits(api, x, x->nbits, 0);
  api->fd_write(0x70, 0);
  AFSK_LET(ic);
}

static inline void afsk_quiet(const mm_api_t *api, afsk_tx_t *x) {
  api->fd_write(0x70, 0);
  api->fd_write(0x71, 0);
  api->fd_write(0x51, x->r51);
  api->fd_write(0x07, x->r07);
}

static inline void afsk_tx_end(const mm_api_t *api, link_t *l, afsk_tx_t *x, int r) {
  if (x->st > AT_CLEAR) {
    afsk_quiet(api, x);
    link_quiet(api);
    api->tx_off();
    l->n_tx++;
    link_arm(api, l);
  }
  x->st = AT_IDLE;
  x->r = r;
}

static inline void afsk_id_element(const mm_api_t *api, afsk_tx_t *x) {
  x->left--;
  api->fd_write(0x70, LINK_MCW_ON);
  x->on = 1;
  x->dur = ((link_id_code(x->letter) >> x->left) & 1 ? 3u : 1u) * LINK_MCW_UNIT_MS;
}

/* 1 while the over goes on; 0 when it is over, with how in x->r */
static inline int afsk_tx_step(const mm_api_t *api, link_t *l, afsk_tx_t *x) {
  uint32_t now = api->ms();
  switch (x->st) {
    case AT_CLEAR:                                    /* half a second of a quiet channel first */
      if (now - x->t < 10u) return 1;
      x->t = now;
      if (mm_rssi2(api) >= LINK_CLEAR_DBM2) x->clear = now;
      if (now - x->t0 > LINK_CLEAR_WAIT_MS) {
        afsk_tx_end(api, l, x, -2);
        return 0;
      }
      if (now - x->clear < LINK_CLEAR_MS) return 1;
      x->bat_idle = (uint16_t)batt_now(api);
      x->r51 = (uint16_t)api->fd_read(0x51);
      x->r07 = (uint16_t)api->fd_read(0x07);
      srx_off(api);
      if (api->tx_on(LINK_OVER_MS, x->pa) != 0) {
        link_arm(api, l);
        x->st = AT_IDLE;
        x->r = -3;
        return 0;
      }
      link_quiet(api);                                /* no modem, no tone */
      api->fd_write(0x07, (uint16_t)AFSK_REG07);     /* the CTCSS tone, then on */
      api->fd_write(0x51, AFSK_CTCSS_51);
      afsk_time(api, x);                              /* (about 70 ms, inside the lead) */
      x->t = now;
      x->st = AT_LEAD;
      return 1;
    case AT_LEAD:
      if (now - x->t < AFSK_LEAD_MS) return 1;
      x->bat_tx = (uint16_t)batt_now(api);
      x->st = AT_PKT;
      return 1;
    case AT_PKT:
      afsk_play(api, x);
      x->t = api->ms();
      x->pkt_ms = (uint16_t)(x->t - now);
      x->st = AT_GAP;
      return 1;
    case AT_GAP:
      if (now - x->t < AFSK_GAP_MS) return 1;
      if (++x->copy < AFSK_COPIES) {
        x->st = AT_PKT;
        return 1;
      }
      api->fd_write(0x71, LINK_MCW_WORD);
      x->t = now;
      x->st = AT_ID_LEAD;
      return 1;
    case AT_ID_LEAD:                                  /* AG7EW in Morse, the CTCSS still on */
      if (now - x->t < 200u) return 1;
      x->t = now;
      x->letter = 0;
      x->left = link_id_elements(0);
      afsk_id_element(api, x);
      x->st = AT_ID;
      return 1;
    case AT_ID:
      if (now - x->t < x->dur) return 1;
      x->t = now;
      if (x->on) {
        api->fd_write(0x70, 0);
        x->on = 0;
        x->dur = (x->left ? 1u : 3u) * LINK_MCW_UNIT_MS;
        return 1;
      }
      if (!x->left) {
        if (++x->letter == 5) {
          afsk_tx_end(api, l, x, 0);
          return 0;
        }
        x->left = link_id_elements(x->letter);
      }
      afsk_id_element(api, x);
      return 1;
    default:
      return 0;
  }
}
#endif
