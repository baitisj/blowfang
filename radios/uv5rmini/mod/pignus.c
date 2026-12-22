/* pignus.c: the UV-5R Mini as PigAlarm's radio relay. The ESP32-P4 PigAlarm connects over BLE
 * Nordic UART Service (nusimg.c, on image 8's own controller: module level 5, api->bt) and
 * writes its alert lines (docs/BLE_PROTOCOL.md); the Mini sends each one on 440.850 MHz as a data
 * packet of blowfang's 70 cm link (mod/link.h, c/k6/mod/minilink.h: 64 bytes through the
 * BK4829's own FSK modem, PHY D, plain FSK, here at 1200 baud), where a K6 running pigrx.c hears it,
 * strobes its flashlight and wheeks.
 *
 * Very low power: an over goes out at PIG_PA, the image's power step, 0 by default: the
 * amplifier and the transmit switches off, only the chip's own leak (link.h, "a bench's
 * worth"). Raise it with -D PIG_PA=n (clamped by the image to the stock LOW power's bias) once
 * the K6 or the cross-band repeater is further away.
 *
 * Station ID (97.119): every over is link.h's: the channel clear for half a second first, a
 * lead, the packet twice, then AG7EW in Morse on the tone generator, all inside the image's
 * 10 s key-up. The Mini sends only when the P4 has an alert, so each transmission identifies at
 * its end and none runs near 10 minutes. The packet's data is the alert in plain ASCII and
 * carries the call sign too (minilink.h bytes 46..50): nothing is encoded to obscure it.
 *
 * What it relays: pigmsg.h. "ALERT ...", "FAULT ...", "CLEAR ...", "TEST ...", "BATT ..." lines go out as
 * "PIG ALERT TEMP=1.20 THRESH=2.00" and so on; anything else is answered "ERR NOT RELAYED" and
 * stays off the air. Lines that come in while an over is going wait in nusimg.c's queue (8) and
 * go out one over each, in order.
 *
 * The heartbeat (Jeff, 2026-12-15: "If the Mini doesn't hear the P4 for more than two minutes, the
 * PigAlarm should go off on the K6 with the condition, BT LINK LOST!"): the P4 writes
 * "HB TEMP=21.50 U=F" every minute while linked, which stays off the air and gets no answer. Any
 * line from the P4 restarts a PIG_WATCH_MS (2 minute) watchdog, which also runs from the module's
 * start. When it runs out, the Mini sends "PIG LOST BT" (with the last TEMP and U the P4 sent,
 * when it sent any), and again while the P4 stays silent: every R seconds, the alarm repeat the P4's
 * heartbeat last carried ("HB TEMP=21.50 U=F R=900", 30-1200 s, Jeff 2026-12-15: adjustable from
 * 30 s to 20 min), or PIG_LOST_EVERY_MS (15 minutes) until it has sent one.
 * The first line from the P4 after that sends "PIG LINK OK" once, ahead of that line's own over.
 *
 * The heartbeat on the air (Jeff, 2026-12-15: "a heartbeat go out to the K6 every five minutes"):
 * "PIG BEAT TEMP=21.50 U=F B=87" (the P4's last TEMP, U and B, the repeater battery's charge, when
 * it sent any; 2026-12-16) PIG_BEAT_FIRST_MS after
 * the start and then every PIG_BEAT_MS (5 minutes; 0: none), whether or not the P4 is linked. The
 * K6 (pigrx.c) pings when it has heard nothing of ours for 6 minutes and alarms at 12.
 *
 * Back to the P4 over NUS TX (notifications), one line each:
 *   TX q=01 PIG ALERT TEMP=1.20 THRESH=2.00     an over begins (q: the packet's sequence number)
 *   TX OK q=01                                  it went out
 *   TX ERR q=01 r=-2                            -2 the channel stayed busy 15 s, -3 the image
 *                                               refused to key (battery, band), -4 stopped
 *   RX D q=05 K6 SAYS HI                        a link packet heard on 440.850 (data as text)
 *   ERR NOT RELAYED                             a line that is not a PigAlarm alert
 * And on the cable: "pig start", "pig tx q=01 r=0", "pig rx D q=05 n=0a", "pig hb", "pig lost ms=120001",
 * "pig link ok", "pig beat", "pig saver ms=30000", "pig dark", "pig light", "pig end tx=.. rx=.. lost=.. beat=..".
 *
 * The screensaver (Jeff, 2026-12-19: "SAVER seems never to be invoked from PIGALARM"): the relay
 * owns the screen for as long as it runs, so the image's own idle clock never starts the SAVER
 * app. It reads the radio's SAVER setting once at the start (image 15: PREF_SAVER_10S, tens of
 * seconds; image 14: PREF_SAVER, minutes; older images PIG_SAVER_MS, 10 minutes) and after that
 * long with no key and no PTT puts the screen to sleep itself (mm_dark.h: backlight off, panel
 * asleep) while it goes on relaying. Any key or PTT lights it again, a key the keypad lock keeps
 * from the module too (image 15's MM_KEY_LOCKED), and the screen is drawn at once. ALWAYS ON (0)
 * never darkens it. Keys are read only between overs, so a press during an over wakes it when
 * the over ends.
 *
 * Build (inside blowfang/radios/uv5rmini, with this file, nusimg.c, bt_nus.h and pigmsg.h copied
 * to mod/; pigalarm's blowfang/install.sh does it):
 *   python3 tools/mini_mod.py build --level 5 mod/pignus.c
 * SPDX-License-Identifier: MIT */
