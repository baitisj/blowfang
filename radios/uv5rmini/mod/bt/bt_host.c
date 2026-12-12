/* bt/bt_host.c: part of mod/ble.c, which #includes it at this point (one translation unit, so
 * the build is the same bytes as when this was all one file). The ATT server, the after-link logs, HCI events in, advertising watch, the crystal sweep.
 * Not built on its own: see docs/uv5rmini-bluetooth.md for where it goes next.
 * SPDX-License-Identifier: MIT */
static void att_in(const u8 *d, int n) {
  u8 r[23], v[20];
  if (n < 1) return;
  u8 op = d[0];
  u16 a = n >= 3 ? (u16)(d[1] | d[2] << 8) : 0, b = n >= 5 ? (u16)(d[3] | d[4] << 8) : 0;
  u16 ty = n >= 7 ? (u16)(d[5] | d[6] << 8) : 0;
  switch (op) {
    case 0x02:                                     /* exchange MTU: ours is the least */
      r[0] = 0x03; r[1] = 23; r[2] = 0;
      l2cap_send(4, r, 3);
      return;
    case 0x04: {                                   /* find information */
      int k = 2, fmt = 0;
      r[0] = 0x05;
      for (u16 h = a ? a : 1; h <= b && h <= 6; h++) {
        u16 t = att_type(h);
        int f = t ? 1 : 2;
        if (!fmt) fmt = f;
        if (f != fmt || k + (f == 1 ? 4 : 18) > 23) break;
        r[k] = (u8)h; r[k + 1] = 0;
        if (f == 1) { r[k + 2] = (u8)t; r[k + 3] = (u8)(t >> 8); k += 4; }
        else { memcpy(r + k + 2, kiss_uuid, 16); r[k + 2 + 12] = (u8)(h == 3 ? 2 : 3); k += 18; }
      }
      if (!fmt) { att_error(op, a, 0x0A); return; }
      r[1] = (u8)fmt;
      l2cap_send(4, r, k);
      return;
    }
    case 0x06:                                     /* find by type value: our service by UUID */
      if (ty == 0x2800 && n == 7 + 16 && !memcmp(d + 7, kiss_uuid, 16) && a <= 1 && b >= 1) {
        r[0] = 0x07; r[1] = 1; r[2] = 0; r[3] = 6; r[4] = 0;
        l2cap_send(4, r, 5);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x08:                                     /* read by type: characteristic declarations */
      if (n == 7 && ty == 0x2803)
        for (u16 h = a; h <= b && h <= 6; h++)
          if (att_type(h) == 0x2803) {
            r[0] = 0x09; r[1] = 21; r[2] = (u8)h; r[3] = 0;
            att_value(h, r + 4);
            l2cap_send(4, r, 23);
            return;
          }
      att_error(op, a, 0x0A);
      return;
    case 0x10:                                     /* read by group type: the one service */
      if (n == 7 && ty == 0x2800 && a <= 1 && b >= 1) {
        r[0] = 0x11; r[1] = 20; r[2] = 1; r[3] = 0; r[4] = 6; r[5] = 0;
        memcpy(r + 6, kiss_uuid, 16);
        l2cap_send(4, r, 22);
      } else {
        att_error(op, a, 0x0A);
      }
      return;
    case 0x0A: {                                   /* read */
      int k = att_value(a, v);
      if (k < 0) { att_error(op, a, 0x01); return; }
      r[0] = 0x0B;
      memcpy(r + 1, v, (unsigned)(k > 22 ? 22 : k));
      l2cap_send(4, r, 1 + (k > 22 ? 22 : k));
      return;
    }
    case 0x12: case 0x52:                          /* write, write without response */
      if (a == 3) kiss_in(d + 3, n - 3);
      else if (a == 6 && n >= 5) cccd = (u16)(d[3] | d[4] << 8);
      else if (op == 0x12) { att_error(op, a, a >= 1 && a <= 6 ? 0x03 : 0x01); return; }
      if (op == 0x12) { r[0] = 0x13; l2cap_send(4, r, 1); }
      return;
    case 0x1E:                                     /* a confirmation: nothing asked one */
      return;
    default:
      if (!(op & 0x40)) att_error(op, a, 0x06);   /* requests get "not supported" */
      return;
  }
}

/* the controller's last second or two (see il, tl, pl, cs above), times from the link's start */
static void log_say(void) {
  char t[100], *p;
  u32 n, i, k;
  p = mm_hex(mm_put(t, "ble fn "), (u32)(uintptr_t)&sys_timer_re_run, 8);   /* to place the addresses below */
  line(t);
  n = il_n < IL_N ? il_n : IL_N;
  for (k = 0; k < n; k += 8) {
    p = mm_put(t, "ble isr");
    for (i = k; i < n && i < k + 8; i++) {
      u32 e = (il_n - n + i) % IL_N;
      p = mm_int(mm_put(p, " "), (int32_t)(il[e].t - tr_t0));
      *p++ = il[e].f == 1 ? 'r' : il[e].f == 2 ? 'e' : il[e].f == 3 ? 'b' : '-';
      *p = 0;
    }
    line(t);
  }
  n = tl_n < TL_N ? tl_n : TL_N;
  for (i = 0; i < n; i++) {
    u32 e = (tl_n - n + i) % TL_N;
    p = mm_int(mm_put(t, "ble tm "), (int32_t)(tl[e].t - tr_t0));
    *p++ = ' ';
    *p++ = (char)tl[e].what;
    p = mm_int(mm_put(p, " id="), tl[e].id);
    p = mm_int(mm_put(p, " ms="), tl[e].ms);
    p = mm_int(mm_put(p, " i="), tl[e].isr);
    if (tl[e].what == 'F') p = mm_int(mm_put(p, " rr="), (int32_t)(tl[e].x - tr_t0));   /* its last restart */
    else p = mm_hex(mm_put(p, " x="), tl[e].x, 8);
    line(t);
  }
  for (i = 0; i < TN; i++)
    if (tm[i].f) {
      p = mm_int(mm_put(t, "ble tm live id="), (int32_t)i + 1);
      p = mm_int(mm_put(p, " ms="), (int32_t)tm[i].period);
      p = mm_int(mm_put(p, " rr isr="), (int32_t)tm[i].rr_isr);
      p = mm_int(mm_put(p, " loop="), (int32_t)tm[i].rr_loop);
      p = mm_int(mm_put(p, " due="), (int32_t)(tm[i].due - tr_t0));
      line(t);
    }
  n = pl_n < PL_N ? pl_n : PL_N;
  for (i = 0; i < n; i++) {
    u32 e = (pl_n - n + i) % PL_N;
    p = mm_int(mm_put(t, "ble post "), (int32_t)(pl[e].t - tr_t0));
    p = mm_hex(mm_put(p, " ty="), pl[e].ty, 8);
    p = mm_hex(mm_put(p, " a="), pl[e].a, 8);
    p = mm_hex(mm_put(p, " b="), pl[e].b, 8);
    p = mm_int(mm_put(p, " i="), pl[e].isr);
    line(t);
  }
  /* the block's words +16 to +58 at the last interrupts */
  n = il_n < 32u ? il_n : 32u;
  for (k = 0; k < n; k++) {
    char w[160];
    u32 e = (il_n - n + k) % IL_N;
    p = mm_int(mm_put(w, "ble st "), (int32_t)(il[e].t - tr_t0));
    *p++ = ' ';
    *p++ = il[e].f == 1 ? 'r' : il[e].f == 2 ? 'e' : il[e].f == 3 ? 'b' : '-';
    for (i = 0; i < LK_W; i++) p = mm_hex(mm_put(p, " "), il[e].s[i], 4);
    line(w);
  }
  /* packets passed on by the receive handler: time, flags, length, event, channel, level, first byte */
  n = rp_n < RP_N ? rp_n : RP_N;
  for (k = 0; k < n; k += 3) {
    p = mm_put(t, "ble rp");
    for (i = k; i < n && i < k + 3; i++) {
      u32 e = (rp_n - n + i) % RP_N;
      p = mm_int(mm_put(p, " "), rp[e].t);
      p = mm_hex(mm_put(p, ":"), rp[e].fl, 4);
      p = mm_hex(mm_put(p, ":"), rp[e].len, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].ev, 4);
      p = mm_hex(mm_put(p, ":"), rp[e].ch, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].lv, 2);
      p = mm_hex(mm_put(p, ":"), rp[e].op, 2);
    }
    line(t);
  }
  /* the link's packets by channel: channel, good, bad, the good ones' mean level */
  for (k = 0, i = 0, p = t; k < 40u; k++) {
    if (!ch_ok[k] && !ch_bad[k]) continue;
    if (!i) p = mm_put(t, "ble ch");
    p = mm_int(mm_put(p, " "), (int32_t)k);
    p = mm_int(mm_put(p, ":"), ch_ok[k]);
    p = mm_int(mm_put(p, ":"), ch_bad[k]);
    p = mm_hex(mm_put(p, ":"), ch_ok[k] ? ch_lv[k] / ch_ok[k] : 0u, 2);
    if (++i == 4u) { line(t); i = 0; }
  }
  if (i) line(t);
  n = ep_n < EP_N ? ep_n : EP_N;                   /* the event handler's calls: time, which, event */
  for (k = 0; k < n; k += 6) {
    p = mm_put(t, "ble ep");
    for (i = k; i < n && i < k + 6; i++) {
      u32 e = (ep_n - n + i) % EP_N;
      p = mm_int(mm_put(p, " "), ep[e].t);
      p = mm_int(mm_put(p, ":"), ep[e].a);
      p = mm_hex(mm_put(p, ":"), ep[e].ev, 4);
    }
    line(t);
  }
  if (hw_have) {                                   /* +16, +52, +88, +326, +350, +354, +356, +102 at the timer's end */
    p = mm_put(t, "ble hw");
    for (i = 0; i < 8; i++) p = mm_hex(mm_put(p, " "), hw_end[i], 4);
    line(t);
    hw_have = 0;
  }
  if (cs_have & 1) {                               /* the channel map in the link's record, at the start and the end */
    p = mm_put(t, "ble map");
    *p++ = ' ';
    for (i = 36; i < 41; i++) p = mm_hex(p, cs_a[i], 2);
    if (cs_have & 2) {
      *p++ = ' ';
      for (i = 36; i < 41; i++) p = mm_hex(p, cs_b[i], 2);
    }
    *p = 0;
    line(t);
  }
  p = mm_int(mm_put(t, "ble ll n="), (int32_t)ll_n);     /* the link layer's control PDUs, as they came */
  p = mm_int(mm_put(p, " hook="), (int32_t)ll_hooked);
  line(t);
  n = ll_n < LL_N ? ll_n : LL_N;
  for (k = 0; k < n; k++) {
    p = mm_int(mm_put(t, "ble ll +"), ll[k].t);
    p = mm_hex(mm_put(p, " n="), ll[k].n, 2);
    *p++ = ' ';
    for (i = 0; i < ll[k].n && i < 12u; i++) p = mm_hex(p, ll[k].d[i], 2);
    *p = 0;
    line(t);
  }
