/* bttx.c: the UV-5R Mini's Bluetooth radio as a 13 cm amateur CW transmitter, as a RAM module
 * (Jeff 2026-12-12 6:00 AM PT: "please work on transmit after you finish receive"; the limits he
 * agreed to: 2405.000 MHz only, the lowest power step, the Pluto receiving to check it, AG7EW in
 * Morse first and last on the same carrier, a short cap on every transmission).
 *
 * JieLi's controller (mod/ble.c's layer, built with -D BT_APP) does the radio. Its link layer
 * has a single-carrier sender of its own, ble_enter_dut_tx_mode (ll_vendor.c.o -> RF_ble.c.o
 * le_hw_send_single_carrier): param {channel 0-39, payload 0xF0 = carrier, length, flag}; it
 * calls bt_set_single_carrier (the modem's carrier-only bits and, in the rf record, one PLL word
 * a MHz from 2400 to 2480), opens a hardware slot of the link layer's own and starts it sending.
 * Key-up closes that slot (the layer's close, __ble_ops[3]). Power: the slot sends at the LE's
 * step from bt_max_pwr_set, which this module builds as 0 (-D BLE_TX_STEP=0): JieLi's lowest,
 * about -15.7 dBm.
 *
 * (-D BX_LL=0: the LE direct test mode instead, HCI 0x201E/0x201F, which needs -D BT_CTLR_MODE=5.
 * On the radio, 2026-12-12 runs mini-bttx-b/-c, it set the modem's carrier bits and nothing went
 * out: the test's hardware block (dut_le_hw_init) is set up after the link layer's, and the
 * two take the same interrupts and base registers.)
 *
 * Frequency: LE test channels sit on even MHz (2402 + 2k). The rf record's carrier table has
 * one entry a MHz (3 words: bank << 2, int << 20 | frac >> 4, 150), entry i = 2400 + i MHz; after
 * each key-down this module copies entry BX_MHZ - 2400 over the test channel's entry, so the
 * carrier moves to BX_MHZ if the controller reads the table each packet (the first run measures
 * where it lands, with the Pluto on 2404 and 2405).
 *
 * Keying: key-down = a new carrier slot, key-up = its close. The schedule, from the controller's
 * start: "bx armed", BX_ARM_MS quiet (the Pluto's capture starts), AG7EW, BX_CARRIER_MS of
 * carrier, AG7EW, end. Every key-down ends by BX_MAX_MS after the start whatever happens.
 *
 * Says: "bx armed MHz ch step", "bx on/off", "bx tab ENTRY w0 w1 w2" (the test channel's entry
 * before and after the copy), "bx end keys N on_ms M rc R".
 *
 *   python3 tools/mini_mod.py build mod/bttx.c --jl-lib btctrler.a --jl-lib cpu.a:p33.c.o \
 *     -o bttx.m5u
 *
 * On the radio (2026-12-12, run mini-bttx-e, Pluto 2405.000 MHz gain 40): the carrier came out on
 * 2405 MHz -0.8 kHz (-0.33 ppm), 24 dB over the Pluto's floor while the ID was keyed, nothing on
 * 2404 (the table copy moved it); the module ended on its own and the image was well after.
 * It is a burst carrier: 37-byte packets every 625 us (BX_FLAG 0).
 * SPDX-License-Identifier: MIT */
#define BT_APP
#define BT_NO_ADV                      /* no advertising: the radio is the test's */
#ifndef BLE_TX_STEP
#define BLE_TX_STEP 0                  /* JieLi's lowest step (ble.c's own default is 7) */
#endif
#include "ble.c"

#ifndef BX_MHZ
#define BX_MHZ 2405u                   /* 13 cm amateur (2390-2450 MHz in the US) */
#endif
#ifndef BX_CH
#define BX_CH 1u                       /* LE test channel 1 = 2404 MHz, moved to BX_MHZ */
#endif
#ifndef BX_ARM_MS
#define BX_ARM_MS 8000u
#endif
#ifndef BX_CARRIER_MS
#define BX_CARRIER_MS 5000u
#endif
#ifndef BX_UNIT_MS
#define BX_UNIT_MS 80u                 /* 15 wpm */
#endif
#ifndef BX_MAX_MS
#define BX_MAX_MS 40000u               /* nothing keyed past this from the start */
#endif
#ifndef BX_LL
#define BX_LL 1                        /* the link layer's own carrier (0: the LE direct test) */
#endif
#ifndef BX_FLAG
#define BX_FLAG 0u                     /* param[3] 1: FORMAT bit 13 as the direct test sets it; that
                                          slot never goes idle, and the layer's close waits for idle
                                          (ble_disable_wait_enable): run mini-bttx-d hung there */