#define BT_APP 1
/* The link at 1200 baud (Jeff, 2026-12-15: for margin): link.h's rate setting, measured on this
 * radio both ways against the Pluto (docs/uv5rmini-characteristics.md, 12-08). REG_70 gain 0x40
 * gives about 3 kHz of deviation at 1200 baud there (half the samples under 2.25 kHz, 95 % under
 * 2.96, 99 % of the power in 7.3 kHz): inside a 12.5 kHz channel, where the link's own 0x60 reads
 * 5.7 kHz. -D LINK_BAUD=2400 -D LINK_TXGAIN=0x00E0 gives back PR 1's link. */
#ifndef LINK_BAUD
#define LINK_BAUD 1200
#endif
#ifndef LINK_TXGAIN
#define LINK_TXGAIN 0x00C0u
#endif
#ifndef NUS_NAME
#define NUS_NAME "BLOWFANG PIG"         /* PigAlarm matches "Blowfang" (any case) or the NUS UUID */
#endif
#ifndef PIG_16FSK
#define PIG_16FSK 0
#endif
/* The owner's settings (Jeff 2026-12-22, for the PigAlarm release: "Move to settings first"): with
 * PIG_16FSK the call sign sent in Morse, the repeater's input (where the overs go, and where the
 * link listens) and its PL come from the pigcfg_t block in this module's image, which the
 * installer writes before it signs the module (c/common/pigcfg.h, modem/pigcfg.py). Unset, they
 * are AG7EW, 440.850 MHz and 100.0 Hz as before. The start says them: "pig cfg call=AG7EW
 * up=440850000 pl=1000 set=0". */