#ifdef BLE_SAY_CS                                    /* the record itself: it may hold the other side's address */
  for (k = 0; k < 4; k++) {
    const u8 *c = k < 2 ? cs_a : cs_b;
    if (!(cs_have & (k < 2 ? 1 : 2))) continue;
    p = mm_put(t, k < 2 ? "ble cs a" : "ble cs b");
    p = mm_hex(p, (k & 1) * 32u, 2);
    *p++ = ' ';
    for (i = 0; i < 32; i++) p = mm_hex(p, c[(k & 1) * 32 + i], 2);
    line(t);
  }
#endif
  cs_have = 0;
  lk_frozen = 0;
}

static void host_in(u8 type, const u8 *b, int n) {
#ifdef BT_APP_EVENT
  if (type == HCI_EVT && n >= 2 && BT_APP_EVENT(b, n)) return;   /* the module's own (mod/btrx.c) */
#endif
#ifdef BT_KBD
  if (type == HCI_EVT && n >= 2 && kbd_event(b, n)) return;   /* the keyboard's link, scan, rand */
#ifndef BT_SERIAL
  if (type == HCI_EVT) return;     /* no service, no link of its own: its traces stay out of the build */
#endif
#endif
  if (type == HCI_EVT && n >= 2) {
    if (b[0] == 0x3E && n >= 12 && b[2] == 0x03) {         /* LE connection update complete */
      if (b[3] == 0) {
        c_int = (u16)(b[6] | b[7] << 8);
        c_to = (u16)(b[10] | b[11] << 8);
        n_par++;
      }
      tr_event(b, n);
    } else if (b[0] == 0x3E && n >= 6 && b[2] == 0x01) {   /* LE connection complete */
      u16 h = (u16)(b[4] | (b[5] & 0x0F) << 8);
      if (b[3] == 0 && h != conn) {
        conn = h;
        gone = 0xFFFFu;
        cccd = 0;
        n_conn++;
        tr_n = tr_said = 0;
        tr_t0 = now_ms();
        conn_say = 1;
        par_due = BLE_SUP_MS ? tr_t0 + 1000u : 0;
        show_soon();
        if (n >= 20) {                                     /* its timing, as the other side set it */
          c_int = (u16)(b[14] | b[15] << 8);
          c_to = (u16)(b[18] | b[19] << 8);
        }
#ifdef BT_KBD
        tx_out = tx_k;                                     /* (the list is shared: tx_pump passes over the old link's) */
#else
        oq_head = oq_tail = 0;
        tx_out = 0;
#endif
        ll_n = 0;
        rp_n = ep_n = 0;
        hw_have = 0;
        lk_ok = lk_bad = lk_run = lk_run_max = 0;
        for (int i = 0; i < 40; i++) ch_ok[i] = ch_bad[i] = 0, ch_lv[i] = 0;
        lk_frozen = 0;
        for (int i = 0; i < TN; i++)                       /* the link's record: its supervision timer holds it */
          if (tm[i].f && tm[i].priv && tm[i].period == c_to * 10u) {
            u8 *rec = (u8 *)tm[i].priv;
            memcpy(cs_a, rec, sizeof cs_a);
            cs_have = 1;
#if !defined(BLE_HOST) && !defined(BLE_DRY)
            taps_on(rec, h);
#endif
          }
      }
      tr_event(b, n);
    } else if (b[0] == 0x13 && n >= 7) {                   /* completed packets: room with the controller again */
      int k = b[5] | b[6] << 8;
      tx_out = tx_out > k ? tx_out - k : 0;
      tr_event(b, n);
      tx_pump();
    } else if (b[0] == 0x05 && n >= 6) {                   /* disconnection complete */
      char t[144], *p;
      tr_event(b, n);
      conn = 0xFFFFu;
      gone = (u16)(b[3] | (b[4] & 0x0F) << 8);
      n_disc++;
      lk_frozen = 1;
      lk_ent = 0;                                          /* the block is the controller's again */
#ifdef BT_KBD
      tx_out = tx_k;
#else
      oq_head = oq_tail = 0;                               /* what still waited has nowhere to go */
      tx_out = 0;
#endif
      conn_told();
      say_state("ble disc");
      p = mm_hex(mm_put(t, "ble why "), b[5], 2);          /* 08 lost, 13 the other side ended it */
      p = mm_hex(mm_put(p, " link "), (u32)(b[3] | b[4] << 8), 4);
      p = mm_int(mm_put(p, " after "), (int32_t)(now_ms() - tr_t0));
      p = mm_int(mm_put(p, " int="), c_int);               /* units of 1.25 ms */
      p = mm_int(mm_put(p, " to="), c_to);                 /* units of 10 ms */
      p = mm_int(mm_put(p, " gap="), (int32_t)gaps);
      p = mm_int(mm_put(p, " rx="), (int32_t)lk_ok);        /* packets received whole, received bad, most bad in a row */
      p = mm_int(mm_put(p, " bad="), (int32_t)lk_bad);
      p = mm_int(mm_put(p, " run="), (int32_t)lk_run_max);
      p = mm_int(mm_put(p, " par="), (int32_t)n_par);       /* parameter updates the controller reported */
      p = mm_int(mm_put(p, " oq="), (int32_t)oq_peak);      /* most that waited to be sent; lost for want of room */
      p = mm_int(mm_put(p, " lost="), (int32_t)oq_lost);
      line(t);
      say_irq(icfg_get());
      tr_say();
      log_say();
      show();
      adv_due = now_ms() + 300u;                            /* visible again, once the link is cleared away */
    } else if (conn != 0xFFFFu) {
      tr_event(b, n);
    }
#ifdef BT_KBD
  } else if (type == HCI_ACL && n >= 4 && kbd_h != 0xFFFFu && (u16)(b[0] | (b[1] & 0x0F) << 8) == kbd_h &&
             ((b[1] & 0x30) == 0x10 || n < 8 || (u16)(b[4] | b[5] << 8) + 8 > n)) {
    kbd_frag(b, n);                                        /* the keyboard's, in pieces */
#endif
  } else if (type == HCI_ACL && n >= 8) {
    u16 len = (u16)(b[4] | b[5] << 8), cid = (u16)(b[6] | b[7] << 8);
    u16 from = (u16)(b[0] | (b[1] & 0x0F) << 8);
    if ((b[1] & 0x30) == 0x10 || len + 8 > n) return;      /* a continuation, or cut short */
#ifdef BT_KBD
    if (from == kbd_h) {
      kbd_acl(cid, b + 8, len);
      return;
    }
#ifndef BT_SERIAL
    return;                                                /* (no service here: nobody else's) */
#endif
#endif
    if (from != conn) {                                    /* data on a link nobody announced */
      /* ...or on the link that has just ended: its last request came up 0.7 s after the end
       * (2026-12-07), was taken for a new link, and advertising never started again */
      if (from == gone) return;
      conn = from;
      cccd = 0;
      n_conn++;
      tr_n = tr_said = 0;
      tr_t0 = now_ms();
      conn_say = 2;
      show_soon();
    }
    if (cid == 4) {
      tr_add(0, b + 8, len);
      att_in(b + 8, len);
    } else if (cid == 6 && len >= 1 && b[8] == 0x01) {     /* pairing request: not supported */
      u8 r[2] = {0x05, 0x05};
      l2cap_send(6, r, 2);
    } else if (cid == 5 && len >= 2 && b[8] == 0x13) {    /* the answer to the parameter request */
      tr_add(0, b + 8, len);
    } else if (cid == 5 && len >= 2 && b[8] != 0x01 && b[8] != 0x15) {
      u8 r[6] = {0x01, b[9], 2, 0, 0, 0};                  /* a signalling request: rejected */
      l2cap_send(5, r, 6);
    }
  }
}