#endif
#ifndef BX_REF_MS
#define BX_REF_MS 0u                   /* first: this long of plain BLE advertising (not connectable) */
#endif
#ifndef BX_ADV_MS
#define BX_ADV_MS 0u                   /* >0: in the carrier's place, this long of the layer's own
                                          non-connectable adverts with the three advertising
                                          channels' table entries moved to BX_MHZ (Jeff 12-12
                                          8:50 PM PT "Go for it": the Mini's packets to the Pluto) */
#endif
#ifndef BX_ADV_SPAN
#define BX_ADV_SPAN 3u                 /* entries copied each side of a channel's (as mod/btrx.c) */
#endif
#ifndef BX_IQ
#define BX_IQ 0                        /* 1: the carrier's time spent on the TX baseband's I/Q words
                                          (Jeff 12-12 10:55 PM PT: "I/Q receive, and transmit") */
#endif
#ifndef BX_IQ_SEG_MS
#define BX_IQ_SEG_MS 4000u
#endif
#ifndef BX_PATCH
#define BX_PATCH 1                     /* 0: leave the test channel's own entry (2402 + 2 BX_CH) */
#endif
#if BX_MHZ < 2400u || BX_MHZ > 2449u
#error "BX_MHZ: 13 cm amateur only, and the table's 2400-2480"
#endif
#if BLE_TX_STEP != 0
#error "bttx sends at the lowest step only (-D BLE_TX_STEP=0)"
#endif
#if BX_IQ && BX_ADV_MS
#error "BX_IQ and BX_ADV_MS both take the carrier's place"
#endif
#if BX_IQ
#undef BX_CARRIER_MS
#define BX_CARRIER_MS (5u * BX_IQ_SEG_MS)
#undef BX_MAX_MS
#define BX_MAX_MS 50000u
#endif
#if BX_ADV_MS && BX_REF_MS
#error "BX_ADV_MS: the adverts go on BX_MHZ only; BX_REF_MS's are on the real channels"
#endif
#if BX_ADV_MS > 15000u
#error "BX_ADV_MS: 15 s at most (the bench's short cap)"
#endif

int hci_le_controller_cmd_handler(uint16_t opcode, uint8_t *data, int len);
void *ble_enter_dut_tx_mode(void *param);   /* ll_vendor.c.o: the link layer's carrier slot */
extern void *const *__ble_ops;              /* RF_ble.c.o: init, destroy, open, close, ... */
static void *bx_hw;                         /* the open slot (struct ble_hw *) */
extern uint8_t rf[];                   /* JieLi's common_rf_param (RF.c.o) */
#define BX_TAB ((volatile uint32_t *)(rf + 56))   /* [243 x i32] after 56 bytes of fields */

static const char BX_CALL[] = "AG7EW";
static uint32_t bx_morse(char c) {     /* elements, first in bit 0 (1 = dah); count in bits 4..7 */
  switch (c) {
    case 'A': return 2u << 4 | 0x2u;
    case 'G': return 3u << 4 | 0x3u;
    case '7': return 5u << 4 | 0x03u;
    case 'E': return 1u << 4 | 0x0u;
    case 'W': return 3u << 4 | 0x6u;
    default: return 0;
  }
}

enum { BX_REF, BX_ARM, BX_ID1, BX_GAP1, BX_CAR, BX_GAP2, BX_ID2, BX_DONE };
static int bx_st, bx_keyed, bx_keys, bx_told, bx_mid;
static uint32_t bx_t0, bx_t, bx_on_t, bx_on_ms, bx_dur;
static uint32_t bx_letter, bx_elem, bx_code;
static int bx_rc_on, bx_rc_off;
#if BX_LL
static int bx_up_told;
#endif

static void bx_tab_say(const char *what, uint32_t e) {
  char t[96], *p = mm_put(t, what);
  p = mm_int(mm_put(p, " "), (int32_t)e);
  for (int i = 0; i < 3; i++) p = mm_hex(mm_put(p, " "), BX_TAB[3u * e + (uint32_t)i], 8);
  line(t);
}

#if BX_ADV_MS
/* The adverts on BX_MHZ: the entries around the three advertising channels' (2402, 2426, 2480)
 * take BX_MHZ's neighbourhood, as mod/btrx.c moves its receiver (the receiver reads entry f - 2,
 * the sender its own: BX_ADV_SPAN each side covers both); the table as found goes back after. */