#if PIG_16FSK
#define PIGCFG_MORSE 1
#if defined(ML_CALL) && !defined(PIGCFG_CALL)
#define PIGCFG_CALL ML_CALL             /* tools/mini_mod.py build --callsign: the unset block's call */
#endif
#undef P16_CW_N                         /* (its table too: the Morse is made here, from the block) */
#undef P16_CW_WORDS
#if __has_include("pigcfg.h")
#include "pigcfg.h"                     /* PigAlarm's checkout */
#else
#include "../../../c/common/pigcfg.h"
#endif
PIGCFG_BLOCK(pig_cfg_rom);
static pigcfg_t pig_cfg = {"", PIGCFG_CALL, PIGCFG_UP_HZ, PIGCFG_DOWN_HZ, PIGCFG_PL_DHZ, 0};  /* (no magic: one block in the image) */
static uint32_t pig_cw[5], pig_cw_n;    /* the call in Morse units (pig16_tx.h's P16_CW) */
#define ML_HZ (pig_cfg.up_hz)
#define P16_PL_DHZ ((uint32_t)pig_cfg.pl_dhz)
#define P16_CW pig_cw
#define P16_CW_N pig_cw_n
#endif
#include "bt_nus.h"
#include "nusimg.c"
#include "link.h"
#if __has_include("pigmsg.h")
#include "pigmsg.h"                     /* PigAlarm's checkout and its host tests */
#else
#include "../../../c/common/pigmsg.h"     /* blowfang's own copy, shared with the K6 alarm */
#endif
#include "../../../c/common/prefs.h"     /* PREF_SAVER, PREF_SAVER_10S: the radio's SAVER setting */
#include "mm_dark.h"                    /* the backlight and the panel's sleep, as mod/saver.c */
#ifndef PIG_SAVER_MS
#define PIG_SAVER_MS 600000u            /* the screensaver on an image before 14 (no setting) */
#endif
/* -D PIG_AFSK=1: the overs as Bell 202 AFSK under a 100 Hz CTCSS tone (afsk_tx.h), for Jeff's
 * cross-band repeater to 145.750 MHz, whose audio path drops the chip FSK (pigalarm
 * docs/RADIO_RELAY.md, "Stage 2"); a K6 hears them with an APRS receiver, not pigrx's link.
 * -D PIG_AFSK_SWEEP=1 (bench): each over takes the next of the tone gains below, and says which
 * in its source SSID (AG7EW-1 to -4), so a K6's frame lines count what each one reads. */
#ifndef PIG_AFSK
#define PIG_AFSK 0
#endif
#ifndef PIG_AFSK_SWEEP
#define PIG_AFSK_SWEEP 0
#endif
/* -D PIG_16FSK=1: the overs as quick 16-FSK (pig16_tx.h, blowfang docs/pigfsk.md), the mode Jeff
 * chose as the final cut on 2026-12-17, under PL 100 Hz for the same repeater; a K6 hears them
 * with a 16-FSK receiver (blowfang c/k6/mod/pig16rx.c, pigalarm k6/pig16alarm.c). Each line goes
 * as its 30-byte short form (pigmsg.h pig_short): an alert PIG16_COPIES times in its over, a
 * BEAT once. The power step defaults to 1 there (pig16tx.c's: the repeater opened at 1, not 0). */
#ifndef PIG_16FSK
#define PIG_16FSK 0
#endif
#if PIG_16FSK && PIG_AFSK
#error "PIG_16FSK or PIG_AFSK, not both"
#endif
#ifndef PIG16_COPIES
#define PIG16_COPIES 2                  /* an alert's packet twice: 5.3 s more on air, margin on the hill */
#endif
#ifndef PIG16_BEAT_COPIES
#define PIG16_BEAT_COPIES 1             /* the 5-minute heartbeat once (the K6 waits 6 minutes for one) */
#endif
#if PIG_16FSK
#include "pig16_tx.h"
#define PIG_TX_T p16_tx_t
#define pig_tx_step p16_tx_step
#define pig_tx_end p16_tx_end
#elif PIG_AFSK
#include "afsk_tx.h"
#define PIG_TX_T afsk_tx_t
#define pig_tx_step afsk_tx_step
#define pig_tx_end afsk_tx_end
#else
#define PIG_TX_T link_tx_t
#define pig_tx_step link_tx_step
#define pig_tx_end link_tx_end
#endif

#if MM_NEED_LEVEL < 5
#error "pignus.c needs image 8's Bluetooth (level 5) and its transmitter: build it --level 5"
#endif

#ifndef PIG_PA
#define PIG_PA (PIG_16FSK ? 1u : 0u)                       /* the image's power step for an over: 0, the amplifier off */
#endif

