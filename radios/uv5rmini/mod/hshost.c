/* hshost.c: the headset module (docs/uv5rmini-headset.md, step 3 on the radio). Needs image 8
 * (module level 5): the image runs the classic controller, this module is its host,
 * bt/hfp_ag.c, the Mini as a Hands-Free Audio Gateway. It finds and pairs the headset (or pages
 * the bond it was given), brings up the service level connection, and opens the voice link
 * when the headset's button says talk (AT+BVRA=1) or the radio's PTT is held. While the voice
 * link is up the decoded 8 kHz samples are measured once a second (the sotto encoder joins in
 * step 4).
 *
 * Lines on the cable:
 *   hs host start level=N
 *   hs host need NAME             a controller function the image does not give (then rc -3)
 *   hag ...                       the host's own trace (state, pairing, SDP, RFCOMM, AT lines)
 *   hs ev ready|talk|stop|lost
 *   hs pcm sec=N n=N rms=N peak=N lost=N     each second of voice
 *   hs bond                       the headset paired (its address and key stay in RAM, never on a line)
 *   hs host end rc=N talk=N samples=N
 * Builds: -D HAG_TRACE: a line for each HCI event (code, length, first two bytes) and each ACL
 * packet (length, channel) as it comes in, to find where a run stops (address bytes show 00); -D HAG_TONE: the
 * radio sends a 1 kHz tone up the voice link instead of silence, to test the way out; -D HS_SECONDS=N (default 600) how long it runs; -D HAG_DIAL_BACK=0 for the bench (a
 * device that calls the Mini is never called back over SDP/RFCOMM: hamlet's own HFP profile, which
 * PipeWire holds, is never reached, only the test's socket); -D HS_AUTO_TALK=N: the bench's PTT, held
 * HS_AUTO_TALK_S (default 10) seconds, N seconds after the service level connection is up (the
 * radio opens the voice link itself, as its PTT does), HS_AUTO_TALKS times (default 1), one every
 * HS_AUTO_EVERY_S (default 30); -D HS_BOND_ADDR=... is not offered
 * (keys stay out of builds: a bond lives only as long as the module run, as the keyboard's).
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"
#include "bt/cvsd.c"
#include "bt/hfp_ag.c"

/* the classic address, of our making as the LE one is (system/bt.c): C2:46:4D:49:4E:02, written
 * low byte first; tools/bench_ble.py OURS has it */
static const uint8_t hs_addr[6] = {0x02, 0x4E, 0x49, 0x4D, 0x46, 0xC2};

#ifndef HS_SECONDS
#define HS_SECONDS 600
#endif
#ifndef HS_TITLE
#define HS_TITLE "HEADSET"               /* the screen's first line (a wrapper's own) */
#endif
#ifndef HS_AUTO_TALK_S
#define HS_AUTO_TALK_S 10                /* -D HS_AUTO_TALK=N: the length of each automatic talk */
#endif
#ifndef HS_AUTO_TALKS
#define HS_AUTO_TALKS 1                  /* how many (a later one may start while the radio sends) */
#endif
#ifndef HS_AUTO_EVERY_S
#define HS_AUTO_EVERY_S 30               /* from one automatic talk's start to the next's */
#endif

static const mm_api_t *A;
static const mm_bt_api_t *B;
#ifdef HS_APP
/* what a wrapper adds to the host (mod/hssotto.c: the voice into sotto, out on the link), defined
 * after this file: */
static int hs_app_start(uint8_t *ram, uint32_t ram_len);  /* before bt_run: nonzero ends with it */
static void hs_app_pcm(const int16_t *x, int n);   /* each piece of decoded voice */
static void hs_app_event(int e);                   /* HAG_EV_* */
static int hs_app_poll(uint32_t ms);               /* each pass; nonzero: busy, the end waits */
static void hs_app_end(void);                      /* after bt_run */
#endif
static hag_ctrl_t ctl;
static void (*free_acl)(uint8_t *p);
static uint32_t t_start, t_poll, t_sec, n_talk, n_samples, sec_n, sec_peak, sec_lost0, n_sec;
static uint64_t sec_sq;
static int last_st = -1, ptt_was, opened;
#ifdef HS_APP
static int hs_stopped;                             /* the cable said stop: the image gives 2 s to end
                                                      (system/arena.c STOP_GRACE_MS), then keys down
                                                      and lets the watchdog reset */
#define HS_STOPPED() (hs_stopped = 1)
#else
#define HS_STOPPED() ((void)0)
#endif
#ifdef HS_AUTO_TALK
static uint32_t t_auto;                            /* the bench's talk: when it starts */
static uint8_t auto_n;                             /* automatic talks done */
#endif