static uint32_t bx_orig[243];
static int bx_adv_on, bx_adv_rc;
static void bx_adv_patch(void) {
  static const uint8_t ch[] = {
      2,
      26,
      80,
  };
  int e = (int)BX_MHZ - 2400;
  for (uint32_t k = 0; k < sizeof ch; k++)
    for (int o = -(int)BX_ADV_SPAN; o <= (int)BX_ADV_SPAN; o++) {
      int d = (int)ch[k] + o, f = e + o;
      if (d < 0 || d > 80 || f < 0 || f > 80) continue;
      for (uint32_t i = 0; i < 3u; i++) BX_TAB[3u * (uint32_t)d + i] = bx_orig[3u * (uint32_t)f + i];
    }
}
static void bx_adv(int on) {
  if (on == bx_adv_on) return;
  if (on) {
    for (uint32_t i = 0; i < 243u; i++) bx_orig[i] = BX_TAB[i];
    bx_adv_patch();
    bx_tab_say("bx adv tab", 2u);
    adv_start();                         /* ble.c's adverts: name, address, 100 ms */
    ll_hci_adv_enable(0);
    ll_hci_adv_set_params(160, 160, 3, 0, 0, 7, 0);   /* not connectable: nobody links on 13 cm */
    bx_adv_rc = ll_hci_adv_enable(1);
    char t[48];
    mm_int(mm_put(t, "bx adv on rc "), bx_adv_rc);
    line(t);
  } else {
    ll_hci_adv_enable(0);
    for (uint32_t i = 0; i < 243u; i++) BX_TAB[i] = bx_orig[i];
    line("bx adv off");
  }
  bx_adv_on = on;
}
#endif

#if BX_IQ
/* The TX baseband's I/Q words. JieLi's single carrier (analog.c.o bt_set_single_carrier) is a
 * constant on them: modem word 0x1CFC08 [9:0] = I, [19:10] = Q (10-bit two's complement, both
 * 0x300), 0x1CFC0C = 0; its TX DC trim (bttx_dctrim) sweeps the same fields -100..100. So the
 * carrier's amplitude and phase are the CPU's to write. Five segments of BX_IQ_SEG_MS while keyed,
 * each said "bx iq SEG": 0 JieLi's value; 1 I = Q = 0 (the carrier should go); 2 the pair turned
 * +16 steps a cycle (a line above the carrier at the write rate / 16); 3 turned the other way (a
 * line below: the sign proves an I/Q path, not just amplitude); 4 I = 256, Q = 0. The writes run in
 * 20 ms bursts from the poll, aiming at 32 a ms; "bx iq rate" says what they reached. */
#define BX_C08 (*(volatile uint32_t *)0x1CFC08u)
static const int16_t bx_sin16[16] = {0, 98, 181, 237, 256, 237, 181, 98, 0, -98, -181, -237, -256, -237, -181, -98};
static int bx_iq_seg = -1;
static uint32_t bx_iq_t, bx_iq_hi, bx_iq_lib, bx_iq_writes, bx_iq_ms, bx_iq_spin = 50u, bx_iq_k;
static void bx_iq_put(int32_t i, int32_t q) {
  BX_C08 = bx_iq_hi | ((uint32_t)i & 0x3FFu) | (((uint32_t)q & 0x3FFu) << 10);
}
static void bx_iq_rate_say(void) {
  char t[64], *p = mm_int(mm_put(t, "bx iq rate "), (int32_t)bx_iq_writes);
  p = mm_int(mm_put(p, " in "), (int32_t)bx_iq_ms);
  mm_int(mm_put(p, " ms spin "), (int32_t)bx_iq_spin);
  line(t);
}
static void bx_iq_poll(uint32_t now) {
  int seg = (int)((now - bx_iq_t) / BX_IQ_SEG_MS);
  if (seg > 4) seg = 4;
  if (seg != bx_iq_seg) {
    if (bx_iq_seg == 2 || bx_iq_seg == 3) bx_iq_rate_say();
    if (bx_iq_seg < 0) {
      bx_iq_lib = BX_C08;
      bx_iq_hi = bx_iq_lib & ~0xFFFFFu;
    }
    bx_iq_seg = seg;
    bx_iq_writes = bx_iq_ms = 0;
    char t[64], *p = mm_int(mm_put(t, "bx iq "), seg);
    mm_hex(mm_put(p, " c08 "), BX_C08, 8);
    line(t);
    if (seg == 0) BX_C08 = bx_iq_lib;
    if (seg == 1) bx_iq_put(0, 0);
    if (seg == 4) bx_iq_put(256, 0);
  }
  if (seg != 2 && seg != 3) return;
  uint32_t t0 = now_ms(), n = 0;
  while (now_ms() - t0 < 20u) {
    uint32_t k = bx_iq_k++ & 15u;
    int32_t c = bx_sin16[(k + 4u) & 15u], sn = bx_sin16[k];
    bx_iq_put(c, seg == 2 ? sn : -sn);
    n++;
    for (volatile uint32_t w = 0; w < bx_iq_spin; w++) {
    }
  }
  bx_iq_writes += n;
  bx_iq_ms += 20u;
  if (n > 32u * 20u + 20u) bx_iq_spin += bx_iq_spin / 8u + 1u;   /* toward 32 writes a ms */
  else if (n < 32u * 20u - 20u && bx_iq_spin > 1u) bx_iq_spin -= bx_iq_spin / 8u + 1u;
}
#endif