/* Bench only: -D PIG_SELF=n has the module give itself n of the lines below (round again past four), as if the
 * P4 had written them, the first PIG_SELF_FIRST_MS after it starts and then one every
 * PIG_SELF_EVERY_MS behind the over before. It tests the transmitter end to end (a Pluto reading
 * the link at 1200 baud) with no Bluetooth central. 0, the default, builds none of it. */
#ifndef PIG_SELF
#define PIG_SELF 0
#endif
#ifndef PIG_SELF_FIRST_MS
#define PIG_SELF_FIRST_MS 5000u
#endif
#ifndef PIG_SELF_EVERY_MS
#define PIG_SELF_EVERY_MS 10000u
#endif

/* the heartbeat's watchdog (see above); the bench shortens it with -D */
#ifndef PIG_WATCH_MS
#define PIG_WATCH_MS 120000u
#endif
#ifndef PIG_LOST_EVERY_MS
#define PIG_LOST_EVERY_MS 900000u
#endif
#ifndef PIG_BEAT_MS
#define PIG_BEAT_MS 300000u             /* the heartbeat on the air: every 5 minutes; 0: none */
#endif
#ifndef PIG_BEAT_FIRST_MS
#define PIG_BEAT_FIRST_MS 15000u        /* the first one this long after the start */
#endif

static link_t pig_l;
static PIG_TX_T pig_x;
static int pig_busy, pig_kind_last;
static uint8_t pig_seq, pig_q;
static uint32_t pig_n_tx, pig_n_err, pig_n_rx, pig_n_skip, pig_show_t;
/* the watchdog: when the P4 was last heard, whether it is lost, when the next LOST goes, an over
   of the Mini's own waiting (PIG_LOST or PIG_LINK), and the P4's last TEMP and U values */
static uint32_t pig_heard_t, pig_lost_due, pig_n_lost, pig_every_ms = PIG_LOST_EVERY_MS;
static uint32_t pig_beat_due, pig_n_beat;
static int pig_lost, pig_own;
static char pig_temp[8], pig_unit[2], pig_batt[4];
static char pig_held[BT_NUS_LINE_MAX];  /* a P4 line held back behind the Mini's own over */
#if PIG_SELF
#ifndef PIG_SELF_LONG
#define PIG_SELF_LONG 0                 /* 1: lines as long as the P4's longest (35 characters) */
#endif
static const char *const pig_self[] = {
#if PIG_SELF_LONG
    "TEST TEMP=-12.34 THRESH=-10.00 U=F",
    "ALERT TEMP=-12.34 THRESH=-10.00 U=F",
    "CLEAR TEMP=-12.34 THRESH=-10.00 U=F",
    "FAULT BME280_LOST TEMP=NA U=F",
#else
    "TEST TEMP=21.50",
    "ALERT TEMP=1.20 THRESH=2.00",
    "CLEAR TEMP=3.40",
    "FAULT BME280_LOST",
#endif
};
static uint32_t pig_self_n, pig_self_due;
#endif

/* any line from the P4: the watchdog starts again; after a LOST, a LINK OK goes first. Keeps the
   line's TEMP and U for the next LOST. */
static void pig_p4_heard(const char *line, uint32_t now) {
  int n = 0;
  char v[8];
  while (line[n]) n++;
  pig_heard_t = now;
  if (pig_lost) {
    pig_lost = 0;
    pig_own = PIG_LINK;
    say_fast("pig link ok");
  }
  if (pig_field((const uint8_t *)line, n, "TEMP=", v, (int)sizeof v) > 0) {
    char *p = mm_put(pig_temp, v);
    *p = 0;
  }
  if (pig_field((const uint8_t *)line, n, "U=", v, 2) == 1) pig_unit[0] = pig_upper(v[0]), pig_unit[1] = 0;
  if (pig_field((const uint8_t *)line, n, "B=", v, (int)sizeof pig_batt) > 0) {
    char *p = mm_put(pig_batt, v);     /* (cut at 3 characters: 0-100 or NA) */
    *p = 0;
  }
  if (pig_field((const uint8_t *)line, n, "R=", v, (int)sizeof v) > 0) {
    uint32_t r = 0;
    int k = 0;
    while (v[k] >= '0' && v[k] <= '9' && r < 100000u) r = r * 10u + (uint32_t)(v[k++] - '0');
    if (!v[k] && k) pig_every_ms = (r < 30u ? 30u : r > 1200u ? 1200u : r) * 1000u;
  }
}

