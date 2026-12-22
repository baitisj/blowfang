/* pig16rx: PigAlarm's 16-FSK receiver (modem/pigfsk.py, docs/pigfsk.md) on the K6, as a RAM or
   SPI library module (Jeff 2026-12-15: "pigalarm ready to roll", no base flash).

   It tunes to PIG_HZ (145.750 MHz: the cross-band repeater's output) with the wide filter, takes
   the FM receiver's audio through PA11 (pa11adc.h, as chirpcap does), and runs pig16rx_core.h on
   every sample until EXIT or MENU. A packet that decodes (CRC good) goes on the screen (its 30 bytes as
   text, the time since the start and the Es/N0), lights the green LED, and is said on the serial
   line:
     pig16 start hz=145750000 n=160 sel=1 bw=12.5
     pig16 fs=7964 g=3                      (the measured sample rate and the input's shift)
     pig16 ok t=123 snr=12 tries=3 pay=AG7EW PIG slow   0001 TEST
     pig16 bad t=130 tries=4                (a sync that did not decode: a weak or false start)
     pig16 end ok=2 tries=5
   The sample rate is measured again every PIG_CAL samples (about 4 s) against the 100 us ticks
   and the tones follow it; a block with a decode in it is not used. A decode (and its screen and
   serial line) stops the sampling for tens of ms: that time goes into the receiver as silence,
   so the symbols after it keep their places in time (a failed decode in the middle of a packet
   costs part of a symbol, not the packet).

   -D PIG_N=160 (quick, default: Jeff's final cut 2026-12-17), 640 (slow), 320 (fast) or 1280 (slower): the sender's profile.
   -D PIG_HZ=145750000.  -D PIG_CFG=1: the frequency is the owner's instead, from the pigcfg_t block
   in the module's image (c/common/pigcfg.h: the installer writes it; unset, PIG_HZ's default), and
   the start line ends " cfg=1" when the owner's was taken, " cfg=0" for the default. pig16alrx is
   built with it.  -D RUN_S=0: listen until EXIT (a number: seconds, for the bench).
   -D RX_WIDE=1: the 25 kHz IF filter (default 0: 12.5 kHz). The narrow filter decoded every packet
   the wide one did and more (bench 2026-12-17: quick profile on 70 cm 24/24 to gain -48 narrow,
   2/30 wide from -45; on 145.750 6/6 to -39 narrow, 0/6 at -39 wide; slow the same either way),
   and passed the repeater's relayed deviation (3.5 kHz peak) cleanly.
   -D PIG_TIM=1: TIM6 (tim6.h) times every sample, and each rate block (the first two at 2) says
       pig16 dt mean=67 min=67 max=485 long=212 cps=500010
   (the pause before a sample in TIM6 counts, 2 us; long: samples after a pause of over W counts,
   about three samples' time; the timer's counts a second against the 100 us ticks). PIG_TIM=2: and the
   tones' phases and the quarter symbols follow the timer (pr_push_t), so the windows' own work,
   a decode and a serial line cost their time's signal but not the phase.
   -D PIG_ALARM_SLOT=n: on each good packet, run the alarm module kept in library slot n (named
   PIGALARM, installed unpacked) inside this module's own RAM, handing it the packet (pig16hook.h),
   then listen again; the radio's set-up is put back around it, as at the end:
     pig16 alarm slot=25 copies=2 ret=0     (its return; below 0 a pig16hook.h PH_* code: not run,
                                            and then the receiver never stopped listening)
   An alarm that returns above 0 stops the receiver with that return. pig16hook.h version 2
   (2026-12-18, PigAlarm's asks): the alarm is also called with no packet every PIG_ALARM_TICK_S
   (60) seconds while nothing is being decoded, for its heartbeat watch ("pig16 tick slot=25
   ret=N" only when it doesn't return 0); its PH_KEEP bytes are kept here between calls; and
   when it sets PH_KEEP_SCREEN this draws nothing until the next packet. A good packet is held
   until its over's next copy decodes or PIG_ALARM_COPY_MS passes, and the alarm is called once
   for both (ph_t copies; nothing is heard while it rings, so the second copy used to be lost).
   Nothing is transmitted. Returns the packets decoded, or -8 (scratch too small).
   SPDX-License-Identifier: MIT */