/* what the hardware holds while keyed: the LE baseband's test registers (__set_fixed_channel_index
   0x1C8020 = channel | 0x2000, 0x1C801C; le_test_frame_init 0x1C8008-0x1C8018; 0x1C8028/2C),
   dut_le_hw_init's 0x1C8000/0x1CFC80/84/BC, the modem's single-carrier word 0x1CFC08/0C, WL_CON */
static void bx_regs(const char *what) {
  static const uint32_t a[] = {
      0x1C8000u,
      0x1C8008u,
      0x1C800Cu,
      0x1C8010u,
      0x1C8014u,
      0x1C8018u,
      0x1C801Cu,
      0x1C8020u,
      0x1C8028u,
      0x1C802Cu,
      0x1CFC08u,
      0x1CFC0Cu,
      0x1CFC80u,
      0x1CFC84u,
      0x1CFCBCu,
      0x1F1800u,
  };
  char t[200], *p = mm_put(t, what);
  p = mm_int(mm_put(p, " isr "), (int32_t)isr_count);
  for (uint32_t i = 0; i < sizeof a / sizeof a[0]; i++) p = mm_hex(mm_put(p, " "), *(volatile uint32_t *)a[i], 8);
  line(t);
}

/* the slot's first words (ANCHOR, BITOFF, ADVIDX, FORMAT, OPTCNTL, ...) and its pointers */
static void bx_hw_say(void) {
  char t[200], *p = mm_hex(mm_put(t, "bx hw "), (uint32_t)(uintptr_t)bx_hw, 8);
  volatile uint16_t *b = bx_hw ? *(volatile uint16_t *volatile *)bx_hw : 0;
  p = mm_hex(mm_put(p, " b4 "), (uint32_t)(uintptr_t)b, 8);
  if (b && (uintptr_t)b < 0x40000u)
    for (int i = 0; i < 16; i++) p = mm_hex(mm_put(p, " "), b[i], 4);
  line(t);
}

static void bx_key(int on, uint32_t now) {
  if (on == bx_keyed) return;
  if (on) {
#if BX_LL
    uint8_t d[4] = {(uint8_t)BX_CH, 0xF0, 37, (uint8_t)BX_FLAG};
    bx_hw = ble_enter_dut_tx_mode(d);
    bx_rc_on = bx_hw != 0;
#else
    uint8_t d[3] = {(uint8_t)BX_CH, 37, 0xF0};
    bx_rc_on = hci_le_controller_cmd_handler(0x201E, d, 3);
#endif
#if BX_PATCH
    uint32_t c = 2u + 2u * BX_CH, e = BX_MHZ - 2400u;
    if (!bx_told) bx_tab_say("bx tab", c);
    for (uint32_t i = 0; i < 3u; i++) BX_TAB[3u * c + i] = BX_TAB[3u * e + i];
    if (!bx_told) bx_tab_say("bx tab", c);
#endif
    if (!bx_told) {
      bx_regs("bx regs on");
      bx_hw_say();
    }
    bx_told = 1;
    bx_keys++;
    bx_on_t = now;
  } else {
#if BX_LL
    if (!bx_up_told) {                   /* the hardware's busy word the close waits on (bit 1) */
      char t[48];
      mm_hex(mm_put(t, "bx up busy "), *(volatile uint32_t *)0x1C8038u, 8);
      line(t);
    }
    if (bx_hw) ((void (*)(void *))__ble_ops[3])(bx_hw);
    if (!bx_up_told) line("bx up closed");
    bx_up_told = 1;
    bx_rc_off = bx_hw != 0;
#else
    bx_rc_off = hci_le_controller_cmd_handler(0x201F, 0, 0);
#endif
    bx_on_ms += now - bx_on_t;
  }
  bx_keyed = on;
}