static uint32_t hs_now(void) { return A->ms(); }
static void hs_say(const char *l) { A->say(l); }

static void hs_screen(int st) {
  static const char *const names[] = {
    "OFF",
    "FINDING",
    "CALLING",
    "PAIRING",
    "SDP",
    "RFCOMM",
    "HFP",
    "READY",
    "TALK",
  };
  const char *l[3];
  l[0] = HS_TITLE;
  l[1] = st >= 0 && st <= HAG_TALK ? names[st] : "?";
  l[2] = st == HAG_FIND ? "PAIR MODE ON" : st == HAG_READY ? "PTT OR BUTTON" : "";
  A->lines(l, 3);
}

static void hs_in(int type, const uint8_t *p, int n) {
  hag_hci_in(type, p, n);
  if (type == 2 && free_acl) free_acl((uint8_t *)(uintptr_t)p);   /* copied: give it back */
}

/* a second of the headset's voice: kept while the voice link is up and printed after it (a
 * ~44-character line is ~46 ms of the 9600-baud cable, and the radio's packets to the headset
 * stop meanwhile: a hole in the talk-start beep, job mini-hssubh-cbc7729-a) */
#define HS_PCM_HELD 32
static uint16_t ps_n[HS_PCM_HELD], ps_rms[HS_PCM_HELD], ps_peak[HS_PCM_HELD], ps_lost[HS_PCM_HELD];
static uint32_t ps_in, ps_out;
static void pcm_keep(void) {
  uint32_t rms = 0, sq = (uint32_t)(sec_n ? sec_sq / sec_n : 0), k = ps_in % HS_PCM_HELD;
  while ((rms + 1) * (rms + 1) <= sq) rms++;      /* (once a second: a slow root is fine) */
  if (ps_in - ps_out < HS_PCM_HELD) {
    ps_n[k] = (uint16_t)sec_n;
    ps_rms[k] = (uint16_t)rms;
    ps_peak[k] = (uint16_t)sec_peak;
    ps_lost[k] = (uint16_t)(S.esco_lost - sec_lost0);
    ps_in++;
  }
  sec_n = 0;
  sec_sq = 0;
  sec_peak = 0;
  sec_lost0 = S.esco_lost;
}
static void pcm_line(void) {                       /* the oldest kept second */
  char t[96], *p;
  uint32_t k = ps_out++ % HS_PCM_HELD;
  p = mm_int(mm_put(t, "hs pcm sec="), (int32_t)++n_sec);
  p = mm_int(mm_put(p, " n="), (int32_t)ps_n[k]);
  p = mm_int(mm_put(p, " rms="), (int32_t)ps_rms[k]);
  p = mm_int(mm_put(p, " peak="), (int32_t)ps_peak[k]);
  mm_int(mm_put(p, " lost="), (int32_t)ps_lost[k]);
  hs_say(t);
}

static void hs_poll(uint32_t bt_ms) {
  /* one clock for everything: the image's (api->ms), which hfp_ag.c times by too. The handed
   * one is the Bluetooth layer's own, zero at bt_run: mixed with api->ms it ended the first run
   * on its first pass (an unsigned difference of about 2^32). */
  uint32_t ms = hs_now();
  (void)bt_ms;
  int16_t buf[64];
  int e, k, n, st;
  uint32_t ptt;
  if (!opened) {                                   /* the controller is up: start */
    opened = 1;
    hag_address(hs_addr);
    hag_open(&ctl, 0, 0);
  }
  hag_poll();
  while ((n = hag_pcm(buf, 64)) > 0) {            /* step 4: these go to the sotto encoder */
    for (k = 0; k < n; k++) {
      int32_t v = buf[k] < 0 ? -buf[k] : buf[k];
      if ((uint32_t)v > sec_peak) sec_peak = (uint32_t)v;
      sec_sq += (uint32_t)(v * v);
    }
    sec_n += (uint32_t)n;
    n_samples += (uint32_t)n;
#ifdef HS_APP
    hs_app_pcm(buf, n);
#endif
  }
  while ((e = hag_event()) != HAG_EV_NONE) {
    static const char *const ev_names[] = {"", "ready", "talk", "stop", "lost"};
    char t[24];
    mm_put(mm_put(t, "hs ev "), ev_names[e]);
    hs_say(t);
    if (e == HAG_EV_TALK) { n_talk++; t_sec = ms; sec_n = 0; sec_sq = 0; sec_peak = 0; }
#ifdef HS_APP
    hs_app_event(e);
#endif
    if (e == HAG_EV_READY) {
      uint8_t a[6], key[16];
#ifdef HS_AUTO_TALK
      if (!t_auto) t_auto = ms + HS_AUTO_TALK * 1000u;
#endif
      if (hag_bond(a, key)) hs_say("hs bond");
    }
  }
  st = hag_state();
  if (st == HAG_TALK && ms - t_sec >= 1000u) { t_sec = ms; pcm_keep(); }
  if (st != HAG_TALK && ps_out != ps_in) pcm_line();   /* (after the voice link) */
  if (st != last_st) { last_st = st; hs_screen(st); }
  ptt = A->keys() & (MM_PTT_A | MM_PTT_B);         /* the radio's own PTT opens the voice link */
#ifdef HS_AUTO_TALK
  if (t_auto && auto_n < HS_AUTO_TALKS && (int32_t)(ms - t_auto) >= 0) {   /* the bench's PTT */
    if ((int32_t)(ms - t_auto) < (int32_t)(HS_AUTO_TALK_S * 1000u)) ptt |= MM_PTT_A;
    else { auto_n++; t_auto += HS_AUTO_EVERY_S * 1000u; }
  }
#endif
  if (!!ptt != ptt_was) {
    ptt_was = !!ptt;
    hag_talk(ptt_was);                             /* (counted at its talk event) */
  }
  if (ms - t_poll >= 100u) {                       /* the cable's stop, ten times a second */
    t_poll = ms;
    if (A->poll()) { HS_STOPPED(); hag_close(); B->end(0); return; }
  }
#ifdef HS_APP
  if (hs_app_poll(ms)) return;                     /* (its over runs on: the end waits for it) */
#endif
  if (ms - t_start >= HS_SECONDS * 1000u) { hag_close(); B->end(0); }
}

