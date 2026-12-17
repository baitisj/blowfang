/* afsoft: Bell 202 AFSK (1200 baud, AX.25: APRS, PigAlarm's PIG beats) decoded in software on the
   K6, as a RAM or SPI library module. The chip's own FSK receiver (afskrx.h in pigrx.c,
   aprsclk.c FSK_PLAIN) goes deaf once the carrier sits more than about 300 Hz off and gives no
   soft bits (docs/pigfsk.md, AFSK against 16-FSK, 2026-12-17). This one tunes to AFS_HZ (wide),
   takes the FM receiver's audio through PA11 (pa11adc.h, as pig16rx.c does) and runs
   afsoft_core.h on every sample until EXIT: tone correlators scaled to each tone's own range, a
   PLL, NRZI and HDLC, and a failed FCS tried again with its weakest bits flipped. A good frame
   goes on the screen (from>to, then its text), lights the green LED for 5 s and is said:
     afs start hz=145750000
     afs fs=7431 g=3                        (the measured sample rate and the input's shift)
     afs ok t=123 n=52 fix=0 q=180 r=-95    (seconds since the start, bytes with the FCS, line
                                            bits flipped to pass it, mean bit confidence 0..255,
                                            the RSSI in dBm at the frame's end)
     afs f AG7EW>PIG-1:PIG BEAT TEMP=1.00 U=F B=NA   (to 60 characters)
     afs k2 ok t=140 c=212 r=-101           (a PIGAFSK2 packet, modem/pigafsk2.py: its sync's
                                            agreement x 256; "afs k2 bad" a sync that did not
                                            decode)
     afs p AG7EW PIG AFSK2 TEST 00          (its 30 bytes)
     afs end ok=2 fixed=1 bad=3 flags=120 k2ok=1 k2bad=0
   The sample rate is measured again every AFS_CAL samples (about 4 s) against the 100 us ticks.

   -D AFS_HZ=145750000 (PigAlarm's cross-band repeater's output; 440850000 for the bench channel).
   -D RUN_S=0: listen until EXIT (a number: seconds, for the bench).
   -D AFS_BAUD=300: PIGAFSK2's slow gear (AX.25 stays at 1200).
   -D RX_WIDE=0: the 12.5 kHz IF filter (default 1: 25 kHz), about 3.5 dB lower FM threshold.
   -D AFS_HB=5: an "afs hb" line every 5 s (the bench: where a run stopped, if one does).
   Nothing is transmitted. Returns the frames decoded, or -8 (scratch too small).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#ifndef K6_MODULE_OPT
#define K6_MODULE_OPT s
#endif
#include "../k6_mod.h"
#include "k6ui.h"
#include "micadc.h"
#include "pa11adc.h"
#include "afsoft_core.h"
#ifndef K6_NAME
#define K6_NAME "AFSK SOFT"
#endif
K6_MODULE_NAME(K6_NAME);

#ifndef AFS_HZ
#define AFS_HZ 145750000u
#endif
#ifndef RX_WIDE
#define RX_WIDE 1u
#endif
#ifndef RUN_S
#define RUN_S 0u
#endif
#ifndef AFS_BAUD
#define AFS_BAUD 1200u      /* 300: PIGAFSK2's slow gear only */
#endif
#ifndef AFS_HB
#define AFS_HB 0u           /* seconds between "afs hb" lines; 0: none */
#endif
#define AFS_CAL 32768u      /* samples a rate measurement: about 4.4 s, inside the 16-bit ticks' 6.5 s */
#define AFS_FS0 7431u       /* pig16rx's rate on the radio (12-17), until the first measurement */
#define AMP (1u << 2)
#define SEL 1u
#define TARGET 1500u        /* the hiss's mean size after the shift, as pig16rx; then / 16 */
#define HOLD 3u
#define W 200u
#define SETTLE 1100u        /* samples while the 1 uF coupling capacitor settles */

