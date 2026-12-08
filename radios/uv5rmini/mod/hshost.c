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
 * PipeWire holds, is never reached, only the test's socket); -D HS_BOND_ADDR=... is not offered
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
  l[0] = "HEADSET";
  l[1] = st >= 0 && st <= HAG_TALK ? names[st] : "?";
  l[2] = st == HAG_FIND ? "PAIR MODE ON" : st == HAG_READY ? "BUTTON TALKS" : "";
  A->lines(l, 3);
}

static void hs_in(int type, const uint8_t *p, int n) {
  hag_hci_in(type, p, n);
  if (type == 2 && free_acl) free_acl((uint8_t *)(uintptr_t)p);   /* copied: give it back */
}

static void pcm_line(void) {
  char t[96], *p;
  uint32_t rms = 0, sq = (uint32_t)(sec_n ? sec_sq / sec_n : 0);
  while ((rms + 1) * (rms + 1) <= sq) rms++;      /* (once a second: a slow root is fine) */
  p = mm_int(mm_put(t, "hs pcm sec="), (int32_t)++n_sec);
  p = mm_int(mm_put(p, " n="), (int32_t)sec_n);
  p = mm_int(mm_put(p, " rms="), (int32_t)rms);
  p = mm_int(mm_put(p, " peak="), (int32_t)sec_peak);
  mm_int(mm_put(p, " lost="), (int32_t)(S.esco_lost - sec_lost0));
  hs_say(t);
  sec_n = 0;
  sec_sq = 0;
  sec_peak = 0;
  sec_lost0 = S.esco_lost;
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
      if (hag_bond(a, key)) hs_say("hs bond");
    }
  }
  st = hag_state();
  if (st == HAG_TALK && ms - t_sec >= 1000u) { t_sec = ms; pcm_line(); }
  if (st != last_st) { last_st = st; hs_screen(st); }
  ptt = A->keys() & (MM_PTT_A | MM_PTT_B);         /* the radio's own PTT opens the voice link */
  if (!!ptt != ptt_was) {
    ptt_was = !!ptt;
    if (hag_talk(ptt_was) && ptt_was) n_talk++;
  }
  if (ms - t_poll >= 100u) {                       /* the cable's stop, ten times a second */
    t_poll = ms;
    if (A->poll()) { hag_close(); B->end(0); return; }
  }
#ifdef HS_APP
  if (hs_app_poll(ms)) return;                     /* (its over runs on: the end waits for it) */
#endif
  if (ms - t_start >= HS_SECONDS * 1000u) { hag_close(); B->end(0); }
}

#define SYM(field, name)                            \
  do {                                              \
    *(void **)&ctl.field = B->sym(name);            \
    if (!ctl.field) { miss = name; goto need; }     \
  } while (0)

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
  SYM(write_local_address, "lmp_hci_write_local_address");
  SYM(write_scan_enable, "lmp_hci_write_scan_enable");
  SYM(write_class_of_device, "lmp_hci_write_class_of_device");
  SYM(write_local_name, "lmp_hci_write_local_name");
  SYM(write_simple_pairing_mode, "lmp_hci_write_simple_pairing_mode");
  SYM(write_page_timeout, "lmp_hci_write_page_timeout");
  SYM(inquiry, "lmp_hci_inquiry");
  SYM(cancel_inquiry, "lmp_hci_cancel_inquiry");
  SYM(create_connection, "lmp_hci_create_connection");
  SYM(accept_connection_request, "lmp_hci_accept_connection_request");
  SYM(reject_connection_request, "lmp_hci_reject_connection_request");
  SYM(io_capability_request_reply, "lmp_hci_io_capability_request_reply");
  SYM(user_confirmation_request_reply, "lmp_hci_user_confirmation_request_reply");
  SYM(link_key_request_reply, "lmp_hci_link_key_request_reply");
  SYM(link_key_request_negative_reply, "lmp_hci_link_key_request_negative_reply");
  SYM(pin_code_request_reply, "lmp_hci_pin_code_request_reply");
  SYM(authentication_requested, "lmp_hci_authentication_requested");
  SYM(set_connection_encryption, "lmp_hci_set_connection_encryption");
  SYM(setup_sync_connection, "lmp_hci_setup_sync_connection");
  SYM(accept_sco_connection_request, "lmp_hci_accept_sco_connection_request");
  SYM(disconnect, "lmp_hci_disconnect");
  SYM(disconnect_sync_connection, "lmp_hci_disconnect_sync_connection");
  SYM(get_tx_packet_buffer, "lmp_private_get_tx_packet_buffer");
  SYM(send_packet, "lmp_hci_send_packet");
  SYM(get_esco_packet, "lmp_private_get_esco_packet");
  SYM(free_esco_packet, "lmp_private_free_esco_packet");
  SYM(send_esco_packet, "lmp_private_send_esco_packet");
  *(void **)&free_acl = B->sym("lmp_hci_private_free_acl_packet");
  if (!free_acl) { miss = "lmp_hci_private_free_acl_packet"; goto need; }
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
need:
  mm_put(mm_put(t, "hs host need "), miss);
  hs_say(t);
  return -3;
}