#define K6_MODULE_LEVEL 4
#ifndef K6_MODULE_OPT
#define K6_MODULE_OPT s
#endif
#include "../k6_mod.h"
#include "k6ui.h"
#include "micadc.h"
#include "pa11adc.h"
#include "pig16rx_core.h"
#include "tim6.h"
#ifdef PIG_ALARM_SLOT
#include "pig16hook.h"
#ifndef PIG_ALARM_TICK_S
#define PIG_ALARM_TICK_S 60u    /* the alarm's tick (PH_WHY_TICK) at most this often; 0: none */
#endif
#ifndef PIG_ALARM_COPY_MS               /* a packet waits this long for its copy (one packet and */
#define PIG_ALARM_COPY_MS (240u * PIG_N / 8u + 500u)   /* half a second: 5.3 s); 0: no wait */
#endif
#endif
#ifndef K6_NAME
#define K6_NAME "PIG 16FSK"
#endif
K6_MODULE_NAME(K6_NAME);

#ifndef PIG_CFG
#define PIG_CFG 0
#endif
#if PIG_CFG
#ifndef PIG_HZ0
#define PIG_HZ0 145750000u
#endif
#define PIG_HZ (pig_cfg.down_hz)                /* the owner's (the module's signature covers it) */
#define PIGCFG_DOWN_HZ PIG_HZ0
#include "../../common/pigcfg.h"
PIGCFG_BLOCK(pig_cfg);                          /* the owner's repeater output (Jeff 2026-12-22) */
#else
#ifndef PIG_HZ
#define PIG_HZ 145750000u
#endif
#endif
#ifndef PIG_N
#define PIG_N 160u
#endif
#ifndef RX_WIDE
#define RX_WIDE 0u
#endif
#ifndef RUN_S
#define RUN_S 0u
#endif
#ifndef PIG_TIM
#define PIG_TIM 2           /* 0: no timer; 1: TIM6 times every sample ("pig16 dt" lines); 2: and the
                               tones follow it (pig16tim1, 12-17: 3 of 3 packets where 1 lost one) */
#endif
#ifndef PIG_DT_SAY
#define PIG_DT_SAY 1        /* the "pig16 dt" lines (the pauses between samples); 0: none, for room */
#endif
#define CPS0 500000u        /* TIM6's counts a second as set (tim6.h), until measured */
#define PIG_CAL 32768u      /* samples a rate measurement: about 4.1 s, inside the 16-bit ticks' 6.5 s */
#define PIG_FS0 7964u       /* chirpcap's rate on the radio (12-15), until the first measurement */
#define AMP (1u << 2)
#define SEL 1u
#define TARGET 1500u        /* the hiss's mean size after the shift, as chirpcap; then / 16 */
#define HOLD 3u
#define W 200u

