/* nusimg.c: Bluetooth LE Nordic UART Service (NUS) peripheral on the UV-5R Mini using
 * image 8+'s own Bluetooth controller (module level 5, api->bt).
 *
 * Follows mod/kbdimg.c's architecture: JieLi's dual-mode controller lives in the system
 * image (system/bt.c), so this RAM module carries only the tiny ATT/GATT server and line
 * reassembler — no btctrler.a, no interrupts, no RTOS task queue — leaving almost the entire
 * RAM arena available for a slow-FSK modem when combined via -D BT_APP.
 *
 * GATT Attribute Table (ATT MTU 23, open / no pairing):
 *   Handle 1: 0x2800 Primary Service   6E400001-B5A3-F393-E0A9-E50E24DCCA9E (NUS)
 *   Handle 2: 0x2803 Characteristic    props=0x0C (Write + Write Without Response), val=3, ...0002
 *   Handle 3: ...0002 NUS RX Value     Central -> Radio (reassembled into lines on '\n')
 *   Handle 4: 0x2803 Characteristic    props=0x10 (Notify), val=5, ...0003
 *   Handle 5: ...0003 NUS TX Value     Radio -> Central (chunked <= 20-byte notifications)
 *   Handle 6: 0x2902 CCCD              bit 0 = notifications enabled
 *
 * Build (inside blowfang/radios/uv5rmini):
 *   python3 tools/mini_mod.py build --level 5 mod/nusimg.c
 *
 * Host test (on PC):
 *   gcc -std=c11 -Wall -Werror -D NUS_HOST -I <blowfang>/radios/uv5rmini/mod nus_host.c -o nus_host
 *
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#ifndef NUS_HOST
#include "mm_libc.h"
#endif
#include "bt_nus.h"

#ifdef BT_APP
#include "bt/bt.h"
#endif

#ifndef NUS_NAME
#define NUS_NAME "BLOWFANG NUS"
#endif
#ifndef NUS_SECONDS
#ifdef BT_APP
#define NUS_SECONDS 0                   /* app or cable stop ends the module */
#else
#define NUS_SECONDS 300
#endif
#endif
#ifndef NUS_TX_STEP
#define NUS_TX_STEP 7                   /* JieLi power step 0..9 (LE clamps to 4 = max) */
#endif
#ifndef NUS_SUP_MS
#define NUS_SUP_MS 5000                 /* 5 s supervision timeout requested 1 s after connect */
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

#define HCI_ACL 2
#define HCI_EVT 4

static const mm_api_t *A;
static const mm_bt_api_t *B;
static void (*ble_to_controller)(int type, const u8 *packet, int size);

static u32 now_ms(void) { return A->ms(); }

static void say_fast(const char *t) {
  if (A->say_q) A->say_q(t);
  else if (A->say) A->say(t);
}

/* ---- Controller symbols resolved from system/bt.c via api->bt->sym ---- */
#ifndef NUS_HOST
enum {
  F_INIT,
  F_DEV_MASK,
  F_LE_MASK,
  F_ADV_PAR,
  F_ADV_DATA,
  F_ADV_RSP,
  F_ADV_EN,
  F_DISC,
  F_FREE,
  F_N
};

static const char *const fn_name[F_N] = {
  "ll_hci_init",
  "dev_hci_set_event_mask",
  "ll_hci_set_event_mask",
  "ll_hci_adv_set_params",
  "ll_hci_adv_set_data",
  "ll_hci_adv_scan_response_set_data",
  "ll_hci_adv_enable",
  "ll_hci_disconnect",
  "ll_hci_private_free_dma_rx",
};
static void *fn[F_N];
#define FN(i, type) ((type)fn[i])