/* the watchdog: a LOST over due now */
static void pig_watch(uint32_t now) {
  char t[24], *p;
  if (!pig_lost && now - pig_heard_t > PIG_WATCH_MS) {
    pig_lost = 1;
    pig_own = PIG_LOST;
    pig_lost_due = now + pig_every_ms;
    pig_n_lost++;
    p = mm_int(mm_put(t, "pig lost ms="), (int32_t)(now - pig_heard_t));
    *p = 0;
    say_fast(t);
  } else if (pig_lost && (int32_t)(now - pig_lost_due) >= 0) {
    pig_own = PIG_LOST;
    pig_lost_due = now + pig_every_ms;
    say_fast("pig lost again");
  }
}

/* the heartbeat on the air: a BEAT over due now (only when no other own over waits) */
static void pig_beat(uint32_t now) {
  if (!PIG_BEAT_MS || pig_own || (int32_t)(now - pig_beat_due) < 0) return;
  pig_own = PIG_BEAT;
  pig_beat_due = now + PIG_BEAT_MS;
  pig_n_beat++;
  say_fast("pig beat");
}

/* the Mini's own over's line: "LOST BT TEMP=21.50 U=F", "BEAT TEMP=21.50 U=F B=87" or "LINK OK" */
static int pig_own_line(int kind, char *line) {
  char *p;
  if (kind == PIG_LINK) {
    p = mm_put(line, "LINK OK");
  } else {
    p = mm_put(line, kind == PIG_BEAT ? "BEAT" : "LOST BT");
    if (pig_temp[0]) p = mm_put(mm_put(p, " TEMP="), pig_temp);
    if (pig_unit[0]) p = mm_put(mm_put(p, " U="), pig_unit);
    if (kind == PIG_BEAT && pig_batt[0]) p = mm_put(mm_put(p, " B="), pig_batt);
  }
  *p = 0;
  return (int)(p - line);
}

/* the next line to relay: the P4's (nusimg.c's queue), else on a bench build one of its own */
static int pig_next_line(char *line, int max, uint32_t now) {
  int n;
  if (pig_held[0]) {                    /* (already counted as heard) */
    char *p = mm_put(line, pig_held);
    *p = 0;
    pig_held[0] = 0;
    return (int)(p - line);
  }
  n = bt_nus_pop_line(line, max);
  if (n > 0) pig_p4_heard(line, now);
#if PIG_SELF
  if (n <= 0 && pig_self_n < (uint32_t)PIG_SELF && (int32_t)(now - pig_self_due) >= 0) {
    /* past the four lines, round again (a bench sweep's many overs) */
    char *p = mm_put(line, pig_self[pig_self_n++ % (sizeof pig_self / sizeof pig_self[0])]);
    *p = 0;
    n = (int)(p - line);
    say_fast("pig self");
  }
#else
  (void)now;
#endif
  return n;
}

static char *pig_hex2(char *p, uint32_t v) {
  *p++ = "0123456789abcdef"[(v >> 4) & 15];
  *p++ = "0123456789abcdef"[v & 15];
  return p;
}

static uint32_t pig_saver_ms, pig_key_t, pig_key_poll_t, pig_wake_t;
static uint8_t pig_dark;                /* 0 lit, 1 dark, 2 waking: sleep out sent at pig_wake_t */