/* a second into a link: the connection parameter update request (interval 30 to 50 ms, no
 * latency, the longer timeout). The other side answers on the same channel (13, result 0:
 * taken) and its controller then changes the link's timing at an instant. */
static void par_ask(u32 now) {
  static const u8 r[12] = {0x12, 0x01, 8, 0, 24, 0, 40, 0, 0, 0,
                           (u8)(BLE_SUP_MS / 10), (u8)(BLE_SUP_MS / 10 >> 8)};
  if (!par_due || conn == 0xFFFFu || (int32_t)(now - par_due) < 0) return;
  par_due = 0;
  l2cap_send(5, r, 12);
}

static void host_poll(void) {
  while (in_tail != in_head) {
    host_in(in[in_tail].type, in[in_tail].b, in[in_tail].len);
    in_tail = (in_tail + 1) % IN_N;
  }
  if (in_keep_full) {
    host_in(in_keep.type, in_keep.b, in_keep.len);
    in_keep_full = 0;
  }
}

/* "ble conn" at the link's end, with everything else about it. Nothing is said on the cable
 * while a link is up: a line holds the loop a millisecond a character, the controller's task
 * with it, and its seven receive buffers are full a third of a second later; from then on no
 * packet restarts the link's supervision timer. BlueZ asks for a timeout of 420 ms, and the
 * ten second state lines with the ATT trace behind them took a second or two: on the radio
 * (2026-12-07) the first link of a run ended right behind those lines, 11 s old. */