static void ll_init(void) { FN(F_INIT, void (*)(void))(); }
static void dev_event_mask(const u8 *m) { FN(F_DEV_MASK, void (*)(const u8 *))(m); }
static void le_event_mask(const u8 *m) { FN(F_LE_MASK, void (*)(const u8 *))(m); }
static void adv_params(u16 mn, u16 mx, u8 ty, u8 own, u8 peer, u8 map, u8 filt) {
  FN(F_ADV_PAR, void (*)(u16, u16, u8, u8, u8, u8, u8))(mn, mx, ty, own, peer, map, filt);
}
static void adv_data(u8 len, const u8 *d) { FN(F_ADV_DATA, void (*)(u8, const u8 *))(len, d); }
static void adv_rsp(u8 len, const u8 *d) { FN(F_ADV_RSP, void (*)(u8, const u8 *))(len, d); }
static int adv_enable(u8 en) { return FN(F_ADV_EN, int (*)(u8))(en); }
static int le_disconnect(u16 h, u8 why) { return FN(F_DISC, int (*)(u16, u8))(h, why); }
static void le_free_rx(const u8 *b) { FN(F_FREE, void (*)(u8 *))((u8 *)(uintptr_t)b); }
#else
/* Host test hooks implemented in nus_host.c */
static void ll_init(void);
static void dev_event_mask(const u8 *m);
static void le_event_mask(const u8 *m);
static void adv_params(u16 mn, u16 mx, u8 ty, u8 own, u8 peer, u8 map, u8 filt);
static void adv_data(u8 len, const u8 *d);
static void adv_rsp(u8 len, const u8 *d);
static int adv_enable(u8 en);
static int le_disconnect(u16 h, u8 why);
static void le_free_rx(const u8 *b);
#endif

/* ---- Nordic UART Service (NUS) 128-bit UUID, little-endian ----
 * 6E400001-B5A3-F393-E0A9-E50E24DCCA9E (byte 12 = 0x01 svc, 0x02 RX, 0x03 TX) */
static const u8 nus_uuid[16] = {
  0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
  0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e
};

/* ---- Link state & L2CAP TX credit queue ---- */
static u16 conn = 0xFFFFu, gone = 0xFFFFu, cccd;
static u32 par_due, adv_due, n_conn, n_disc, n_rx_bytes, n_tx_pkts, n_lines;
static u8 last_tx[20], last_tx_len;

#define OQ_N 24u
#define TX_ROOM 4
static struct { u8 n, b[8 + 23]; } oq[OQ_N];
static u32 oq_head, oq_tail, oq_lost;
static int tx_out;

/* ---- Incoming line reassembly & ring buffer ---- */
#define LINE_Q_N 8u
static char rx_cur[BT_NUS_LINE_MAX];
static u32 rx_cur_len;
static char line_q[LINE_Q_N][BT_NUS_LINE_MAX];
static u32 line_head, line_tail, line_drop;

static int show_due;
static u32 show_t;
static char last_cmd_lcd[11] = "READY";

static void show_soon(void) { if (!show_due) show_due = 1; }

#ifdef BT_APP
static void show(void) {}               /* screen owned by host app */
#else
static void show(void) {
  static char rx[11];
  static const char *text[4] = {"BLE NUS", 0, last_cmd_lcd, rx};
  char *p = mm_put(rx, "L=");
  p = mm_int(p, (int32_t)(n_lines % 10000u));
  p = mm_put(p, " B=");
  mm_int(p, (int32_t)(n_rx_bytes % 10000u));
  text[1] = conn != 0xFFFFu ? "CONNECTED" : "ADVERTISE";
  if (A->lines) A->lines(text, 4);
}
#endif