/* one Morse letter's elements in turn; returns 1 when the call is done */
static int bx_id(uint32_t now) {
  if (now - bx_t < bx_dur) return 0;
  bx_t = now;
  if (bx_keyed) {                        /* element done: a unit's gap, three after a letter */
    bx_key(0, now);
    bx_dur = (bx_elem < ((bx_code >> 4) & 15u) ? 1u : 3u) * BX_UNIT_MS;
    return 0;
  }
  if (bx_elem >= ((bx_code >> 4) & 15u)) {
    if (!BX_CALL[bx_letter]) return 1;
    bx_code = bx_morse(BX_CALL[bx_letter++]);
    bx_elem = 0;
  }
  bx_key(1, now);
  bx_dur = ((bx_code >> bx_elem) & 1u ? 3u : 1u) * BX_UNIT_MS;
  bx_elem++;
  return 0;
}

static void bx_id_start(uint32_t now) {
  bx_letter = 0;
  bx_elem = 0;
  bx_code = 0;
  bx_dur = 0;
  bx_t = now;
}

int bt_app_start(const mm_api_t *api) {
  char t[64], *p;
  (void)api;
  bx_t0 = now_ms();
  bx_st = BX_ARM;
#if BX_REF_MS
  adv_start();                           /* the BLE layer's own advertising, made not connectable */
  ll_hci_adv_enable(0);
  ll_hci_adv_set_params(160, 160, 3, 0, 0, 7, 0);
  adv_r = ll_hci_adv_enable(1);
  bx_st = BX_REF;
  line("bx ref adv");
#endif
  bx_regs("bx regs idle");
  p = mm_int(mm_put(t, "bx armed "), (int32_t)BX_MHZ);
  p = mm_int(mm_put(p, " ch "), (int32_t)BX_CH);
  p = mm_int(mm_put(p, " step "), (int32_t)BLE_TX_STEP);
  line(t);
  return 0;
}

int bt_app_poll(uint32_t now) {
  if (now - bx_t0 > BX_MAX_MS) {         /* the cap, whatever the schedule */
    bx_key(0, now);
#if BX_ADV_MS
    bx_adv(0);
#endif
    bx_st = BX_DONE;
  }
  switch (bx_st) {
    case BX_REF:
      if (now - bx_t0 >= BX_REF_MS) {
        ll_hci_adv_enable(0);
        line("bx ref off");
        bx_t0 = now;
        bx_st = BX_ARM;
      }
      return 0;
    case BX_ARM:
      if (now - bx_t0 >= BX_ARM_MS) {
        bx_id_start(now);
        bx_st = BX_ID1;
      }
      return 0;
    case BX_ID1:
      if (bx_id(now)) {
        bx_t = now;
        bx_st = BX_GAP1;
      }
      return 0;
    case BX_GAP1:
      if (now - bx_t >= 500u) {
#if BX_ADV_MS
        bx_adv(1);
#else
        bx_key(1, now);
#endif
        bx_t = now;
        bx_st = BX_CAR;
      }
      return 0;
    case BX_CAR:
#if BX_IQ
      if (bx_iq_seg < 0) bx_iq_t = now;
      bx_iq_poll(now);
#endif
#if BX_ADV_MS
      if (now - bx_t >= BX_ADV_MS) {
        bx_adv(0);
        bx_t = now;
        bx_st = BX_GAP2;
      }
      return 0;
#endif
      if (!bx_mid && now - bx_t >= 1000u) {
        bx_mid = 1;
        bx_regs("bx regs mid");
      }
      if (now - bx_t >= BX_CARRIER_MS) {
#if BX_IQ
        BX_C08 = bx_iq_lib;              /* JieLi's own value back before the slot closes */
        line("bx iq end");
#endif
        bx_key(0, now);
        bx_t = now;
        bx_st = BX_GAP2;
      }
      return 0;
    case BX_GAP2:
      if (now - bx_t >= 500u) {
        bx_id_start(now);
        bx_st = BX_ID2;
      }
      return 0;
    case BX_ID2:
      if (bx_id(now)) bx_st = BX_DONE;
      return 0;
    default:
      return 1;                          /* ends the module, rc 0 */
  }
}

void bt_app_end(void) {
  char t[96], *p;
  bx_key(0, now_ms());
#if BX_ADV_MS
  bx_adv(0);
#endif
  p = mm_int(mm_put(t, "bx end keys "), bx_keys);
  p = mm_int(mm_put(p, " on_ms "), (int32_t)bx_on_ms);
  p = mm_int(mm_put(p, " rc "), bx_rc_on);
  p = mm_int(mm_put(p, " "), bx_rc_off);
  line(t);
}
