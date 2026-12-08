/* bt/bt_att.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). One link's host side: the BLE-KISS service's attribute table, L2CAP sending with credits, the link layer taps.
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
/* ---- phase 2: one link, the BLE-KISS service, writes echoed back as notifications ----
 * Handles: 1 the service (00000001-ba2a-46c9-ae49-01b0961f68bb), 2-3 the characteristic the
 * other side writes KISS frames to (...0002, write and write without response), 4-5 the one
 * this side notifies on (...0003), 6 its client configuration. ATT MTU 23, no pairing (a
 * pairing request is refused: the service is open, as BLE-KISS TNCs usually are). */
#define HCI_CMD 1
#define HCI_ACL 2
#define HCI_EVT 4
static u16 conn = 0xFFFFu, gone = 0xFFFFu, cccd, c_int, c_to;
static u32 par_due, n_par;                         /* when to ask for the longer timeout; updates the controller reported */
static u32 gaps;                                   /* times the loop's clock moved a second at once */
static u32 n_conn, n_disc, n_rx, n_tx, n_bytes;
static void l2cap_send(u16 cid, const u8 *d, int n);
#ifdef BT_KBD
static u16 kbd_h = 0xFFFFu;                        /* the keyboard's link (bt_kbd.c), this side the central */
static int tx_k;                                   /* of tx_out: the keyboard link's */
#define KBD_UP (kbd_h != 0xFFFFu)
#else
#define KBD_UP 0
#endif

/* What goes to the other side waits here for the controller's leave. The controller holds a
 * few packets only, and one handed to it with no room left ends everything (le_hw_send_packet
 * finds no buffer and calls cpu_reset). Its "number of completed packets" event (0x13) says
 * how many have gone out and been acknowledged: ll_thread_process counts one for each packet
 * handed down. So at most TX_ROOM are with the controller at a time, the rest wait in turn. */
#define OQ_N 24u
#define TX_ROOM 4
static struct { u8 n, b[8 + 23]; } oq[OQ_N];
static u32 oq_head, oq_tail, oq_lost, oq_peak;
static int tx_out;
static void tx_pump(void);

/* The link layer's own traffic (control PDUs: features, version, channel map, connection
 * update, ...) as the other side sent it, said after the link with the rest (rx_tap below
 * takes them in the receive interrupt). The link record's own hook for received packets
 * (+328) is no tap: with it set the controller hands data packets to the hook and frees
 * them, so nothing reaches the host (the radio, 2026-12-07: three links without a request). */
#define LL_N 16u
static struct { u16 t; u8 n, d[12]; } ll[LL_N];
static volatile u32 ll_n;
static u32 ll_hooked;

/* What was asked and answered on the link, kept here and said once the link is over (or at
 * the ten second line): a line on the cable takes tens of milliseconds, and the other side's
 * discovery does not wait. "<" a request in, ">" an answer out: milliseconds since the link
 * began, the opcode, the length, and of a request its two handles and its type. */
#define TR_N 48
static struct { u16 t, a, b, ty; u8 out, op, n; } tr[TR_N];
static u32 tr_n, tr_said, tr_t0, tr_lost;

static void tr_add(int out, const u8 *d, int n) {
  if (tr_n >= TR_N) { tr_lost++; return; }
  tr[tr_n].t = (u16)(now_ms() - tr_t0);
  tr[tr_n].out = (u8)out;
  tr[tr_n].op = n > 0 ? d[0] : 0;
  tr[tr_n].n = (u8)n;
  tr[tr_n].a = n >= 3 ? (u16)(d[1] | d[2] << 8) : 0;
  tr[tr_n].b = n >= 5 ? (u16)(d[3] | d[4] << 8) : 0;
  tr[tr_n].ty = n >= 7 ? (u16)(d[5] | d[6] << 8) : 0;
  tr_n++;
}

/* an event from the controller during a link, in the same list ("e": its code, length, and
 * the six bytes after the length; never the other side's address) */
static void tr_event(const u8 *b, int n) {
  if (tr_n >= TR_N) { tr_lost++; return; }
  tr[tr_n].t = (u16)(now_ms() - tr_t0);
  tr[tr_n].out = 2;
  tr[tr_n].op = b[0];
  tr[tr_n].n = (u8)n;
  tr[tr_n].a = n >= 4 ? (u16)(b[2] | b[3] << 8) : 0;
  tr[tr_n].b = n >= 6 ? (u16)(b[4] | b[5] << 8) : 0;
  tr[tr_n].ty = n >= 8 ? (u16)(b[6] | b[7] << 8) : 0;
  tr_n++;
}

static void log_say(void);
static int conn_say;                               /* a link began (2: with data, unannounced) and is not said yet */
static void show(void);
static void conn_told(void);