static char *pput(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

/* the listening screen: the frequency on line 0, EXIT on line 5 (once at the start, and again
   after an alarm's screen) */
static __attribute__((noinline)) void pig_listen_screen(ui_t *u, const k6_api_t *api, char *line, const char *st) {
  ui_begin(u, api, K6_NAME, st);
  ui_mhz(pput(line, "LISTEN "), PIG_HZ);
  ui_text(u, 0, line);
  ui_text(u, 5, "EXIT: STOP");
}

int k6_main(const k6_api_t *api) {
  uint32_t moder = *(volatile uint32_t *)(PA11_GPIOA + PA11_MODER),
           odr = *(volatile uint32_t *)(PA11_GPIOA + PA11_ODR) & (1u << PA11_PIN),
           ospeed = *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR),
           amp = *(volatile uint32_t *)(MIC_GPIOB + PA11_ODR) & AMP, m_in = moder & ~(3u << (2 * PA11_PIN)),
           room = 0, n, g, acc, fs = PIG_FS0, t_cal, t0, led_ms = 0, lit = 0, owe;
  uint16_t r47 = api->fd_read(0x47), r48 = api->fd_read(0x48);
  uint8_t *scr = (uint8_t *)api->scratch(&room);
  pr_t *s = (pr_t *)(((uint32_t)scr + 3) & ~3u);
  pa11_t c;
  int32_t mean;
  int ret = 0, stall;
#ifdef PIG_ALARM_SLOT
  uint8_t hb[32], keep[PH_KEEP], fl;
  ph_hold_t held, pk;                           /* the packet held for its copy; the one handed over */
  int alarm = 0, rssi = 0;
  uint32_t good = 0, tries = 0, why = PH_WHY_PACKET, t_tick, i_k;
#endif
  int hold = 0;                                 /* the alarm's screen stays up (PH_KEEP_SCREEN) */
  ui_t u;
#if PIG_TIM
  tim6_t tim;
  uint32_t tprev, cnt_blk = 0, dt_min = 0xFFFFu, dt_max = 0, n_long = 0, cps = CPS0;
#endif
  /* the longest line: "pig16 ok t=4294967 snr=-128 tries=4294967295 pay=" and 30 bytes, 81 with
     its end. (64 here hard-froze the radio: a good packet after 100 s and 10 tries said 65.) */
  char line[96], *p;
  if (room < sizeof(pr_t) + 8) return -8;
  t0 = api->ms();
#ifdef PIG_ALARM_SLOT
  t_tick = t0;
  for (i_k = 0; i_k < PH_KEEP; i_k++) keep[i_k] = 0;
  held.copies = pk.copies = 0;
#endif
#ifdef PIG_ALARM_SLOT
listen:                                         /* (again after an alarm: pig16hook.h) */
#endif
  n = g = acc = owe = 0;
  mean = stall = 0;
  c.i1 = c.i2 = c.z1 = c.z2 = 0;
  api->tune(PIG_HZ, RX_WIDE);                   /* the filter too, whatever was tuned before */
  p = ui_dec(pput(line, "pig16 start hz="), PIG_HZ, 0);
  p = ui_dec(pput(p, " n="), PIG_N, 0);
  p = pput(p, " sel=1");
  pput(p, RX_WIDE ? " bw=25" : " bw=12.5");
  api->say(line);
  if (!hold) {
    pig_listen_screen(&u, api, line, "STARTING");
  }
  api->fd_write(0x47, (uint16_t)((r47 & ~0x0F00u) | (SEL << 8)));
  api->fd_write(0x48, (uint16_t)(r48 | 0x03F0u));
  *(volatile uint32_t *)(MIC_GPIOB + MIC_BRR) = AMP;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR) = ospeed | (3u << (2 * PA11_PIN));
  pr_init(s, PIG_N, fs);
#ifdef PIG_ALARM_SLOT
  s->good = good, s->tries = tries;              /* (after an alarm: the counts so far) */
#endif
#if PIG_TIM
  pr_set_cps(s, PIG_N, cps);
  tim6_free(&tim);
  tprev = tim6_now();
