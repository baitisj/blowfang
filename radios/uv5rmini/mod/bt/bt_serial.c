/* bt/bt_serial.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). The serial pipe: KISS framing to and from the 440 MHz link (-D BLE_LINK) and the service's write handler.
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
#ifdef BLE_LINK
/* ---- phase 3: the pipe's other end is the radio ----
 * A KISS data frame written to ...0002 (FEND, a command byte whose low four bits are 0, up to
 * ML_MAX bytes, FEND) goes out on 440.850 as one data packet of the K6 link (mod/link.h: the
 * image's guarded transmitter, so only in a build --level 3 on image 6), and what the link
 * hears, a K6's data packet or its echo, comes back as a KISS frame notified on ...0003, 20
 * bytes a notification (once: an over carries its packet twice, and the copy heard second is
 * only counted, "again" on its line). One direction at a time: an over takes about four seconds.
 *
 * Frames written faster than that wait in a list of TXQ_N - 1, and an over takes with it what
 * waits when its packet before is out: up to LINK_MANY_PKTS packets on one carrier (mod/link.h),
 * so a program that cuts a message into several frames (Ragtime's plain KISS at 40 bytes a
 * frame) has it out in one or two overs. So that such a program's side can keep the list fed
 * and never overfilled, the radio says how it stands in a KISS frame of its own, command 6
 * (KISS's "set hardware", which is each TNC's to define), six bytes:
 *   'M', keyed (1 while an over is on the air), the list's free places, the last packet's
 *   number, the overs so far (low byte), how the last over ended (0 sent, 2 the channel stayed
 *   busy, 3 the image refused, 4 stopped)
 * when an over keys, when it ends, and in answer to a command 6 frame with 'M' written to it. */
#if MM_NEED_LEVEL >= 3
#define LINK_LEVEL_TEXT "3"
#else
#define LINK_LEVEL_TEXT "2"
#endif
#define KISS_FEND 0xC0u
#define KISS_FESC 0xDBu
#define TXQ_N 17u
static link_t L;
static int link_on;
static u8 kiss_b[ML_MAX], kiss_cmd;
static int kiss_n, kiss_st;                        /* 0 between frames, 1 the command byte next, 2 data, 3 escaped */
static u8 txq[TXQ_N][1 + ML_MAX];
static u32 txq_head, txq_tail;
static u32 n_kiss_in, n_kiss_bad, n_kiss_out, n_link_tx, n_link_dup, n_link_pkts;
static int status_asked, last_r;
#if MM_NEED_LEVEL >= 3
static link_tx_t X;
static u32 link_seq;
#endif

static void kiss_frame(void) {
  if ((kiss_cmd & 0x0Fu) == 6u && kiss_n >= 1 && kiss_st && kiss_b[0] == 'M') status_asked = 1;
  if ((kiss_cmd & 0x0Fu) || kiss_n < 1 || kiss_st == 0) return;   /* not data, or empty */
  if ((txq_head + 1u) % TXQ_N == txq_tail) {
    n_kiss_bad++;
    return;
  }
  txq[txq_head][0] = (u8)kiss_n;
  memcpy(txq[txq_head] + 1, kiss_b, (unsigned)kiss_n);
  txq_head = (txq_head + 1u) % TXQ_N;
  n_kiss_in++;
}

static void kiss_bytes(const u8 *d, int n) {
  for (int i = 0; i < n; i++) {
    u8 c = d[i];
    if (c == KISS_FEND) {
      if (kiss_st >= 2) kiss_frame();
      kiss_st = 1;
      kiss_n = 0;
    } else if (kiss_st == 1) {
      kiss_cmd = c;
      kiss_st = 2;
    } else if (kiss_st == 2 && c == KISS_FESC) {
      kiss_st = 3;
    } else if (kiss_st >= 2) {
      if (kiss_st == 3) c = c == 0xDCu ? KISS_FEND : c == 0xDDu ? KISS_FESC : c;
      kiss_st = 2;
      if (kiss_n < (int)ML_MAX) kiss_b[kiss_n++] = c;
      else { kiss_st = 0; n_kiss_bad++; }          /* longer than a packet holds: dropped whole */
    }
  }
}

/* a packet's data (cmd 0), or the link's state (cmd 6), to the other side as a KISS frame, in
 * notifications of 20 bytes */
static void kiss_out(u8 cmd, const u8 *d, int n) {
  u8 f[2 + 2 * ML_MAX + 1], r[23] = {0x1B, 5, 0};
  int k = 0;
  f[k++] = KISS_FEND;
  f[k++] = cmd;
  for (int i = 0; i < n; i++) {
    if (d[i] == KISS_FEND || d[i] == KISS_FESC) {
      f[k++] = KISS_FESC;
      f[k++] = d[i] == KISS_FEND ? 0xDCu : 0xDDu;
    } else {
      f[k++] = d[i];
    }
  }
  f[k++] = KISS_FEND;
  if (conn == 0xFFFFu || !(cccd & 1u)) return;
  for (int i = 0; i < k; i += 20) {
    int m = k - i > 20 ? 20 : k - i;
    memcpy(r + 3, f + i, (unsigned)m);
    l2cap_send(4, r, 3 + m);
  }
  if (!cmd) n_kiss_out++;
}