static void tr_say(void) {
  char t[64], *p;
  for (; tr_said < tr_n; tr_said++) {
    p = mm_int(mm_put(t, "ble att +"), tr[tr_said].t);
    p = mm_hex(mm_put(p, tr[tr_said].out == 2 ? " e " : tr[tr_said].out ? " > " : " < "), tr[tr_said].op, 2);
    p = mm_hex(mm_put(p, " n="), tr[tr_said].n, 2);
    if (tr[tr_said].out != 1) {
      p = mm_hex(mm_put(p, " "), tr[tr_said].a, 4);
      p = mm_hex(mm_put(p, " "), tr[tr_said].b, 4);
      p = mm_hex(mm_put(p, " "), tr[tr_said].ty, 4);
    }
    line(t);
  }
  if (tr_lost) {
    mm_int(mm_put(t, "ble att lost "), (int32_t)tr_lost);
    line(t);
    tr_lost = 0;
  }
}
static u8 echo[20], echo_len;
static const u8 kiss_uuid[16] = {0xbb, 0x68, 0x1f, 0x96, 0xb0, 0x01, 0x49, 0xae,
                                 0xc9, 0x46, 0x2a, 0xba, 0x01, 0x00, 0x00, 0x00};

static int show_due;
static u32 show_t;
/* the screen in the loop's own time, at most once a second: a redraw for every write held
 * the loop while the other side sent a burst */
static void show_soon(void) { if (!show_due) show_due = 1; }
#ifdef BT_KBD
/* a key typed: within a tenth of a second (Jeff 2026-12-08: the 1 s pace lagged ~0.5 s a key) */
static void show_key(void) { show_due = 2; }
#endif

#if defined(BT_APP) && !defined(BT_KBD)
static void show(void) {}                          /* the screen is the module's (bt.h) */
#elif !defined(BT_KBD)                             /* (with the keyboard: bt_kbd.c's) */
static void show(void) {
  static char rx[11];
  static const char *text[4] = {"BLE SERIAL", 0, rx, "KEY ENDS"};
  char *p = mm_put(rx, "RX ");
  mm_int(p, (int32_t)(n_bytes % 10000000u));
  text[1] = conn != 0xFFFFu ? "CONNECTED" : "ADVERTISE";
  A->lines(text, 4);
}
#endif

static void l2cap_send(u16 cid, const u8 *d, int n) {
  u8 b[8 + 23];
  if (conn == 0xFFFFu || n > 23 || !ble_to_controller) return;
  b[0] = (u8)conn;
  b[1] = (u8)(conn >> 8 & 0x0Fu);                  /* PB 00: first, not flushable; BC 00 */
  b[2] = (u8)(n + 4);
  b[3] = 0;
  b[4] = (u8)n;
  b[5] = 0;
  b[6] = (u8)cid;
  b[7] = (u8)(cid >> 8);
  memcpy(b + 8, d, (unsigned)n);
  if (cid == 4 || cid == 5) tr_add(1, d, n);       /* (5: the parameter request, its answer is 13 with the result) */
  if ((oq_head + 1u) % OQ_N == oq_tail) {          /* more waiting than the list holds: lost, counted */
    oq_lost++;
    return;
  }
  oq[oq_head].n = (u8)(8 + n);
  memcpy(oq[oq_head].b, b, (unsigned)(8 + n));
  oq_head = (oq_head + 1u) % OQ_N;
  if ((oq_head + OQ_N - oq_tail) % OQ_N > oq_peak) oq_peak = (oq_head + OQ_N - oq_tail) % OQ_N;
  tx_pump();
}

static void tx_pump(void) {
#ifdef BT_KBD
  /* two links share the list: each packet carries its handle, and one whose link has gone
   * since is passed over */
  while (oq_tail != oq_head && tx_out < TX_ROOM) {
    u32 i = oq_tail;
    u16 h = (u16)(oq[i].b[0] | (oq[i].b[1] & 0x0Fu) << 8);
    oq_tail = (oq_tail + 1u) % OQ_N;
    if (h != conn && h != kbd_h) continue;
    tx_out++;
    if (h == kbd_h) tx_k++;
    n_tx++;
    ble_to_controller(HCI_ACL, oq[i].b, oq[i].n);
  }
#else
  while (oq_tail != oq_head && conn != 0xFFFFu && tx_out < TX_ROOM) {
    u32 i = oq_tail;
    oq_tail = (oq_tail + 1u) % OQ_N;
    tx_out++;
    n_tx++;
    ble_to_controller(HCI_ACL, oq[i].b, oq[i].n);
  }
#endif
}

#if !defined(BLE_HOST) && !defined(BLE_DRY)
static void *lk_tab[8];                            /* the controller's handlers for the link, two of them ours */
static u32 (*lk_rx)(void *, u8 *);
static u32 (*lk_ev)(void *, u32, u32);