#endif
  t_cal = api->ticks();
  for (;;) {
    int32_t y, d, x;
    int r;
#if PIG_TIM
    uint32_t tdt;
#endif
    uint32_t tb = 0, z = owe != 0;
    if (z) {                                     /* the time a decode took: silence in its place, */
      owe--;                                     /* so the symbols after it keep their places */
      r = pr_push(s, 0);
      goto got;
    }
    y = (int32_t)pa11_sample(m_in, HOLD, W, &c) << 5;
#if PIG_TIM
    {
      uint32_t t = tim6_now(), dt = (t - tprev) & 0xFFFFu;
      tprev = t;
      if (n >= 1100u + 512u) {                   /* the pauses before samples, this block */
        cnt_blk += dt;
        if (PIG_DT_SAY) {
          if (dt < dt_min) dt_min = dt;
          if (dt > dt_max) dt_max = dt;
          if (dt > W) n_long++;                  /* (a sample is about 67 counts: 133 us) */
        }
      }
      tdt = dt;
    }
#endif
    n++;
    if (n < 3) mean = y;
    mean += (y - mean) >> 5;
    d = (y - mean) >> 5;
    if (n < 1100u) continue;                     /* the 1 uF coupling capacitor settles */
    if (n < 1100u + 512u) {                      /* the hiss's size sets the shift */
      acc += (uint32_t)(d < 0 ? -d : d);
      if (n == 1100u + 511u) {
        acc >>= 9;
        while (g < 8u && (acc << g) < TARGET) g++;
      }
      continue;
    }
    x = (d << g) >> 4;
    if (x > 2047) x = 2047;
    if (x < -2047) x = -2047;
#if PIG_TIM == 2
    r = pr_push_t(s, x, tdt);                    /* the timer keeps the phases: nothing owed */
#else
#if PIG_TIM
    (void)tdt;
#endif
    if (s->cand >= 0) tb = api->ticks() | 0x10000u;  /* a decode may follow: tens of ms */
    r = pr_push(s, x);
#endif
  got:
    if (r) {
      uint32_t t = pr_udiv(api->ms() - t0, 1000u);
      stall = 1;
      p = ui_dec(pput(line, r > 0 ? "pig16 ok t=" : "pig16 bad t="), t, 0);
      if (r > 0) {
        int i;
        p = ui_sdec(pput(p, " snr="), s->snr_q8 >> 8);
        p = ui_dec(pput(p, " tries="), s->tries, 0);
        p = pput(p, " pay=");
        for (i = 0; i < PR_PAYLOAD; i++) *p++ = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        *p = 0;
        api->say(line);
        if (hold) {                              /* the alarm's screen was up: ours again */
          hold = 0;
          if (api->level >= 18)                  /* its big lines off first (PigAlarm: else our
                                                    line 2 shows doubled and line 3 is hidden) */
            for (i = 4; i; i--) api->lcd_big(i, 0);
          pig_listen_screen(&u, api, line, "LISTENING");
        }
        /* the screen: the payload on two log lines, then the time and Es/N0 */
        for (i = 0; i < 21; i++) line[i] = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        line[21] = 0;
        ui_log(&u, line);
        for (i = 21; i < PR_PAYLOAD; i++) line[i - 21] = s->pay[i] >= 32 && s->pay[i] < 127 ? (char)s->pay[i] : '.';
        p = ui_mmss(pput(line + PR_PAYLOAD - 21, " "), t);
        ui_log(&u, line);
        ui_dec(pput(line, "PACKETS "), s->good, 0);
        ui_text(&u, 1, line);
        ui_now(&u);
        if (api->level >= 7) api->led(1);
        lit = 1;
        led_ms = api->ms();
        ret++;
#ifdef PIG_ALARM_SLOT
        /* held for its copy, or handed over now (its copy, or a different packet after it) */
        if (ph_hold_add(&held, s->pay, s->snr_q8 >> 8, KM_RSSI_DBM(api->fd_read(0x67)), api->ms(),
                        PIG_ALARM_COPY_MS, &pk))
          alarm = 1;
#endif
      } else {
        p = ui_dec(pput(p, " tries="), s->tries, 0);
        api->say(line);
      }
      if (tb) owe = pr_udiv(((api->ticks() - tb) & 0xFFFFu) * fs, 10000u);  /* (100 us ticks) */
    }
#ifdef PIG_ALARM_SLOT
    if (alarm == 1) {                            /* a packet to hand over: can the slot run? */
      alarm = ph_check(api, PIG_ALARM_SLOT, room - (uint32_t)((uint8_t *)s - scr), hb);
      if (alarm <= 0) {                          /* nothing to run: say why, keep listening */
        p = ui_dec(pput(line, "pig16 alarm slot="), PIG_ALARM_SLOT, 0);
        ui_sdec(pput(p, " ret="), alarm);
        api->say(line);
        alarm = 0;
      }
    }
    if (alarm > 0) {                             /* the set-up goes back first, as at the end */
      why = PH_WHY_PACKET;
      break;
    }
#endif
    if (z) continue;
    if ((n & 255u) == 0) {
      /* EXIT or MENU ends it (PigAlarm's ask): 'X' | 0x15 and 'M' | 0x15 are both 0x5D, and no
         other key of ui_key's is (a few bytes less than two compares: pr_t must still fit) */
      if (u.on ? (ui_key(&u) | 0x15) == 0x5D : api->key_poll()) break;
      if (lit && api->ms() - led_ms > 5000u) {
        if (api->level >= 7) api->led(0);
        lit = 0;
      }
      if (RUN_S && api->ms() - t0 >= RUN_S * 1000u) break;
#ifdef PIG_ALARM_SLOT
      /* a held packet whose copy didn't come (never while a sync is being checked) */
      if (s->cand < 0 && ph_hold_due(&held, api->ms(), PIG_ALARM_COPY_MS, &pk)) alarm = 1;
      /* the alarm's tick: called with no packet now and then (its heartbeat watch), never while a
         sync is being checked or a packet is held; a slot it can't run stays quiet here */
      if (PIG_ALARM_TICK_S && !alarm && !held.copies && s->cand < 0 &&
          api->ms() - t_tick >= PIG_ALARM_TICK_S * 1000u) {
        t_tick = api->ms();
        alarm = ph_check(api, PIG_ALARM_SLOT, room - (uint32_t)((uint8_t *)s - scr), hb);
        if (alarm > 0) {
          why = PH_WHY_TICK;
          rssi = KM_RSSI_DBM(api->fd_read(0x67));
          break;
        }
        alarm = 0;
      }
#endif
    }
    if (((n - 1100u - 512u) & (PIG_CAL - 1u)) == 0) {  /* the rate again, from the 100 us ticks */
      uint32_t t = api->ticks(), dt = (t - t_cal) & 0xFFFFu;
      t_cal = t;
#if PIG_TIM
      if (n > 1100u + 512u && dt > 30000u) {     /* the timer's counts a second: cnt x 10000 / dt */
        uint32_t q = pr_udiv(cnt_blk, dt), c2 = q * 10000u + pr_udiv((cnt_blk - q * dt) * 10000u, dt);
        /* a block with a decode in it read 1.5% low (pig16tim1): kept only when clean and near */
        if (!stall && c2 > CPS0 - CPS0 / 200u && c2 < CPS0 + CPS0 / 200u) {
          cps = c2;
          pr_set_cps(s, PIG_N, cps);
        }
        if (PIG_DT_SAY && (PIG_TIM == 1 || n < 1100u + 512u + 3u * PIG_CAL)) {  /* (2: the first two) */
          p = ui_dec(pput(line, "pig16 dt mean="), pr_udiv(cnt_blk, PIG_CAL), 0);
          p = ui_dec(pput(p, " min="), dt_min, 0);
          p = ui_dec(pput(p, " max="), dt_max, 0);
          p = ui_dec(pput(p, " long="), n_long, 0);
          ui_dec(pput(p, " cps="), c2, 0);
          api->say(line);
        }
      }
      cnt_blk = n_long = dt_max = 0;
      dt_min = 0xFFFFu;
#endif
      if (!stall && n > 1100u + 512u && dt > 30000u) {
        fs = pr_udiv(PIG_CAL * 10000u, dt);
        pr_set_fs(s, PIG_N, fs);
        if (n < 1100u + 512u + 2u * PIG_CAL) {
          p = ui_dec(pput(line, "pig16 fs="), fs, 0);
          ui_dec(pput(p, " g="), g, 0);
          api->say(line);
          if (!hold) {
            ui_text(&u, 1, "LISTENING");
            ui_now(&u);
          }
        }
      }
      stall = 0;
    }
  }
  if (api->level >= 7) api->led(0);