/* how the link stands, to the other side (the frame's six bytes: above) */
static void link_status(void) {
  u8 m[6] = {'M', 0, 0, 0, 0, 0};
#if MM_NEED_LEVEL >= 3
  m[1] = (u8)(X.st > LT_CLEAR);
  m[2] = (u8)((txq_tail + TXQ_N - txq_head - 1u) % TXQ_N);
  m[3] = (u8)link_seq;
#endif
  m[4] = (u8)n_link_tx;
  m[5] = (u8)-last_r;
  kiss_out(6, m, 6);
}

static int link_busy(void) {
#if MM_NEED_LEVEL >= 3
  if (X.st > LT_CLEAR) return 1;
#endif
  return link_on && L.rx.in_pkt;
}

/* the link's turn in the loop: an over's next step, or a look at the receiver */
static void link_run(void) {
  char t[64], *p;
  int way = 0;
  if (!link_on) return;
  if (status_asked) {
    status_asked = 0;
    link_status();
  }
#if MM_NEED_LEVEL >= 3
  if (X.st != LT_IDLE) {
    int was = X.st;
    /* keyed, what waits goes with this over (not before: an over the channel never lets
     * begin loses one frame, not two) */
    if (X.st > LT_CLEAR && txq_tail != txq_head &&
        link_tx_add(&X, ML_DATA, (int)((link_seq + 1u) & 0xFFu), txq[txq_tail] + 1, txq[txq_tail][0])) {
      link_seq++;
      txq_tail = (txq_tail + 1u) % TXQ_N;
    }
    if (!link_tx_step(A, &L, &X)) {
      n_link_tx++;
      n_link_pkts += (u32)X.pkts;
      last_r = X.r;
      p = mm_hex(mm_put(t, "ble link tx q="), link_seq & 0xFFu, 2);
      p = mm_int(mm_put(p, " r="), X.r);
      p = link_tx_bat(p, X.bat_idle, X.bat_tx);
      mm_int(mm_put(p, " n="), X.pkts);
      line(t);
      link_status();
    } else if (was == LT_CLEAR && X.st > LT_CLEAR) {
      link_status();
    }
  } else if (txq_tail != txq_head && !L.rx.in_pkt) {
    link_seq++;
    link_tx_begin(A, &X, ML_DATA, (int)(link_seq & 0xFFu), txq[txq_tail] + 1, txq[txq_tail][0], BLE_LINK_PA);
    link_tx_many(&X);
    txq_tail = (txq_tail + 1u) % TXQ_N;
  }
  if (!link_tx_listening(&X)) return;
#else
  if (txq_tail != txq_head) {                      /* no transmitter in this build: said, and dropped */
    txq_tail = (txq_tail + 1u) % TXQ_N;
    line("ble link tx none: built without the transmitter (--level 3, image 6)");
  }
#endif
  way = link_poll(A, &L);
  if (!way) return;
  /* an over carries its packet twice: the second copy heard is not passed on again */
  {
    static u16 last = 0xFFFFu;
    static u32 last_t;
    u16 id = (u16)(L.pkt[1] << 8 | L.pkt[2]);
    u32 now = now_ms();
    if (id == last && now - last_t < 2000u) {
      n_link_dup++;
      way = -way;
    } else {
      kiss_out(0, L.pkt + 4, L.pkt[3]);
    }
    last = id;
    last_t = now;
  }
  p = mm_put(t, "ble link rx ");
  *p++ = L.pkt[1] == ML_ECHO ? 'E' : L.pkt[1] == ML_DATA ? 'D' : '?';
  p = mm_hex(mm_put(p, " q="), L.pkt[2], 2);
  p = mm_hex(mm_put(p, " n="), L.pkt[3], 2);
  p = mm_int(mm_put(p, " r="), L.peak2 / 2);
  p = mm_int(mm_put(p, " w="), way < 0 ? -way : way);
  p = mm_int(mm_put(p, " out="), (int32_t)n_kiss_out);
  if (way < 0) p = mm_put(p, " again");
  line(t);
  L.peak2 = -400;
}
#endif

static void kiss_in(const u8 *d, int n) {          /* phase 2: back as it came */
  n_rx++;
  n_bytes += (u32)n;
#ifdef BLE_LINK
  kiss_bytes(d, n);                                /* phase 3: to the radio */
  show_soon();
  return;
#endif
  if (n > 20) n = 20;
  memcpy(echo, d, (unsigned)n);
  echo_len = (u8)n;
  if (cccd & 1u) {
    u8 r[23] = {0x1B, 5, 0};
    memcpy(r + 3, d, (unsigned)n);
    l2cap_send(4, r, 3 + n);
  }
  show_soon();
}