static void pig_screen(uint32_t now, int force) {
  if (pig_dark) return;                  /* (drawn at once when it lights again) */
  static char l2[11], l3[11];
  static const char *text[4] = {"PIGALARM", 0, 0, l3};
  char *p;
  if (!A->lines || (!force && now - pig_show_t < 1000u)) return;
  pig_show_t = now;
  text[1] = pig_busy ? "ON AIR" : pig_lost ? "P4 LOST" : bt_nus_connected() ? "P4 LINKED" : "WAITING P4";
  p = mm_put(l2, pig_kind_last ? pig_word(pig_kind_last) : "NO ALERT");
  *p = 0;
  text[2] = l2;
  p = pig_hex2(mm_put(l3, "TX "), pig_n_tx);
  p = pig_hex2(mm_put(p, " E "), pig_n_err);
  *p = 0;
  A->lines(text, 4);
}

/* the SAVER setting, once at the start: ms with no key before the screen goes dark, 0 never */
static void pig_saver_start(const mm_api_t *api) {
  char t[32];
  int v = -1;
  if (api->level >= 8 && api->setting) {
    v = api->setting(PREF_SAVER_10S, -1, 0);            /* image 15 on */
    if (v >= 0) v *= 10000;
    else if ((v = api->setting(PREF_SAVER, -1, 0)) >= 0) v *= 60000;   /* image 14 */
  }
  pig_saver_ms = v >= 0 ? (uint32_t)v : PIG_SAVER_MS;
  pig_key_t = api->ms();
  mm_int(mm_put(t, "pig saver ms="), (int32_t)pig_saver_ms);
  say_fast(t);
}

/* between overs: keys every 50 ms; dark after pig_saver_ms with none, lit again by any. The
   panel's wake does not block the relay: sleep out, then display on LCD_WAKE_MS later */
static void pig_saver(uint32_t now) {
  uint32_t k;
  if (pig_dark == 2) {
    if (now - pig_wake_t < LCD_WAKE_MS) return;
    lcd_command(0x29);                  /* display on: the picture it kept */
    asleep = 0;
    pig_dark = 1;                       /* (and on to light below) */
  } else {
    if (now - pig_key_poll_t < 50u) return;
    pig_key_poll_t = now;
    k = A->keys();
    if ((k & 0xFFu) == MM_KEY_NONE && !(k & (MM_PTT_A | MM_PTT_B | MM_KEY_LOCKED))) {
      if (!pig_dark && pig_saver_ms && now - pig_key_t >= pig_saver_ms) {
        bl_was = (PORTB_OUT & BL_BIT) != 0;
        dark(1);
        pig_dark = 1;
        say_fast("pig dark");
      }
      return;
    }
    pig_key_t = now;
    if (!pig_dark) return;
    if (asleep) {
      if (now - slept_at < LCD_WAKE_MS) return;          /* (sleep in wants 120 ms before sleep out) */
      lcd_command(0x11);                /* sleep out */
      pig_wake_t = now;
      pig_dark = 2;
      return;
    }
  }
  if (bl_was) PORTB_OUT |= BL_BIT;
  pig_dark = 0;
  say_fast("pig light");
  pig_screen(now, 1);
}

int bt_app_start(const mm_api_t *api) {
  char t[48];
#if PIG_16FSK
  {
    int set = pigcfg_load(&pig_cfg_rom, &pig_cfg);
    pig_cw_n = pigcfg_morse(pig_cfg.call, pig_cw, 5);
    if (!pig_cw_n) {                    /* (a call pigcfg_ok passed always fits; the default's then) */
      static const char def[8] = PIGCFG_CALL;
      pig_cw_n = pigcfg_morse(def, pig_cw, 5);
    }
    char c[56], *q = mm_put(mm_put(c, "pig cfg call="), pig_cfg.call);
    q = mm_int(mm_put(q, " up="), (int32_t)pig_cfg.up_hz);
    q = mm_int(mm_put(q, " pl="), (int32_t)pig_cfg.pl_dhz);
    mm_int(mm_put(q, " set="), (int32_t)set);
    say_fast(c);
  }
#endif
  link_arm(api, &pig_l);
  pig_heard_t = api->ms();                /* the watchdog runs from the start */
  pig_beat_due = api->ms() + PIG_BEAT_FIRST_MS;
  char *p = mm_int(mm_put(t, "pig start " NUS_NAME " pa="), (int32_t)PIG_PA);
  p = mm_int(mm_put(p, " baud="), (int32_t)LINK_BAUD);
#if PIG_AFSK
  p = mm_int(mm_put(p, " afsk="), (int32_t)(1 + PIG_AFSK_SWEEP));
#endif
#if PIG_16FSK
  p = mm_int(mm_put(p, " fsk16="), (int32_t)P16_N);
#endif
#if PIG_SELF
  mm_int(mm_put(p, " self="), (int32_t)PIG_SELF);
  pig_self_due = api->ms() + PIG_SELF_FIRST_MS;
#else
  (void)p;
#endif
  say_fast(t);
  pig_saver_start(api);
  pig_screen(api->ms(), 1);
  return 0;
}