static void conn_told(void) {
  if (!conn_say) return;
  say_state(conn_say == 2 ? "ble conn data" : "ble conn");
  conn_say = 0;
}

/* Advertising again after a link, and whenever the controller has gone silent with no link:
 * while it advertises its interrupt comes several times a second. */
static void adv_watch(u32 now) {
  char t[48], *p;
  int again = 0;
#if !defined(BT_SERIAL) || defined(BT_NO_ADV)
  (void)now, (void)t, (void)p, (void)again;
  return;                                          /* (no advertising without the service) */
#endif
  if (phase != 1 || conn != 0xFFFFu) {
    adv_isr = isr_count;
    adv_t = now;
    return;
  }
#if BLE_OSC_SWEEP
  {                                                /* the crystal sweep: the next value, said in the advertising data */
    static u32 osc_t;
    if (!osc_t) osc_t = now;
    if (BLE_LIVE && now - osc_t >= BLE_OSC_SWEEP) {
      osc_t = now;
      osc_want = (osc_want + 1) & 15;
      osc_caps((u32)osc_want);
      ll_hci_adv_enable(0);
      adv_start();
      adv_t = now;
      p = mm_int(mm_put(t, "ble osc cap="), osc_want);
      line(t);
      return;
    }
  }
#endif
  if (adv_due && (int32_t)(now - adv_due) >= 0) again = 1;
  if (isr_count != adv_isr) {
    adv_isr = isr_count;
    adv_t = now;
  } else if (BLE_LIVE && !adv_due && now - adv_t >= 2000u) {
    again = 2;                                     /* (only the real controller interrupts) */
  }
  if (!again) return;
  adv_due = 0;
  adv_t = now;
  ll_hci_adv_enable(0);
  adv_start();
  n_readv++;
  p = mm_int(mm_put(t, "ble adv again "), again);
  p = mm_int(mm_put(p, " r="), adv_r);
  p = mm_int(mm_put(p, " n="), (int32_t)n_readv);
  line(t);
  if (again == 2 && !silent_said) {                /* silent after a restart: what the controller did, once */
    silent_said = 1;
    say_irq(icfg_get());
    log_say();
  }
}