/* in the receive interrupt: every packet the handler passes on, a bad one too (bit 11 of its
 * flags). A packet's flags are at +8 (its kind in bits 5:4: 1 and 2 data, 3 control), its
 * length at +10, the channel at +11, the event's number at +14, its bytes from +20. */
static u32 rx_tap(void *priv, u8 *pkt) {
  u32 i;
  u16 fl = (u16)(pkt[8] | pkt[9] << 8);
  if (fl & 0x0800u) {
    lk_bad++;
    if (++lk_run > lk_run_max) lk_run_max = lk_run;
  } else {
    lk_ok++;
    lk_run = 0;
  }
  if (pkt[11] < 40u) {
    if (fl & 0x0800u) ch_bad[pkt[11]]++;
    else { ch_ok[pkt[11]]++; ch_lv[pkt[11]] += pkt[12]; }
  }
  if (lk_frozen) return lk_rx(priv, pkt);
  i = rp_n++ % RP_N;
  rp[i].t = (u16)(now_ms() - tr_t0);
  rp[i].fl = fl;
  rp[i].len = pkt[10];
  rp[i].ch = pkt[11];
  rp[i].lv = pkt[12];
  rp[i].ev = (u16)(pkt[14] | pkt[15] << 8);
  rp[i].op = pkt[20];
  if ((fl & 0x0830u) == 0x0030u && pkt[10]) {      /* a control PDU, whole */
    if (ll_n < LL_N) {
      ll[ll_n].t = rp[i].t;
      ll[ll_n].n = pkt[10];
      memcpy(ll[ll_n].d, pkt + 20, pkt[10] < 12u ? pkt[10] : 12u);
    }
    ll_n++;
  }
  return lk_rx(priv, pkt);
}

/* in the event interrupt */
static u32 ev_tap(void *priv, u32 a, u32 ev) {
  if (!lk_frozen) {
    u32 i = ep_n++ % EP_N;
    ep[i].t = (u16)(now_ms() - tr_t0);
    ep[i].a = (u8)a;
    ep[i].ev = (u16)ev;
  }
  return lk_ev(priv, a, ev);
}

/* A link's record (rec, found by its supervision timer) leads to the block: [[rec+0]+0],
 * whose +480 points back to the record and +484 to the handlers' table (the controller's
 * conn_handler, six words: +0 a packet received, +8 one sent, +12 the event, +20 an echo
 * request). Set only where all of that agrees. */
static void taps_on(u8 *rec, u16 handle) {
  u8 *hw, *ent;
  void **tab, *back;
  if ((u16)(rec[168] | rec[169] << 8) != handle) return;
  memcpy(&hw, rec, sizeof hw);
  if (!hw) return;
  memcpy(&ent, hw, sizeof ent);
  if (!ent) return;
  memcpy(&back, ent + 480, sizeof back);
  memcpy(&tab, ent + 484, sizeof tab);
  if (back != (void *)rec || !tab || tab == lk_tab || !tab[0] || !tab[3]) return;
  local_irq_disable();
  memcpy(lk_tab, tab, 6 * sizeof lk_tab[0]);
  lk_rx = (u32 (*)(void *, u8 *))lk_tab[0];
  lk_ev = (u32 (*)(void *, u32, u32))lk_tab[3];
  lk_tab[0] = (void *)rx_tap;
  lk_tab[3] = (void *)ev_tap;
  tab = lk_tab;
  memcpy(ent + 484, &tab, sizeof tab);
  lk_ent = ent;
  local_irq_enable();
  ll_hooked++;
}
#endif

static void att_error(u8 op, u16 h, u8 code) {
  u8 r[5] = {0x01, op, (u8)h, (u8)(h >> 8), code};
  l2cap_send(4, r, 5);
}

/* an attribute's type: a 16-bit UUID, or 0 for the 128-bit ones (handles 3 and 5) */
static u16 att_type(u16 h) {
  static const u16 t[7] = {0, 0x2800, 0x2803, 0, 0x2803, 0, 0x2902};
  return h >= 1 && h <= 6 ? t[h] : 0xFFFFu;
}

/* an attribute's value into v, its length back */
static int att_value(u16 h, u8 *v) {
  switch (h) {
    case 1: memcpy(v, kiss_uuid, 16); return 16;
    case 2: case 4:
      v[0] = h == 2 ? 0x0C : 0x10;                 /* write + write without response; notify */
      v[1] = (u8)(h + 1);
      v[2] = 0;
      memcpy(v + 3, kiss_uuid, 16);
      v[3 + 12] = h == 2 ? 2 : 3;                  /* ...0002, ...0003 */
      return 19;
    case 3: return 0;
    case 5: memcpy(v, echo, echo_len); return echo_len;
    case 6: v[0] = (u8)cccd; v[1] = (u8)(cccd >> 8); return 2;
    default: return -1;
  }
}