/* an over has ended: tell the P4 and the cable */
static void pig_over_done(void) {
  char t[32], *p;
  int r = pig_x.r;
  if (r) pig_n_err++;
  else pig_n_tx++;
  p = pig_hex2(mm_put(t, r ? "TX ERR q=" : "TX OK q="), pig_q);
  if (r) p = mm_int(mm_put(p, " r="), r);
  *p++ = '\n';
  *p = 0;
  bt_nus_send(t);
  p = pig_hex2(mm_put(t, "pig tx q="), pig_q);
  mm_int(mm_put(p, " r="), r);
  say_fast(t);
#if PIG_AFSK
  {
    /* the bit clock as timed: delay_us after a change of tone and without (thirds of a us), the ticks' step,
       a packet's bits and ms (0.8333 ms a bit) */
    char u[64], *q = mm_int(mm_put(u, "pig afsk w3="), pig_x.wait_chg);   /* (thirds of a us) */
    q = mm_int(mm_put(q, "/"), pig_x.wait_same);
    q = mm_int(mm_put(q, " tk="), pig_x.tick_step);
    q = mm_int(mm_put(q, " bits="), pig_x.nbits);
    q = mm_int(mm_put(q, " ms="), pig_x.pkt_ms);
    q = mm_int(mm_put(q, " trim="), pig_x.trim);
    q = mm_int(mm_put(q, " raw="), pig_x.raw);
    *q = 0;
    say_fast(u);
  }
#endif
#if PIG_16FSK
  {
    /* the over's key-ups (one every 9.5 s) and the latest a symbol began, in 100 us ticks */
    char u[40], *q = mm_int(mm_put(u, "pig16 keys="), pig_x.keys);
    q = mm_int(mm_put(q, " late="), pig_x.late);
    *q = 0;
    say_fast(u);
  }
#endif
}

/* a packet heard on the link: to the P4 as text */
static void pig_heard(void) {
  char t[ML_MAX + 16], *p;
  const uint8_t *k = pig_l.pkt;
  int n = k[3];
  pig_n_rx++;
  p = mm_put(t, "RX ");
  *p++ = k[1] == ML_ECHO ? 'E' : k[1] == ML_DATA ? 'D' : '?';
  p = pig_hex2(mm_put(p, " q="), k[2]);
  *p++ = ' ';
  for (int i = 0; i < n && i < ML_MAX; i++) *p++ = (char)(k[4 + i] >= ' ' && k[4 + i] <= '~' ? k[4 + i] : '.');
  *p++ = '\n';
  *p = 0;
  bt_nus_send(t);
}