#if PIG_TIM
  tim6_stop(&tim);
#endif
  api->fd_write(0x47, r47);
  api->fd_write(0x48, r48);
  *(volatile uint32_t *)(PA11_GPIOA + PA11_MODER) = moder;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_OSPEEDR) = ospeed;
  *(volatile uint32_t *)(PA11_GPIOA + PA11_BSRR) = odr ? 1u << PA11_PIN : 1u << (PA11_PIN + 16);
  if (amp) *(volatile uint32_t *)(MIC_GPIOB + MIC_BSRR) = AMP;
#ifdef PIG_ALARM_SLOT
  if (alarm > 0) {
    int r;
    good = s->good, tries = s->tries;            /* (pr_t is the alarm's now) */
    alarm = 0;
    r = ph_call(api, (uint8_t *)s, room - (uint32_t)((uint8_t *)s - scr), PIG_ALARM_SLOT, hb, why,
                why == PH_WHY_TICK ? 0 : pk.pay, why == PH_WHY_TICK ? 0 : pk.snr,
                why == PH_WHY_TICK ? rssi : pk.rssi_dbm, pk.copies, keep, &fl);
    hold = (fl & PH_KEEP_SCREEN) != 0;
    t_tick = api->ms();
    if (why != PH_WHY_TICK || r != 0) {         /* (a tick that went as it should says nothing) */
      p = ui_dec(pput(line, why == PH_WHY_TICK ? "pig16 tick slot=" : "pig16 alarm slot="), PIG_ALARM_SLOT, 0);
      if (why != PH_WHY_TICK) p = ui_dec(pput(p, " copies="), pk.copies, 0);
      ui_sdec(pput(p, " ret="), r);
      api->say(line);
    }
    if (r <= 0) goto listen;                     /* listen again, the counts kept */
    ret = r;
    pr_init(s, PIG_N, fs);
    s->good = good, s->tries = tries;
  }
#endif
  p = ui_dec(pput(line, "pig16 end ok="), s->good, 0);
  ui_dec(pput(p, " tries="), s->tries, 0);
  api->say(line);
  ui_end(&u, "STOPPED", 1);
  return ret;
}