static void adv_start(void) {
  static u8 adv[3 + 2 + sizeof NUS_NAME - 1] = {2, 1, 6, sizeof NUS_NAME, 9};
  static u8 rsp[18] = {
    17, 7,
    0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
    0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e
  };
  static const u8 events[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
  static const u8 le_events[8] = {0x05, 0, 0, 0, 0, 0, 0, 0};
  memcpy(adv + 5, NUS_NAME, sizeof NUS_NAME - 1);
  dev_event_mask(events);
  le_event_mask(le_events);
  adv_params(160, 160, 0, 0, 0, 7, 0);  /* 100 ms, connectable undirected, all 3 ch */
  adv_data((u8)sizeof adv, adv);
  adv_rsp((u8)sizeof rsp, rsp);
  (void)adv_enable(1);
}

static void tx_pump(void) {
  while (oq_tail != oq_head && conn != 0xFFFFu && tx_out < TX_ROOM) {
    u32 i = oq_tail;
    oq_tail = (oq_tail + 1u) % OQ_N;
    tx_out++;
    n_tx_pkts++;
    ble_to_controller(HCI_ACL, oq[i].b, oq[i].n);
  }
}

static void l2cap_send(u16 cid, const u8 *d, int n) {
  u8 b[8 + 23];
  if (conn == 0xFFFFu || n > 23 || !ble_to_controller) return;
  b[0] = (u8)conn;
  b[1] = (u8)((conn >> 8) & 0x0Fu);
  b[2] = (u8)(n + 4);
  b[3] = 0;
  b[4] = (u8)n;
  b[5] = 0;
  b[6] = (u8)cid;
  b[7] = (u8)(cid >> 8);
  memcpy(b + 8, d, (unsigned)n);
  if ((oq_head + 1u) % OQ_N == oq_tail) {
    oq_lost++;
    return;
  }
  oq[oq_head].n = (u8)(8 + n);
  memcpy(oq[oq_head].b, b, (unsigned)(8 + n));
  oq_head = (oq_head + 1u) % OQ_N;
  tx_pump();
}

/* ---- Public bt_nus.h helpers ---- */
static int bt_nus_connected(void) {
  return conn != 0xFFFFu;
}

static int bt_nus_pop_line(char *out, int max) {
  if (!out || max <= 1 || line_tail == line_head) return 0;
  const char *src = line_q[line_tail];
  int n = 0;
  while (src[n] && n < max - 1) {
    out[n] = src[n];
    n++;
  }
  out[n] = 0;
  line_tail = (line_tail + 1u) % LINE_Q_N;
  return n;
}

static int bt_nus_send(const char *s) {
  if (!s || conn == 0xFFFFu || !(cccd & 1u)) return 0;
  int total = 0;
  while (s[total]) total++;
  for (int off = 0; off < total; off += 20) {
    int m = total - off > 20 ? 20 : total - off;
    u8 r[23] = {0x1B, 5, 0};            /* ATT Handle Value Notification, handle 5 */
    memcpy(r + 3, s + off, (unsigned)m);
    memcpy(last_tx, s + off, (unsigned)m);
    last_tx_len = (u8)m;
    l2cap_send(4, r, 3 + m);
  }
  return total;
}

/* ---- Line reassembler for incoming NUS RX writes (handle 3) ---- */
static void nus_push_line(void) {
  rx_cur[rx_cur_len] = 0;
  if (rx_cur_len == 0) return;
  n_lines++;
  if (((line_head + 1u) % LINE_Q_N) == line_tail) {
    line_drop++;
  } else {
    memcpy(line_q[line_head], rx_cur, rx_cur_len + 1u);
    line_head = (line_head + 1u) % LINE_Q_N;
  }
  /* Update 10-char LCD summary (uppercase A-Z 0-9 . - space) */
  u32 k = 0;
  for (u32 i = 0; i < rx_cur_len && k < 10u; i++) {
    char c = rx_cur[i];
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ' ')
      last_cmd_lcd[k++] = c;
    else
      last_cmd_lcd[k++] = ' ';
  }
  last_cmd_lcd[k] = 0;
  rx_cur_len = 0;
  show_soon();
}

static void nus_rx_bytes(const u8 *d, int n) {
  n_rx_bytes += (u32)n;
  for (int i = 0; i < n; i++) {
    char c = (char)d[i];
    if (c == '\r') continue;
    if (c == '\n') {
      nus_push_line();
    } else if (rx_cur_len < BT_NUS_LINE_MAX - 1u) {
      rx_cur[rx_cur_len++] = c;
    } else {
      /* Overlong line without newline: flush so buffer never wedges */
      nus_push_line();
      rx_cur[rx_cur_len++] = c;
    }
  }
  show_soon();
}

/* ---- ATT / GATT server (handles 1..6, MTU 23) ---- */
static void att_error(u8 op, u16 h, u8 code) {
  u8 r[5] = {0x01, op, (u8)h, (u8)(h >> 8), code};
  l2cap_send(4, r, 5);
}

static u16 att_type(u16 h) {
  static const u16 t[7] = {0, 0x2800, 0x2803, 0, 0x2803, 0, 0x2902};
  return h >= 1 && h <= 6 ? t[h] : 0xFFFFu;
}