int bt_app_poll(uint32_t now) {
  const mm_api_t *api = A;
  char line[BT_NUS_LINE_MAX], t[PIG_DATA_MAX + 12], *p;
  uint8_t d[PIG_DATA_MAX];
  int n;

  if (pig_busy) {
    if (!pig_tx_step(api, &pig_l, &pig_x)) {
      pig_busy = 0;
      pig_over_done();
      pig_screen(now, 1);
#if PIG_SELF
      pig_self_due = now + PIG_SELF_EVERY_MS;
#endif
    }
    return 0;
  }

  if (link_poll(api, &pig_l)) pig_heard();

  n = 0;
  if (!pig_own && pig_next_line(line, (int)sizeof line, now) > 0) {
    n = pig_from_line(line, d);
    if (!n) {
      int k = pig_pack(line, d);
      if (k && pig_kind(d + PIG_TAG_LEN, k - PIG_TAG_LEN) == PIG_HB) {
        say_fast("pig hb");             /* the heartbeat: off the air, no answer */
      } else {
        pig_n_skip++;
        bt_nus_send("ERR NOT RELAYED\n");
      }
    }
  }
  pig_watch(now);
  pig_beat(now);
  if (pig_own) {                        /* the Mini's own over goes first; the P4's line waits */
    if (n) {
      char *q = mm_put(pig_held, line);
      *q = 0;
    }
    pig_own_line(pig_own, line);
    pig_own = 0;
    n = pig_pack(line, d);
  }
  if (n) {
    int k = pig_parse(d, n);
    if (k != PIG_BEAT) pig_kind_last = k;     /* (the screen shows the last alert, not the beats) */
    pig_q = ++pig_seq;
#if PIG_AFSK
#if PIG_AFSK_SWEEP
    {
      /* tone 1 gains (mark 1200 Hz, space 2200 Hz). 1: flat, then the space 4, 6 and 8 dB up;
         the Pluto read every one of them at 3.3-4.0 kHz deviation, the twist under 2 dB: the
         transmitter's limiter (pigafsk-7). 2: a ladder under it, the space some 4 dB up */
      static const uint8_t g[2][4][2] = {
          {
              {0x40, 0x40},
              {0x30, 0x4C},
              {0x28, 0x50},
              {0x20, 0x50},
          },
          {
              {0x06, 0x0A},
              {0x0A, 0x10},
              {0x10, 0x18},
              {0x18, 0x24},
          },
      };
      int k = (int)(pig_seq % 4u), w = PIG_AFSK_SWEEP > 1;
      afsk_gain_mark = g[w][k][0];
      afsk_gain_space = g[w][k][1];
      afsk_ssid = k + 1;
    }
#endif
    afsk_dest_ssid = (int)(pig_q & 15u);
    afsk_tx_begin(api, &pig_x, d, n, PIG_PA);
#elif PIG_16FSK
    {
      uint8_t sh[PIG_SHORT_MAX];
      int m = pig_short(d, n, sh);
      p16_tx_begin(api, &pig_x, sh, m, PIG_PA, k == PIG_BEAT ? PIG16_BEAT_COPIES : PIG16_COPIES);
    }
#else
    link_tx_begin(api, &pig_x, ML_DATA, pig_q, d, n, PIG_PA);
#endif
    pig_busy = 1;
    p = pig_hex2(mm_put(t, "TX q="), pig_q);
    *p++ = ' ';
    for (int i = 0; i < n; i++) *p++ = (char)d[i];
    *p++ = '\n';
    *p = 0;
    bt_nus_send(t);
    pig_screen(now, 1);
  }
  pig_saver(now);
  pig_screen(now, 0);
  return 0;
}

void bt_app_end(void) {
  char t[64], *p;
  if (pig_dark == 2) {                  /* the screen back for the image, whatever it was */
    A->delay_us(LCD_WAKE_MS * 1000u);
    lcd_command(0x29);
    asleep = 0;
  }
  if (pig_dark) light();
  if (pig_busy) {
    pig_tx_end(A, &pig_l, &pig_x, -4);
    pig_busy = 0;
  }
  link_off(A, &pig_l);
  p = mm_int(mm_put(t, "pig end tx="), (int32_t)pig_n_tx);
  p = mm_int(mm_put(p, " err="), (int32_t)pig_n_err);
  p = mm_int(mm_put(p, " rx="), (int32_t)pig_n_rx);
  p = mm_int(mm_put(p, " skip="), (int32_t)pig_n_skip);
  p = mm_int(mm_put(p, " lost="), (int32_t)pig_n_lost);
  mm_int(mm_put(p, " beat="), (int32_t)pig_n_beat);
  A->say(t);
}