/* the controller's functions behind hag_ctrl_t, in its order: 'h' stands for "lmp_hci_",
 * 'p' for "lmp_private_"; the last is the module's own free_acl */
static const char hs_syms[] =
    "hwrite_local_address\0"
    "hwrite_scan_enable\0"
    "hwrite_class_of_device\0"
    "hwrite_local_name\0"
    "hwrite_simple_pairing_mode\0"
    "hwrite_page_timeout\0"
    "hinquiry\0"
    "hcancel_inquiry\0"
    "hcreate_connection\0"
    "haccept_connection_request\0"
    "hreject_connection_request\0"
    "hio_capability_request_reply\0"
    "huser_confirmation_request_reply\0"
    "hlink_key_request_reply\0"
    "hlink_key_request_negative_reply\0"
    "hpin_code_request_reply\0"
    "hauthentication_requested\0"
    "hset_connection_encryption\0"
    "hsetup_sync_connection\0"
    "haccept_sco_connection_request\0"
    "hdisconnect\0"
    "hdisconnect_sync_connection\0"
    "pget_tx_packet_buffer\0"
    "hsend_packet\0"
    "pget_esco_packet\0"
    "pfree_esco_packet\0"
    "psend_esco_packet\0"
    "hprivate_free_acl_packet\0";
#define HS_NSYM 28
_Static_assert(__builtin_offsetof(hag_ctrl_t, send_esco_packet) == (HS_NSYM - 2) * sizeof(void *),
               "hag_ctrl_t's controller functions come first, in hs_syms' order");

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const mm_bt_host_t host = {0, 4, hs_in, hs_poll};
  const char *miss = 0;
  char t[96], *p;
  int rc;
  (void)ram;
  (void)ram_len;
  A = api;
  p = mm_int(mm_put(t, "hs host start level="), (int32_t)api->level);
  hs_say(t);
  if (api->level < 5 || !api->bt) return -2;
  B = api->bt;
  {
    const char *q = hs_syms;
    for (int i = 0; i < HS_NSYM; i++) {
      void *f;
      p = mm_put(t, *q == 'h' ? "lmp_hci_" : "lmp_private_");
      mm_put(p, q + 1);
      while (*q++) {}
      if (!(f = B->sym(t))) { miss = t; goto need; }
      if (i < HS_NSYM - 1) ((void **)&ctl)[i] = f;
      else *(void **)&free_acl = f;
    }
  }
  ctl.now_ms = hs_now;
  ctl.say = hs_say;

#ifdef HS_APP
  if ((rc = hs_app_start(ram, ram_len)) != 0) return rc;
#endif
  t_start = t_poll = api->ms();
  rc = B->run(&host);                              /* hag_open on the first poll, inside it */
#ifdef HS_APP
  hs_app_end();
#endif
  p = mm_int(mm_put(t, "hs host end rc="), rc);
  p = mm_int(mm_put(p, " talk="), (int32_t)n_talk);
  mm_int(mm_put(p, " samples="), (int32_t)n_samples);
  hs_say(t);
  return rc;
need: {
  char w[96];
  mm_put(mm_put(w, "hs host need "), miss);
  hs_say(w);
}
  return -3;
}