static char *pput(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

/* an AX.25 address (6 shifted letters, SSID) as text */
static char *call(char *p, const uint8_t *a) {
  int i;
  uint32_t ssid = (a[6] >> 1) & 15u;
  for (i = 0; i < 6; i++) {
    char ch = (char)(a[i] >> 1);
    if (ch != ' ') *p++ = ch >= 32 && ch < 127 ? ch : '.';
  }
  if (ssid) *p++ = '-', p = ui_dec(p, ssid, 0);
  *p = 0;
  return p;
}

/* "FROM>TO:" and the text after the address field, control and PID, into p (at most lim bytes) */
static char *ax25(char *p, char *lim, const uint8_t *f, int n) {
  int i = 13;
  p = call(p, f + 7);
  *p++ = '>';
  p = call(p, f);
  *p++ = ':';
  while (i < n - 2 && !(f[i] & 1u)) i += 7;   /* the digipeaters' addresses */
  for (i += 3; i < n - 2 && p < lim; i++) *p++ = f[i] >= 32 && f[i] < 127 ? (char)f[i] : '.';
  *p = 0;
  return p;
}

int k6_main(const k6_api_t *api) {
  uint32_t moder = *(volatile uint32_t *)(PA11_GPIOA + PA11_MODER),
           odr = *(volatile uint32_t *)(PA11_GPIOA + PA11_ODR) & (1u << PA11_PIN),
           ospeed = *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR),
           amp = *(volatile uint32_t *)(MIC_GPIOB + PA11_ODR) & AMP, m_in = moder & ~(3u << (2 * PA11_PIN)),
           room = 0, n = 0, g = 0, acc = 0, fs = AFS_FS0, t_cal, t0, led_ms = 0, lit = 0, hb_ms;
  uint16_t r47 = api->fd_read(0x47), r48 = api->fd_read(0x48);
  afs_t *s = (afs_t *)(((uint32_t)api->scratch(&room) + 3) & ~3u);
  pa11_t c = {0, 0, 0, 0};
  int32_t mean = 0;
  int ret = 0, stall = 0;
  ui_t u;
  char line[72], *p;                            /* say keeps 60 characters; the screen 21 a line */
  if (room < sizeof(afs_t) + 8) return -8;
  api->tune(AFS_HZ, RX_WIDE);                   /* the filter too, whatever was tuned before */
  p = ui_dec(pput(line, "afs start hz="), AFS_HZ, 0);
  if (!RX_WIDE) pput(p, " bw=12.5");
  api->say(line);
  ui_begin(&u, api, K6_NAME, "STARTING");
  ui_mhz(pput(line, "LISTEN "), AFS_HZ);
  ui_text(&u, 0, line);
  ui_text(&u, 5, "EXIT: STOP");
  api->fd_write(0x47, (uint16_t)((r47 & ~0x0F00u) | (SEL << 8)));
  api->fd_write(0x48, (uint16_t)(r48 | 0x03F0u));
  *(volatile uint32_t *)(MIC_GPIOB + MIC_BRR) = AMP;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR) = ospeed | (3u << (2 * PA11_PIN));
  afs_init_baud(s, fs, AFS_BAUD);
  t_cal = api->ticks();
  t0 = api->ms();
  hb_ms = t0;
  for (;;) {
    int32_t y, d, x;
    uint32_t k2bad;
    int r;
    y = (int32_t)pa11_sample(m_in, HOLD, W, &c) << 5;
    n++;
    if (n < 3) mean = y;
    mean += (y - mean) >> 5;
    d = (y - mean) >> 5;
    if (n < SETTLE) continue;
    if (n < SETTLE + 512u) {                    /* the hiss's size sets the shift */
      acc += (uint32_t)(d < 0 ? -d : d);
      if (n == SETTLE + 511u) {
        acc >>= 9;
        while (g < 8u && (acc << g) < TARGET) g++;
      }
      continue;
    }
    x = (d << g) >> 4;
    if (x > 2047) x = 2047;
    if (x < -2047) x = -2047;
    k2bad = s->k2bad;
    r = afs_push(s, x);
    if (r == 2 || s->k2bad != k2bad) {             /* PIGAFSK2: a packet, or a sync that did not decode */
      uint32_t t = afs_udiv(api->ms() - t0, 1000u);
      int i;
      stall = 1;
      p = ui_dec(pput(line, r == 2 ? "afs k2 ok t=" : "afs k2 bad t="), t, 0);
      p = ui_dec(pput(p, " c="), (uint32_t)s->k2corr, 0);
      ui_sdec(pput(p, " r="), KM_RSSI_DBM(api->fd_read(0x67)));
      api->say(line);
      if (r == 2) {
        p = pput(line, "afs p ");
        for (i = 0; i < PV_PAYLOAD; i++) *p++ = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        *p = 0;
        api->say(line);
        for (i = 0; i < 21; i++) line[i] = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        line[21] = 0;
        ui_log(&u, line);
        for (i = 21; i < PV_PAYLOAD; i++) line[i - 21] = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        ui_mmss(pput(line + PV_PAYLOAD - 21, " "), t);
        ui_log(&u, line);
        ui_dec(pput(line, "PACKETS "), s->k2ok, 0);
        ui_text(&u, 1, line);
        ui_now(&u);
        if (api->level >= 7) api->led(1);
        lit = 1;
        led_ms = api->ms();
        ret++;
      }
    } else if (r == 1) {
      uint32_t t = afs_udiv(api->ms() - t0, 1000u);
      r = KM_RSSI_DBM(api->fd_read(0x67));
      stall = 1;
      p = ui_dec(pput(line, "afs ok t="), t, 0);
      p = ui_dec(pput(p, " n="), (uint32_t)s->len, 0);
      p = ui_dec(pput(p, " fix="), (uint32_t)s->fix, 0);
      p = ui_dec(pput(p, " q="), (uint32_t)s->qmean, 0);
      ui_sdec(pput(p, " r="), r);
      api->say(line);
      ax25(pput(line, "afs f "), line + 60, s->fr, s->len);
      api->say(line);
      /* the screen: from>to, then the text on two log lines and the time */
      p = ax25(line, line + 63, s->fr, s->len);
      for (p = line; *p && *p != ':'; p++) {
      }
      if (*p) *p++ = 0;
      line[21] = 0;
      ui_log(&u, line);
      {
        char t2[24], *q = t2;
        int i;
        for (i = 0; i < 21 && p[i]; i++) *q++ = p[i];
        *q = 0;
        ui_log(&u, t2);
        q = ui_mmss(pput(t2, "AT "), t);
        ui_sdec(pput(q, " DBM "), r);
        ui_log(&u, t2);
      }
      ui_dec(pput(line, "FRAMES "), s->ok, 0);
      ui_text(&u, 1, line);
      ui_now(&u);
      if (api->level >= 7) api->led(1);
      lit = 1;
      led_ms = api->ms();
      ret++;
    } else if (s->work > 1) {
      stall = 1;                                /* flips tried: this block's rate is not clean */
    }
    if ((n & 255u) == 0) {
      if (u.on ? ui_key(&u) == 'X' : api->key_poll()) break;
      if (lit && api->ms() - led_ms > 5000u) {
        if (api->level >= 7) api->led(0);
        lit = 0;
      }
      if (RUN_S && api->ms() - t0 >= RUN_S * 1000u) break;
      if (AFS_HB && api->ms() - hb_ms >= AFS_HB * 1000u) {
        hb_ms = api->ms();
        stall = 1;                              /* (the line's time is a pause in the audio) */
        p = ui_dec(pput(line, "afs hb t="), afs_udiv(hb_ms - t0, 1000u), 0);
        p = ui_dec(pput(p, " ok="), s->ok, 0);
        p = ui_dec(pput(p, " k2="), s->k2ok, 0);
        p = ui_dec(pput(p, "/"), s->k2bad, 0);
        p = ui_dec(pput(p, " fl="), s->flags, 0);
        ui_sdec(pput(p, " r="), KM_RSSI_DBM(api->fd_read(0x67)));
        api->say(line);
      }
    }
    if (((n - SETTLE - 512u) & (AFS_CAL - 1u)) == 0) {  /* the rate again, from the 100 us ticks */
      uint32_t t = api->ticks(), dt = (t - t_cal) & 0xFFFFu;
      t_cal = t;
      if (!stall && n > SETTLE + 512u && dt > 30000u) {
        fs = afs_udiv(AFS_CAL * 10000u, dt);
        afs_set_fs(s, fs);
        if (n < SETTLE + 512u + 2u * AFS_CAL) {
          p = ui_dec(pput(line, "afs fs="), fs, 0);
          ui_dec(pput(p, " g="), g, 0);
          api->say(line);
          ui_text(&u, 1, "LISTENING");
          ui_now(&u);
        }
      }
      stall = 0;
    }
  }
  if (api->level >= 7) api->led(0);
  api->fd_write(0x47, r47);
  api->fd_write(0x48, r48);
  *(volatile uint32_t *)(PA11_GPIOA + PA11_MODER) = moder;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR) = ospeed;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_BSRR) = odr ? 1u << PA11_PIN : 1u << (PA11_PIN + 16);
  if (amp) *(volatile uint32_t *)(MIC_GPIOB + MIC_BSRR) = AMP;
  p = ui_dec(pput(line, "afs end ok="), s->ok, 0);
  p = ui_dec(pput(p, " fixed="), s->fixed, 0);
  p = ui_dec(pput(p, " bad="), s->bad, 0);
  p = ui_dec(pput(p, " flags="), s->flags, 0);
  p = ui_dec(pput(p, " k2ok="), s->k2ok, 0);
  ui_dec(pput(p, " k2bad="), s->k2bad, 0);
  api->say(line);
  ui_end(&u, "STOPPED", 1);
  return ret;
}