static int att_value(u16 h, u8 *v) {
  switch (h) {
    case 1:
      memcpy(v, nus_uuid, 16);
      return 16;
    case 2:
    case 4:
      v[0] = (h == 2) ? 0x0C : 0x10;    /* RX: write + write_no_rsp; TX: notify */
      v[1] = (u8)(h + 1);
      v[2] = 0;
      memcpy(v + 3, nus_uuid, 16);
      v[3 + 12] = (h == 2) ? 2 : 3;     /* 6E400002-... (RX), 6E400003-... (TX) */
      return 19;
    case 3:
      return 0;
    case 5:
      memcpy(v, last_tx, last_tx_len);
      return last_tx_len;
    case 6:
      v[0] = (u8)cccd;
      v[1] = (u8)(cccd >> 8);
      return 2;
    default:
      return -1;
  }
}

static void att_in(const u8 *d, int n) {
  u8 r[23], v[20];
  if (n < 1) return;
  u8 op = d[0];
  u16 a = n >= 3 ? (u16)(d[1] | (d[2] << 8)) : 0;
  u16 b = n >= 5 ? (u16)(d[3] | (d[4] << 8)) : 0;
  u16 ty = n >= 7 ? (u16)(d[5] | (d[6] << 8)) : 0;

  switch (op) {
    case 0x02:                          /* Exchange MTU */
      r[0] = 0x03; r[1] = 23; r[2] = 0;
      l2cap_send(4, r, 3);
      return;
    case 0x04: {                        /* Find Information */
      int k = 2, fmt = 0;
      r[0] = 0x05;
      for (u16 h = a ? a : 1; h <= b && h <= 6; h++) {
        u16 t = att_type(h);
        int f = t ? 1 : 2;
        if (!fmt) fmt = f;
        if (f != fmt || k + (f == 1 ? 4 : 18) > 23) break;
        r[k] = (u8)h; r[k + 1] = 0;
        if (f == 1) {
          r[k + 2] = (u8)t; r[k + 3] = (u8)(t >> 8);
          k += 4;
        } else {
          memcpy(r + k + 2, nus_uuid, 16);
          r[k + 2 + 12] = (u8)(h == 3 ? 2 : 3);
          k += 18;
        }
      }
      if (!fmt) { att_error(op, a, 0x0A); return; }
      r[1] = (u8)fmt;
      l2cap_send(4, r, k);
      return;
    }
    case 0x06:                          /* Find By Type Value (NimBLE disc_svc_by_uuid) */
      if (ty == 0x2800 && n == 7 + 16 && !memcmp(d + 7, nus_uuid, 16) && a <= 1 && b >= 1) {
        r[0] = 0x07; r[1] = 1; r[2] = 0; r[3] = 6; r[4] = 0;
        l2cap_send(4, r, 5);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x08:                          /* Read By Type (characteristic declarations) */
      if (n == 7 && ty == 0x2803) {
        for (u16 h = a; h <= b && h <= 6; h++) {
          if (att_type(h) == 0x2803) {
            r[0] = 0x09; r[1] = 21; r[2] = (u8)h; r[3] = 0;
            att_value(h, r + 4);
            l2cap_send(4, r, 23);
            return;
          }
        }
      }
      att_error(op, a, 0x0A);
      return;
    case 0x10:                          /* Read By Group Type (primary services) */
      if (n == 7 && ty == 0x2800 && a <= 1 && b >= 1) {
        r[0] = 0x11; r[1] = 20; r[2] = 1; r[3] = 0; r[4] = 6; r[5] = 0;
        memcpy(r + 6, nus_uuid, 16);
        l2cap_send(4, r, 22);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x0A: {                        /* Read Request */
      int k = att_value(a, v);
      if (k < 0) { att_error(op, a, 0x01); return; }
      r[0] = 0x0B;
      memcpy(r + 1, v, (unsigned)(k > 22 ? 22 : k));
      l2cap_send(4, r, 1 + (k > 22 ? 22 : k));
      return;
    }
    case 0x12:
    case 0x52:                          /* Write Request / Write Command */
      if (a == 3) {
        nus_rx_bytes(d + 3, n - 3);
      } else if (a == 6 && n >= 5) {
        cccd = (u16)(d[3] | (d[4] << 8));
      } else if (op == 0x12) {
        att_error(op, a, (a >= 1 && a <= 6) ? 0x03 : 0x01);
        return;
      }
      if (op == 0x12) {
        r[0] = 0x13;
        l2cap_send(4, r, 1);
      }
      return;
    case 0x1E:                          /* Handle Value Confirmation */
      return;
    default:
      if (!(op & 0x40)) att_error(op, a, 0x06);
      return;
  }
}

/* ---- HCI events & ACL dispatch from system/bt.c ---- */
static u32 n_ev, n_acl, rx_freed;

static void host_in(int type, const u8 *b, int n) {
  if (type == HCI_EVT && n >= 2) {
    n_ev++;
    if (b[0] == 0x3E && n >= 6 && b[2] == 0x01) {           /* LE Connection Complete */
      u16 h = (u16)(b[4] | ((b[5] & 0x0F) << 8));
      if (b[3] == 0 && h != conn) {
        conn = h;
        gone = 0xFFFFu;
        cccd = 0;
        oq_head = oq_tail = 0;
        tx_out = 0;
        rx_cur_len = 0;
        n_conn++;
        par_due = NUS_SUP_MS ? now_ms() + 1000u : 0;
        adv_due = 0;
        show_soon();
      }
    } else if (b[0] == 0x13 && n >= 7) {                    /* Number of Completed Packets */
      int k = b[5] | (b[6] << 8);
      tx_out = tx_out > k ? tx_out - k : 0;
      tx_pump();
    } else if (b[0] == 0x05 && n >= 6) {                    /* Disconnection Complete */
      conn = 0xFFFFu;
      gone = (u16)(b[3] | ((b[4] & 0x0F) << 8));
      cccd = 0;
      oq_head = oq_tail = 0;
      tx_out = 0;
      rx_cur_len = 0;
      n_disc++;
      adv_due = now_ms() + 300u;                            /* re-advertise once link clears */
      show_soon();
    }
    return;
  }

  if (type != HCI_ACL) return;
  n_acl++;
  if (n >= 8) {
    u16 len = (u16)(b[4] | (b[5] << 8));
    u16 cid = (u16)(b[6] | (b[7] << 8));
    u16 from = (u16)(b[0] | ((b[1] & 0x0F) << 8));
    if ((b[1] & 0x30) != 0x10 && len + 8 <= n && from != gone) {
      if (from != conn) {
        conn = from;
        cccd = 0;
        n_conn++;
        show_soon();
      }
      if (cid == 4) {
        att_in(b + 8, len);
      } else if (cid == 6 && len >= 1 && b[8] == 0x01) {    /* SMP Pairing Request: not supported */
        u8 r[2] = {0x05, 0x05};
        l2cap_send(6, r, 2);
      } else if (cid == 5 && len >= 2 && b[8] != 0x01 && b[8] != 0x13 && b[8] != 0x15) {
        u8 r[6] = {0x01, b[9], 2, 0, 0, 0};                 /* L2CAP Command Reject */
        l2cap_send(5, r, 6);
      }
    }
  }
  le_free_rx(b);
  rx_freed++;
}

static void par_ask(u32 now) {
  static const u8 r[12] = {
    0x12, 0x01, 8, 0, 24, 0, 40, 0, 0, 0,
    (u8)(NUS_SUP_MS / 10), (u8)((NUS_SUP_MS / 10) >> 8)
  };
  if (!par_due || conn == 0xFFFFu || (int32_t)(now - par_due) < 0) return;
  par_due = 0;
  l2cap_send(5, r, 12);
}

/* ---- Main cooperative poll called by system/bt.c ---- */
static u32 t_start, t_poll, bye_t;
static int started, ending, bye_asked, end_rc;

#ifdef BT_APP
static int app_ended;
static void app_end(void) {
  if (app_ended) return;
  app_ended = 1;
  bt_app_end();
}
#endif

static void ask_end(int rc) {
  if (ending || bye_asked) return;
#ifdef BT_APP
  app_end();
#endif
  bye_asked = 1;
  end_rc = rc;
  bye_t = now_ms();
  if (conn != 0xFFFFu) (void)le_disconnect(conn, 0x13);
}

static void host_poll(u32 bt_now) {
  u32 now = now_ms();
  (void)bt_now;
  if (ending) return;

  if (!started) {
    started = 1;
    t_start = t_poll = now;
    ll_init();
    adv_start();
    show();
#ifdef BT_APP
    {
      int r = bt_app_start(A);
      if (r) {
        ask_end(r - 1);
        return;
      }
    }
#endif
    return;
  }

  par_ask(now);

  if (adv_due && conn == 0xFFFFu && (int32_t)(now - adv_due) >= 0) {
    adv_due = 0;
    (void)adv_enable(0);
    adv_start();
  }

  if (bye_asked) {
    if (conn == 0xFFFFu || now - bye_t > 1000u) {
      ending = 1;
      B->end(end_rc);
    }
    return;
  }

  if (now - t_poll >= 20u) {
    t_poll = now;
    if (A->poll && A->poll()) ask_end(0);
#ifndef BT_APP
    else if (A->keys && (A->keys() & 0x3FFu) != MM_KEY_NONE) ask_end(0);
#endif
    else if (NUS_SECONDS && now - t_start >= (u32)NUS_SECONDS * 1000u) ask_end(0);
    if (bye_asked) return;
  }

#ifdef BT_APP
  {
    int r = bt_app_poll(now);
    if (r) {
      ask_end(r - 1);
      return;
    }
  }
#else
  /* Standalone mode: dequeue lines, log to cable, and echo "OK <line>\n" on NUS TX */
  {
    char cmd[BT_NUS_LINE_MAX];
    while (bt_nus_pop_line(cmd, (int)sizeof cmd) > 0) {
      char logbuf[BT_NUS_LINE_MAX + 12];
      mm_put(mm_put(logbuf, "nus rx: "), cmd);
      say_fast(logbuf);

      char ack[BT_NUS_LINE_MAX + 6];
      char *p = mm_put(ack, "OK ");
      p = mm_put(p, cmd);
      *p++ = '\n';
      *p = 0;
      bt_nus_send(ack);
    }
  }
#endif

  if (show_due && now - show_t >= 500u) {
    show_due = 0;
    show_t = now;
    show();
  }
}

#ifndef NUS_HOST
int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  /* Static random BLE address (top two bits 11) distinct from kbdimg.c */
  static const u8 mac[6] = {0x02, 0x53, 0x55, 0x4E, 0x46, 0xC2};
  static const mm_bt_host_t host = {mac, NUS_TX_STEP, host_in, host_poll};
  char t[96], *p;
  u32 found = 0;
  int rc;
  (void)ram;
  (void)ram_len;

  A = api;
  if (api->level < 5 || !api->bt) {
    mm_int(mm_put(t, "nusimg level "), (int32_t)api->level);
    api->say(t);
    return 1;
  }
  B = api->bt;
  for (u32 i = 0; i < F_N; i++) {
    if ((fn[i] = B->sym(fn_name[i])) != 0) found++;
  }
  p = mm_int(mm_put(t, "nusimg syms n="), (int32_t)found);
  mm_int(mm_put(p, "/"), (int32_t)F_N);
  api->say(t);
  if (found != F_N) {
    for (u32 i = 0; i < F_N; i++) {
      if (!fn[i]) {
        mm_put(mm_put(t, "nusimg missing "), fn_name[i]);
        api->say(t);
      }
    }
    return 1;
  }

  ble_to_controller = B->acl;
  rc = B->run(&host);
#ifdef BT_APP
  app_end();
#endif
  p = mm_int(mm_put(t, "nusimg end rc="), rc);
  p = mm_int(mm_put(p, " conn="), (int32_t)n_conn);
  p = mm_int(mm_put(p, " lines="), (int32_t)n_lines);
  p = mm_int(mm_put(p, " rx="), (int32_t)n_rx_bytes);
  p = mm_int(mm_put(p, " tx="), (int32_t)n_tx_pkts);
  mm_int(mm_put(p, " lost="), (int32_t)oq_lost);
  api->say(t);
  return rc ? 2 : 0;
}
#endif
