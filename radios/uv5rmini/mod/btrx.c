/* btrx.c: the UV-5R Mini's Bluetooth receiver moved to 2405 MHz, as a RAM module: does it hear
 * the Pluto's marker there? (Jeff 2026-12-12 12:02 AM PT, PR 477's 13 cm receiver plan; the
 * Pluto's marker on 2405.000 MHz at gain -30 is his OK of 13:54Z.) Receive only: nothing is sent.
 *
 * The link layer scans (passive, window = interval: it listens all the time) on the three
 * advertising channels. Their PLL words come from the rf record's table (JieLi analog.c.o
 * bta_pll_config_init: one entry a MHz from 2400 to 2480, 3 words, the table's address in
 * 0x1CFC88), so this module copies the entry for BR_MHZ over the entries for 2402, 2426 and 2480:
 * the scan then listens on BR_MHZ whichever channel it is on. Every pass of the loop it asks the
 * layer's own level reading (analog_ble.c.o ble_analog_get_rssi: 21 - gain - agc_dbm_tlb[agc],
 * from the slot's hardware words RSSI2/RSSI3) and says, each second, its mean, least and most.
 * (Run mini-bt2405-e: the modem's word 0x1CFD8C stood still while the scan ran.) The slot's words
 * sit in the layer's block (RF_ble.c.o le_hw_init): its base in 0x1CFC84, then 36 bytes, then
 * 28 a slot record (the slot base is that +64 with one slot: bttx saw it there).
 *
 * Says: "br tab ENTRY w0 w1 w2" (before and after the copy), "br scan rc", "br s=SEC n=READS
 * dbm=MEAN/MIN/MAX (tenths for the mean) r2=LAST adv=REPORTS ag=BR_NAME'S [agdbm=MEAN/MIN/MAX]",
 * "br end adv= ag= drop=". The reports' RSSI is the layer's own reading on a packet it decoded:
 * the Pluto's BLE-style packets on BR_MHZ (pluto_bench.py adv) show the receiver there.
 *
 *   python3 tools/mini_mod.py build mod/btrx.c --jl-lib btctrler.a --jl-lib cpu.a:p33.c.o \
 *     -o btrx.m5u
 * SPDX-License-Identifier: MIT */
#define BT_APP
#define BT_NO_ADV                      /* no advertising: the radio listens only */
#define BT_LE_ROLES (2 | 4 | 8)        /* + LE_SCAN */
#define BT_APP_EVENT br_event          /* the scan's advertising reports come here (bt/bt_host.c) */
static int br_event(const unsigned char *b, int n);
#include "ble.c"

void ll_hci_scan_set_params(u8 type, u16 interval, u16 window);
int ll_hci_scan_enable(u8 enable, u8 filter_duplicates);

#ifndef BR_MHZ
#define BR_MHZ 2405u
#endif
#ifndef BR_MS
#define BR_MS 200000u                  /* how long it listens */
#endif
#ifndef BR_START_MS
#define BR_START_MS 2000u
#endif
#ifndef BR_PATCH
#define BR_PATCH 1                     /* 0: listen on the real advertising channels */
#endif
#ifndef BR_SPAN
#define BR_SPAN 3u                     /* entries copied each side of the channel's (a low-IF receiver's LO
                                        * reads a neighbour: mini-btpkt-a heard the real channels with 0) */
#endif
#ifndef BR_STEPS
#define BR_STEPS 0                     /* 1: map the receiver's tuning on the real channels (no BR_PATCH) */
#endif
#ifndef BR_UNPATCH_S
#define BR_UNPATCH_S 0                 /* this second on, the table as found (the real channels): 0 never */
#endif
#ifndef BR_GRAB_MS
#define BR_GRAB_MS 15000u              /* a raw grab of the modem's RX ADC DMA this often (0: none) */
#endif
#ifndef BR_GRAB_WORDS
#define BR_GRAB_WORDS 512u
#endif
#ifndef BR_GRAB_STATS
#define BR_GRAB_STATS 0                /* 1: each grab said as one line of statistics, not in hex */
#endif
#ifndef BR_PREPV
#define BR_PREPV 0                     /* 1: the set-up bits one by one, 16 variants (btrx_dctrim's steps) */
#endif
#ifndef BR_PREPV_FIX
#define BR_PREPV_FIX -1                /* 0-15: BR_PREPV's one variant every time */
#endif
#ifndef BR_GRAB_TRIG
#define BR_GRAB_TRIG 0                 /* with BR_GRAB_STATS: a grab whose max - min passes this also in hex */
#endif
#ifndef BR_HEX_PER
#define BR_HEX_PER 16u                 /* words a "brw" line (a cable line holds 206 characters: 32 lost 10) */
#endif
#ifndef BR_SPEC
#define BR_SPEC 0                      /* 1: each grab an FFT on the radio, the mean dB a bin said ("brf");
                                          keep BR_GRAB_MS >= 1000: grabs every 100 ms stopped the scan */
#endif
#ifndef BR_SPEC_S
#define BR_SPEC_S 4u                   /* a spectrum said every this many seconds (and at a sweep step) */
#endif
#ifndef BR_SPEC_MODE
#define BR_SPEC_MODE 1u                /* the tap mode BR_SPEC grabs (1: the quieter of the two) */
#endif
#ifndef BR_PREP
#define BR_PREP 1                      /* the probe's DMA set-up bits (btsdrprobe), put back after */
#endif
#if BR_SPEC && (BR_GRAB_WORDS != 512u || BR_GRAB_STATS)
#error "BR_SPEC: 512-word grabs (one FFT), no BR_GRAB_STATS"
#endif
#if BR_MHZ < 2400u || BR_MHZ > 2480u
#error "BR_MHZ: the table holds 2400-2480"
#endif

extern uint8_t rf[];                   /* JieLi's common_rf_param (RF.c.o) */
#define BR_TAB ((volatile uint32_t *)(rf + 56))   /* [243 x i32] after 56 bytes of fields */
signed char ble_analog_get_rssi(void *frame);    /* analog_ble.c.o */
extern const int config_btctler_le_hw_nums;

static uint32_t br_t0, br_sec_t;
static int br_on, br_sec;
static uint32_t br_n;
static int32_t br_sum, br_min, br_max;
static uint16_t br_r2;
static volatile uint8_t *br_frame;
#if BR_GRAB_MS
/* The modem's RX ADC DMA (PR 477's btsdrprobe: 0x1CFCB4 = words << 16 | tap mode, 0x1CFCB8 the
 * destination; done when the count clears): a burst of raw words while the scan listens, said in
 * hex for an offline look (BR_HEX_PER a line). Modes 0 and 1 in turn.
 * Each word is one complex sample at 6.000 MS/s: I in bits 15-0, Q in bits 31-16, both signed
 * (run mini-btcw-a: a CW carrier sat at +1.5 MHz with the table's 2402 entry and moved 1 kHz a kHz
 * of retune; modes 0 and 1 both carry it, mode 1 with less noise). */
#define BR_B4 (*(volatile uint32_t *)0x1CFCB4u)
#define BR_B8 (*(volatile uint32_t *)0x1CFCB8u)
static uint32_t br_buf[BR_GRAB_WORDS];
static uint32_t br_grab_t;
static int br_grabs;
#if BR_SPEC
/* The spectrum on the radio (the 13 cm band scope's first step): a grab's mean taken out, Hann
 * window and scale (iqpan_core.h, as SURF's I/Q pan), a 512-point FFT (11.7 kHz a bin), each
 * bin's level in eighths of a dB summed until said. */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"   /* (the pan's screen parts, not used here) */
#include "iqpan_core.h"
#pragma clang diagnostic pop
static int32_t br_fx[2u * IQ_N];
static int32_t br_acc[IQ_N];
static int br_acc_n, br_spec_tab, br_spec_no;
static uint32_t br_spec_mode = BR_SPEC_MODE;
static uint32_t br_spec_hold;          /* no grabs taken until then (a sweep step settling) */
static void br_spec_reset(uint32_t hold_ms) {
  for (uint32_t k = 0; k < IQ_N; k++) br_acc[k] = 0;
  br_acc_n = 0;
  br_spec_hold = now_ms() + hold_ms;
}
static void br_spec_take(void) {
  int32_t si = 0, sq = 0, mi, mq;
  if ((int32_t)(now_ms() - br_spec_hold) < 0) return;
  if (!br_spec_tab) {
    iq_tables();
    br_spec_tab = 1;
  }
  for (uint32_t n = 0; n < IQ_N; n++) {
    int32_t i = (int16_t)(br_buf[n] & 0xFFFFu), q = (int16_t)(br_buf[n] >> 16);
    br_fx[2u * n] = i;
    br_fx[2u * n + 1u] = q;
    si += i;
    sq += q;
  }
  int sh = iq_prep(br_fx, br_fx, si / (int32_t)IQ_N, sq / (int32_t)IQ_N, &mi, &mq);
  iq_fft_sw(br_fx);
  for (uint32_t k = 0; k < IQ_N; k++) br_acc[k] += iq_db8(br_fx[2u * k], br_fx[2u * k + 1u], sh);
  br_acc_n++;
}
/* "brf N s= khz= n= base=" then 8 lines "brf N L" of 64 bins in hex bytes, half a dB each over
 * base (eighths of a dB, the lowest bin): lowest frequency first, -3 MHz .. +3 MHz - 1 bin */
static void br_spec_say(int32_t khz) {
  char t[200], *p;
  int32_t n = br_acc_n ? br_acc_n : 1, base = 0x7FFFFFFF;
  for (uint32_t k = 0; k < IQ_N; k++)
    if (br_acc[k] / n < base) base = br_acc[k] / n;
  p = mm_int(mm_put(t, "brf "), br_spec_no);
  p = mm_int(mm_put(p, " s="), br_sec);
  p = mm_int(mm_put(p, " khz="), khz);
  p = mm_int(mm_put(p, " n="), br_acc_n);
  mm_int(mm_put(p, " base="), base);
  line(t);
  for (uint32_t l = 0; l < IQ_N / 64u; l++) {
    p = mm_int(mm_put(mm_int(mm_put(t, "brf "), br_spec_no), " "), (int32_t)l);
    *p++ = ' ';
    for (uint32_t j = 0; j < 64u; j++) {
      uint32_t k = (l * 64u + j + IQ_N / 2u) % IQ_N;
      int32_t v = (br_acc[k] / n - base) / 4;
      if (v > 255) v = 255;
      p = mm_hex(p, (uint32_t)v, 2);
    }
    *p = 0;
    line(t);
  }
  br_spec_no++;
  br_spec_reset(0);
}
#ifndef BR_GAIN
#define BR_GAIN 0                      /* 1: gain tests, the tap's 16 modes then the AGC table's gain field */
#endif
#if BR_GAIN
/* Where is more gain? From BR_GAIN_T0 s: the tap's modes 0-15, BR_GAIN_MS_S s each (btsdrprobe saw
 * modes 8-12 scaled by 2 a step); then the AGC table (btagc.c.o's agc_tlb, written from its last
 * entry down through 0x1CFD98/9C, as btagc_ram_init) with the gain field [19:16] of its last 30
 * entries (AGC indices 0-29: 0x0..0xB, 0xB from index 11 on; the LE receiver sits at index 19) raised
 * to 0xB..0xF, BR_GAIN_TB_S s each; then JieLi's own table again (btagc_ram_init). Each change says
 * "br gain"; a spectrum's khz= is 1000 + mode, 2000 + field, 3000 back. */
#ifndef BR_GAIN_T0
#define BR_GAIN_T0 24
#endif
#ifndef BR_GAIN_MS_S
#define BR_GAIN_MS_S 4
#endif
#ifndef BR_GAIN_TB_S
#define BR_GAIN_TB_S 8
#endif
#if BR_GAIN_T0 % BR_SPEC_S || BR_GAIN_MS_S % BR_SPEC_S || BR_GAIN_TB_S % BR_SPEC_S
#error "BR_GAIN: its times multiples of BR_SPEC_S"
#endif
void btagc_ram_init(void);             /* btagc.c.o */
static const uint32_t br_agc_tlb[64][2] = {   /* agc_tlb (btagc.c.o), {low word, high word} */
    {0x0000001fu, 0x00000000u},
    {0x000007e0u, 0x00000000u},
    {0xfffff800u, 0x0000ffffu},
    {0x89248207u, 0x00002ca2u},
    {0x85144103u, 0x00001c61u},
    {0x82041040u, 0x00000c20u},
    {0x0003ffbeu, 0x00000000u},
    {0x3befaeb9u, 0x0000f7cfu},
    {0x37df6db5u, 0x0000e78eu},
    {0x33cf2cb1u, 0x0000d74du},
    {0x08208208u, 0x00002082u},
    {0x08208208u, 0x00002082u},
    {0x08208208u, 0x00002082u},
    {0x08208208u, 0x00002082u},
    {0x08208208u, 0x00002082u},
    {0x86186184u, 0x00002061u},
    {0x04082082u, 0x00001041u},
    {0x82082041u, 0x00000820u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c6144u, 0x00001c71u},
    {0x85103087u, 0x00000c71u},
    {0x031c6144u, 0x00001851u},
    {0x40000000u, 0x00000c20u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0xc71c71c7u, 0x00001c71u},
    {0x45145144u, 0x00001c51u},
    {0x04082082u, 0x00001041u},
    {0x82040000u, 0x00000820u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2b4fa0u, 0x00000000u},
    {0x1c2a4fa0u, 0x00000000u},
    {0x1c294fa0u, 0x00000000u},
    {0x1c284fa0u, 0x00000000u},
    {0x1c274fa3u, 0x00000000u},
    {0x1c264ea5u, 0x00000000u},
    {0x1c254da7u, 0x00000000u},
    {0x1c244ca9u, 0x00000000u},
    {0x1c234babu, 0x00000000u},
    {0x1c224aadu, 0x00000000u},
    {0x1c2149afu, 0x00000000u},
    {0x1c2048b1u, 0x00000000u},
};
#define BR_D50 (*(volatile uint32_t *)0x1CFD50u)
#define BR_D98 (*(volatile uint32_t *)0x1CFD98u)
#define BR_D9C (*(volatile uint32_t *)0x1CFD9Cu)
static void br_agc_write(uint32_t field) {
  BR_D50 = BR_D50 | 64u;               /* (as btagc_init around the table) */
  BR_D98 = 0;
  for (int e = 63; e >= 0; e--) {
    uint32_t lo = br_agc_tlb[e][0];
    if (e >= 34 && ((lo >> 16) & 15u) == 11u) lo = (lo & ~0xF0000u) | (field & 15u) << 16;
    BR_D9C = lo;
    BR_D9C = br_agc_tlb[e][1];
  }
  BR_D50 = BR_D50 & ~64u;
}
static int br_gain_code = 0;
static int br_gain_poll(void) {        /* each second: the step for this second, said when it changes */
  int c = 0, s = br_sec - BR_GAIN_T0;
  if (s >= 0 && s < 16 * BR_GAIN_MS_S)
    c = 1000 + s / BR_GAIN_MS_S;
  else if (s >= 16 * BR_GAIN_MS_S && s < 16 * BR_GAIN_MS_S + 5 * BR_GAIN_TB_S)
    c = 2011 + (s - 16 * BR_GAIN_MS_S) / BR_GAIN_TB_S;
  else if (s >= 0)
    c = 3000;
  if (c != br_gain_code) {
    char t[48], *p;
    br_gain_code = c;
    if (c >= 1000 && c < 2000) br_spec_mode = (uint32_t)(c - 1000);
    else br_spec_mode = BR_SPEC_MODE;
    if (c >= 2000 && c < 3000) br_agc_write((uint32_t)(c - 2000));
    if (c == 3000) {
      BR_D50 = BR_D50 | 64u;
      btagc_ram_init();
      BR_D50 = BR_D50 & ~64u;
    }
    p = mm_int(mm_put(t, "br gain "), c);
    mm_hex(mm_put(p, " d8c "), *(volatile uint32_t *)0x1CFD8Cu, 8);
    line(t);
    br_spec_reset(300u);
  }
  return c;
}
#endif
#endif
static void br_grab(void) {
  char t[300], *p;
#if BR_SPEC
  uint32_t mode = br_spec_mode, spin = 0;
#else
  uint32_t mode = (uint32_t)br_grabs & 1u, spin = 0;
#endif
#if BR_PREP
  volatile uint32_t *m00 = (volatile uint32_t *)0x1CFC00u, *m7c = (volatile uint32_t *)0x1CFC7Cu,
                    *ma0 = (volatile uint32_t *)0x1CFCA0u;
  uint32_t s00 = *m00, s7c = *m7c, sa0 = *ma0;
#if BR_PREPV
  /* each of btrx_dctrim's set-up steps on or off in turn (two grabs, I then Q, a variant) */
#if BR_PREPV_FIX >= 0
  uint32_t v = (uint32_t)BR_PREPV_FIX;
#else
  uint32_t v = ((uint32_t)br_grabs >> 1) & 15u;
#endif
  if (v & 1u) *m7c = *m7c | 0x02u;
  if (v & 2u) *m7c = *m7c | 0x10u;
  if (v & 4u) *ma0 = sa0 | 0x10000u;
  if (v & 8u) *m00 = s00 & ~0x0C000000u;
#else
  *m7c = s7c | 0x12u;
  *ma0 = sa0 | 0x10000u;
  *m00 = s00 & ~0x0C000000u;
#endif
#endif
  for (uint32_t i = 0; i < BR_GRAB_WORDS; i++) br_buf[i] = 0;
  uint32_t t0 = now_ms();
  BR_B8 = (uint32_t)(uintptr_t)br_buf;
  BR_B4 = BR_GRAB_WORDS << 16 | mode;
  while (BR_B4 > 0xFFFFu && ++spin < 2000000u) {
  }
  uint32_t dt = now_ms() - t0, left = BR_B4;
#if BR_PREP
  *m00 = s00;
  *m7c = s7c;
  *ma0 = sa0;
#endif
#if BR_SPEC
  (void)t;
  (void)p;
  (void)dt;
  (void)left;
  br_spec_take();
  br_grabs++;
  return;
#endif
  p = mm_int(mm_put(t, "br grab "), br_grabs);
  p = mm_int(mm_put(p, " s="), br_sec);
  p = mm_int(mm_put(p, " mode "), (int32_t)mode);
  p = mm_int(mm_put(p, " ms "), (int32_t)dt);
  p = mm_hex(mm_put(p, " b4 "), left, 8);
#if BR_GRAB_STATS
  {
    /* the words' 16-bit halves as samples: mean, mean absolute deviation, min, max */
    int32_t sum = 0, mn = 32767, mx = -32768, z = 0;
    for (uint32_t i = 0; i < BR_GRAB_WORDS; i++) {
      int32_t a = (int16_t)(br_buf[i] & 0xFFFFu), b = (int16_t)(br_buf[i] >> 16);
      if (BR_GRAB_TRIG && br_buf[i] == 0u) {   /* a word the DMA never wrote */
        z++;
        continue;
      }
      sum += a + b;
      if (a < mn) mn = a;
      if (b < mn) mn = b;
      if (a > mx) mx = a;
      if (b > mx) mx = b;
    }
    int32_t used = (int32_t)BR_GRAB_WORDS - z;
    if (used < 1) used = 1;
    int32_t mean = sum / (2 * used), dev = 0;
    for (uint32_t i = 0; i < BR_GRAB_WORDS; i++) {
      if (BR_GRAB_TRIG && br_buf[i] == 0u) continue;
      int32_t a = (int16_t)(br_buf[i] & 0xFFFFu) - mean, b = (int16_t)(br_buf[i] >> 16) - mean;
      dev += (a < 0 ? -a : a) + (b < 0 ? -b : b);
    }
#if BR_PREPV
#if BR_PREPV_FIX >= 0
    p = mm_int(mm_put(p, " v"), BR_PREPV_FIX);
#else
    p = mm_int(mm_put(p, " v"), (int32_t)(((uint32_t)br_grabs >> 1) & 15u));
#endif
#endif
    p = mm_int(mm_put(p, " mean "), mean);
    p = mm_int(mm_put(p, " mad10 "), dev * 10 / (2 * used));
#if BR_GRAB_TRIG
    p = mm_int(mm_put(p, " z "), z);
#endif
    p = mm_int(mm_put(p, " min "), mn);
    p = mm_int(mm_put(p, " max "), mx);
    line(t);
#if BR_GRAB_TRIG
    if (mx - mn > BR_GRAB_TRIG) {
      for (uint32_t i = 0; i < BR_GRAB_WORDS; i += BR_HEX_PER) {
        p = mm_hex(mm_put(t, "brw "), i, 3);
        for (uint32_t k = 0; k < BR_HEX_PER; k++) p = mm_hex(mm_put(p, " "), br_buf[i + k], 8);
        line(t);
      }
    }
#endif
  }
#else
  line(t);
  for (uint32_t i = 0; i < BR_GRAB_WORDS; i += BR_HEX_PER) {
    p = mm_hex(mm_put(t, "brw "), i, 3);
    for (uint32_t k = 0; k < BR_HEX_PER; k++) p = mm_hex(mm_put(p, " "), br_buf[i + k], 8);
    line(t);
  }
#endif
  br_grabs++;
}
#endif

#ifndef BR_REGS_MS
#define BR_REGS_MS 0u                  /* a look at the modem and RF registers this often (0: none) */
#endif
#if BR_REGS_MS
/* Hunting a level that follows the antenna: the modem block (0x1CFC00-0x1CFDFC) and the RF
 * analog words (0x1E1900-0x1E19FC) read on a timer, each word said when it changes ("brr"),
 * at most BR_REGS_MAX a look. Reads only. */
#ifndef BR_REGS_MAX
#define BR_REGS_MAX 24
#endif
static const uint32_t br_reg_base[2] = {
    0x1CFC00u,
    0x1E1900u,
};
static const uint32_t br_reg_n[2] = {
    128u,
    64u,
};
static uint32_t br_reg_old[192];
static uint32_t br_regs_t;
static int br_regs_k;
static void br_regs(void) {
  char t[64], *p;
  int said = 0, ch = 0;
  uint32_t j = 0;
  for (int b = 0; b < 2; b++) {
    for (uint32_t i = 0; i < br_reg_n[b]; i++, j++) {
      uint32_t a = br_reg_base[b] + 4u * i, v = *(volatile uint32_t *)a;
      if (br_regs_k && v == br_reg_old[j]) continue;
      br_reg_old[j] = v;
      ch++;
      if (said >= BR_REGS_MAX || (!br_regs_k && v == 0u)) continue;
      p = mm_int(mm_put(t, "brr "), br_regs_k);
      p = mm_hex(mm_put(p, " "), a, 6);
      mm_hex(mm_put(p, " "), v, 8);
      line(t);
      said++;
    }
  }
  p = mm_int(mm_put(t, "brr "), br_regs_k);
  p = mm_int(mm_put(p, " s="), br_sec);
  mm_int(mm_put(p, " changed "), ch);
  line(t);
  br_regs_k++;
}
#endif

#ifndef BR_AGC
#define BR_AGC 0                       /* 1: JieLi's classic hardware AGC set up (btagc_init) as the scan starts */
#endif
#ifndef BR_RT
#define BR_RT BR_AGC                   /* 1: the modem's live RSSI word 0x1CFD8C, its spread each second */
#endif
#if BR_RT
/* bredr_analog_get_realtime_rssi (bredr_frame.c.o) reads 0x1CFD8C: [5:0] gain, [13:8] AGC
 * index. Under the LE layer it sat still (runs mini-bt2405-e, mini-btpkthi-e); JieLi's classic
 * AGC (btagc.c.o btagc_init: 0x1CFD80-94, its gain table through 0x1CFD98/9C) may make it live. */
#define BR_RTW (*(volatile uint32_t *)0x1CFD8Cu)
static uint32_t br_rt_n;
static int br_rt_gmin, br_rt_gmax, br_rt_amin, br_rt_amax;
static uint32_t br_rt_gsum, br_rt_asum;
static uint32_t br_rt_h[12];           /* AGC index 18..29 */
static void br_rt_reset(void) {
  br_rt_n = 0;
  br_rt_gsum = br_rt_asum = 0;
  for (int i = 0; i < 12; i++) br_rt_h[i] = 0;
  br_rt_gmin = br_rt_amin = 99;
  br_rt_gmax = br_rt_amax = -1;
}
static void br_rt_take(void) {
  uint32_t v = BR_RTW;
  int g = (int)(v & 63u), a = (int)((v >> 8) & 63u);
  br_rt_n++;
  br_rt_gsum += (uint32_t)g;
  br_rt_asum += (uint32_t)a;
  if (a >= 18 && a < 30) br_rt_h[a - 18]++;
  if (g < br_rt_gmin) br_rt_gmin = g;
  if (g > br_rt_gmax) br_rt_gmax = g;
  if (a < br_rt_amin) br_rt_amin = a;
  if (a > br_rt_amax) br_rt_amax = a;
}
#endif
#if BR_AGC
void btagc_init(void);                 /* btagc.c.o */
static void br_agc_regs(const char *what) {
  char t[128], *p = mm_put(t, what);
  for (uint32_t a = 0x1CFD80u; a <= 0x1CFD94u; a += 4u)
    p = mm_hex(mm_put(p, " "), *(volatile uint32_t *)a, 8);
  line(t);
}
#endif

#ifndef BR_EST
#define BR_EST 0                       /* 1: the modem's I/Q estimator (btrx_iqtrim's) read as a level */
#endif
#if BR_EST
/* btrx_iqtrim (analog.c.o) measures with a block at 0x1CFDC0-C8: set up, start (DC0 bit 25 off
 * then on), wait while DD8 bit 26 is set, then DDC and DE0 hold a complex value in [23:8]. The
 * trim minimises its |z|^2 over a loop-back tone. Here only the block runs (none of the analog
 * or modem set-up), while the layer receives: |z|^2 each read, its mean and peak a second. */
#define BR_DC0 (*(volatile uint32_t *)0x1CFDC0u)
#define BR_DC4 (*(volatile uint32_t *)0x1CFDC4u)
#define BR_DC8 (*(volatile uint32_t *)0x1CFDC8u)
#define BR_DD8 (*(volatile uint32_t *)0x1CFDD8u)
#define BR_DDC (*(volatile uint32_t *)0x1CFDDCu)
#define BR_DE0 (*(volatile uint32_t *)0x1CFDE0u)
static uint32_t br_est_s0, br_est_s4, br_est_s8, br_est_n, br_est_to, br_est_max;
static uint32_t br_est_sum;            /* |z|^2 >> 8 summed */
static int br_est_on;
static void br_est_start(void) {
  char t[96], *p;
  br_est_s0 = BR_DC0;
  br_est_s4 = BR_DC4;
  br_est_s8 = BR_DC8;
  BR_DC8 = 0;
  BR_DC4 = 0;
  BR_DC0 = 0;
  BR_DC8 |= 32u;
  BR_DC8 |= 1u << 25;
  BR_DC8 |= 1u << 16;
  BR_DC8 |= 1u << 20;
  BR_DC0 |= 32u;
  BR_DC0 |= 256u;
  BR_DC0 &= ~512u;
  BR_DC0 |= 1u << 16;
  BR_DC0 |= 1u << 17;
  BR_DC0 |= 1u << 21;
  BR_DC0 |= 1u << 24;
  BR_DC0 |= 1u << 25;
  BR_DC0 |= 1u << 29;
  BR_DC4 |= 128u;
  BR_DC4 |= 64u;
  br_est_on = 1;
  p = mm_hex(mm_put(t, "br est was "), br_est_s0, 8);
  p = mm_hex(mm_put(p, " "), br_est_s4, 8);
  p = mm_hex(mm_put(p, " "), br_est_s8, 8);
  p = mm_hex(mm_put(p, " now "), BR_DC0, 8);
  line(t);
}
static void br_est_stop(void) {
  if (!br_est_on) return;
  BR_DC0 = br_est_s0;
  BR_DC4 = br_est_s4;
  BR_DC8 = br_est_s8;
  br_est_on = 0;
}
static void br_est_take(void) {
  uint32_t spin = 0;
  BR_DC0 &= ~(1u << 25);
  BR_DC0 |= 1u << 25;
  while ((BR_DD8 & (1u << 26)) && ++spin < 20000u) {
  }
  if (spin >= 20000u) {
    br_est_to++;
    return;
  }
  int32_t i = (int32_t)(BR_DDC << 8) >> 16, q = (int32_t)(BR_DE0 << 8) >> 16;
  uint32_t m = (uint32_t)(i * i) + (uint32_t)(q * q);
  br_est_n++;
  br_est_sum += m >> 8;
  if (m > br_est_max) br_est_max = m;
}
#endif

__attribute__((unused)) static void br_tab_say(const char *what, uint32_t e) {
  char t[96], *p = mm_put(t, what);
  p = mm_int(mm_put(p, " "), (int32_t)e);
  for (int i = 0; i < 3; i++) p = mm_hex(mm_put(p, " "), BR_TAB[3u * e + (uint32_t)i], 8);
  line(t);
}

static uint32_t br_orig[243];          /* the table as found: the copies' source, and the way back */
static int br_saved, br_unpatched;

#ifndef BR_SWEEP
#define BR_SWEEP 0                     /* 1: the copied entries' word 1 stepped through br_sweep_khz[] */
#endif
#if BR_SWEEP && BR_PATCH
/* Where does the moved receiver hear best? With the Pluto's packets on BR_MHZ exactly, the copies'
 * word 1 (2^20 a 24 MHz) steps from BR_SWEEP_T0 s on, BR_SWEEP_S each, through these kHz (the
 * first entry before T0, the last after the list ends); each step says "br shift". */
#ifndef BR_SWEEP_T0
#define BR_SWEEP_T0 30u
#endif
#ifndef BR_SWEEP_S
#define BR_SWEEP_S 5u
#endif
#ifndef BR_SWEEP_LIST
#define BR_SWEEP_LIST 1                /* 2: -1500 .. +4500 kHz in 250s (a carrier on BR_MHZ across the 6 MHz) */
#endif
static const int16_t br_sweep_khz[] = {
    0,
#if BR_SWEEP_LIST == 2
    -1500,
    -1250,
    -1000,
    -750,
    -500,
    -250,
    0,
    250,
    500,
    750,
    1000,
    1250,
    1500,
    1750,
    2000,
    2250,
    2500,
    2750,
    3000,
    3250,
    3500,
    3750,
    4000,
    4250,
    4500,
#else
    -1000,
    -875,
    -750,
    -625,
    -500,
    -375,
    -250,
    -125,
    0,
    125,
    250,
    375,
    500,
    625,
    750,
    875,
    1000,
#endif
    0,
};
static int br_sweep_i = -1;
static int32_t br_sweep_dw(void) {
  int n = (int)(sizeof br_sweep_khz / sizeof br_sweep_khz[0]);
  int i = br_sec < (int)BR_SWEEP_T0 ? 0 : 1 + (br_sec - (int)BR_SWEEP_T0) / (int)BR_SWEEP_S;
  if (i > n - 1) i = n - 1;
  if (i != br_sweep_i) {
    char t[48], *p;
    br_sweep_i = i;
    p = mm_int(mm_put(t, "br shift "), i);
    mm_int(mm_put(p, " khz "), br_sweep_khz[i]);
    line(t);
#if BR_SPEC
    br_spec_reset(300u);               /* (the step's first 300 ms left out) */
#endif
  }
  return (int32_t)br_sweep_khz[i] * 131072 / 3000;   /* 2^20 / 24000, no overflow past 2 MHz */
}
#endif
#ifndef BR_SCOPE
#define BR_SCOPE 0                     /* 1: the band scope: the table's entries stepped through the band */
#endif
#if BR_SCOPE
#if !BR_SPEC || !BR_PATCH || BR_SWEEP
#error "BR_SCOPE needs BR_SPEC and BR_PATCH, not BR_SWEEP"
#endif
/* Nothing sent: the entry copied over the advertising channels steps from BR_SCOPE_LO by
 * BR_SCOPE_STEP MHz to BR_SCOPE_HI and round again, BR_SCOPE_S seconds each from BR_SCOPE_T0 s,
 * with a spectrum said at the end of each step. The receiver's LO sits 1.5 MHz under the entry
 * (run mini-btcw-a), so a step sees entry - 4.5 .. entry + 1.5 MHz; steps 2 MHz apart see each
 * MHz from three tunings (an image shows in one, a signal in all). */
#ifndef BR_SCOPE_LO
#define BR_SCOPE_LO 2402
#endif
#ifndef BR_SCOPE_HI
#define BR_SCOPE_HI 2480
#endif
#ifndef BR_SCOPE_STEP
#define BR_SCOPE_STEP 2
#endif
#ifndef BR_SCOPE_S
#define BR_SCOPE_S 3
#endif
#ifndef BR_SCOPE_T0
#define BR_SCOPE_T0 9
#endif
#if BR_SCOPE_LO < 2400 || BR_SCOPE_HI > 2480 || BR_SCOPE_LO > BR_SCOPE_HI || BR_SCOPE_STEP < 1
#error "BR_SCOPE_LO/HI: within the table's 2400-2480"
#endif
#if BR_SCOPE_T0 % BR_SCOPE_S || BR_SPEC_S != BR_SCOPE_S
#error "BR_SCOPE: T0 a multiple of BR_SCOPE_S, and BR_SPEC_S = BR_SCOPE_S"
#endif
static int br_scope_i = -1;
static int br_scope_mhz(void) {
  int n = (BR_SCOPE_HI - BR_SCOPE_LO) / BR_SCOPE_STEP + 1;
  int i = br_sec < BR_SCOPE_T0 ? 0 : ((br_sec - BR_SCOPE_T0) / BR_SCOPE_S) % n;
  int f = BR_SCOPE_LO + i * BR_SCOPE_STEP;
  if (i != br_scope_i) {
    char t[48], *p;
    br_scope_i = i;
    p = mm_int(mm_put(t, "br scope "), i);
    mm_int(mm_put(p, " mhz "), f);
    line(t);
    br_spec_reset(300u);
  }
  return f;
}
#endif
__attribute__((unused)) static void br_patch(int say) {
#if BR_PATCH
  static const uint8_t ch[] = {
      2,
      26,
      80,
  };
  if (br_unpatched) return;
  if (!br_saved) {
    for (uint32_t i = 0; i < 243u; i++) br_orig[i] = BR_TAB[i];
    br_saved = 1;
  }
#if BR_SCOPE
  int e = br_scope_mhz() - 2400;
#else
  int e = (int)BR_MHZ - 2400;
#endif
#if BR_SWEEP
  int32_t dw = br_sweep_dw();
#endif
  for (uint32_t k = 0; k < sizeof ch; k++) {
    int c = ch[k];
    if (say && k == 0) br_tab_say("br tab", (uint32_t)c);
    for (int o = -(int)BR_SPAN; o <= (int)BR_SPAN; o++) {
      int d = c + o, f = e + o;
      if (d < 0 || d > 80 || f < 0 || f > 80) continue;
      for (uint32_t i = 0; i < 3u; i++) BR_TAB[3u * (uint32_t)d + i] = br_orig[3u * (uint32_t)f + i];
#if BR_SWEEP
      BR_TAB[3u * (uint32_t)d + 1] += (uint32_t)dw;
#endif
    }
    if (say && k == 0) br_tab_say("br tab", (uint32_t)c);
  }
#else
  (void)say;
#endif
}

#if BR_STEPS
/* The receiver's tuning, mapped with nothing sent (Jeff's 13 cm receive test, no OK needed): the
 * scan stays on the real channels and the table is changed step by step, BR_STEP_S each, while the
 * module counts the neighbours' adverts. kind 0: the table as found; 1: the entries BR_SPAN each
 * side of each advertising channel moved by khz (word 1, 2^20 a 24 MHz: the integer field is
 * above bit 20); 2: only the entry at offset o moved by khz (which entry does the receiver use?);
 * 3: BR_MHZ's entries copied over (as BR_PATCH). An advertiser that stays heard says the receiver
 * still sits within LE's +-150 kHz of the real channel. */
#ifndef BR_STEP_S
#define BR_STEP_S 30u
#endif
static const struct { int8_t kind, o; int16_t khz; } br_steps[] = {
    {0, 0, 0},
    {1, 0, 0},
    {1, 0, 150},
    {1, 0, 300},
    {1, 0, -300},
    {1, 0, 700},
    {2, -3, 2000},
    {2, -2, 2000},
    {2, -1, 2000},
    {2, 0, 2000},
    {2, 1, 2000},
    {2, 2, 2000},
    {2, 3, 2000},
    {3, 0, 0},
    {0, 0, 0},
};
static int br_step = -1;
static void br_step_apply(void) {
  static const uint8_t ch[] = {
      2,
      26,
      80,
  };
  if (!br_saved) {
    for (uint32_t i = 0; i < 243u; i++) br_orig[i] = BR_TAB[i];
    br_saved = 1;
  }
  int kind = br_steps[br_step].kind;
  int32_t dw = (int32_t)br_steps[br_step].khz * 1048576 / 24000;
  for (uint32_t k = 0; k < sizeof ch; k++) {
    int c = ch[k];
    for (int o = -(int)BR_SPAN; o <= (int)BR_SPAN; o++) {
      int d = c + o, f = kind == 3 ? (int)BR_MHZ - 2400 + o : d;
      if (d < 0 || d > 80 || f < 0 || f > 80) continue;
      uint32_t w1 = br_orig[3u * (uint32_t)f + 1];
      if (kind == 1 || (kind == 2 && o == br_steps[br_step].o)) w1 += (uint32_t)dw;
      BR_TAB[3u * (uint32_t)d] = br_orig[3u * (uint32_t)f];
      BR_TAB[3u * (uint32_t)d + 1] = kind == 0 ? br_orig[3u * (uint32_t)d + 1] : w1;
      BR_TAB[3u * (uint32_t)d + 2] = br_orig[3u * (uint32_t)f + 2];
    }
  }
}
static void br_step_poll(void) {
  int s = br_sec / (int)BR_STEP_S;
  if (s >= (int)(sizeof br_steps / sizeof br_steps[0])) s = (int)(sizeof br_steps / sizeof br_steps[0]) - 1;
  if (s != br_step) {
    char t[64], *p;
    br_step = s;
    p = mm_int(mm_put(t, "br step "), s);
    p = mm_int(mm_put(p, " kind "), br_steps[s].kind);
    p = mm_int(mm_put(p, " o "), br_steps[s].o);
    mm_int(mm_put(p, " khz "), br_steps[s].khz);
    line(t);
  }
  br_step_apply();
}
#endif

static void br_unpatch(void) {
  if (!br_saved || br_unpatched) return;
  for (uint32_t i = 0; i < 243u; i++) BR_TAB[i] = br_orig[i];
  br_unpatched = 1;
  line("br unpatch");
}

/* The layer's advertising reports (HCI LE meta 0x3E, sub-event 0x02): each report is
 * {type, address type, address[6], length, data[length], RSSI (i8 dBm)}. Counted each second;
 * the ones whose Complete Local Name holds BR_NAME (the Pluto's packets, pluto_bench.py adv)
 * apart, with the RSSI the layer measured on each. */
#ifndef BR_NAME
#define BR_NAME "AG7EW"
#endif
static uint32_t br_adv, br_ag, br_adv_all, br_ag_all;
static int32_t br_ag_sum, br_ag_min = 127, br_ag_max = -128;
static int br_has_name(const unsigned char *d, int len) {
  static const char want[] = BR_NAME;
  for (int i = 0; i + 1 < len && d[i]; i += d[i] + 1) {
    int l = d[i] - 1;
    if (i + 1 + d[i] > len) break;
    if (d[i + 1] != 0x09 && d[i + 1] != 0x08) continue;
    for (int k = 0; k + (int)sizeof want - 1 <= l; k++)
      if (!memcmp(d + i + 2 + k, want, sizeof want - 1)) return 1;
  }
  return 0;
}
/* The advertisers heard: the first BR_DEVS addresses, each with its count, RSSI and length (and
 * the name only when it is ours). */
#ifndef BR_DEVS
#define BR_DEVS 6
#endif
static struct {
  uint8_t a[6], type, len;
  uint32_t n;
  int32_t sum;
  char name[13];
} br_dev[BR_DEVS];
static int br_devs;
static uint32_t br_dev_more;
static int32_t br_adv_sum;
static void br_dev_note(const unsigned char *r, int len, int32_t rssi) {
  int k;
  for (k = 0; k < br_devs; k++)
    if (!memcmp(br_dev[k].a, r + 2, 6)) break;
  if (k == br_devs) {
    if (br_devs == BR_DEVS) {
      br_dev_more++;
      return;
    }
    br_devs++;
    memcpy(br_dev[k].a, r + 2, 6);
    br_dev[k].type = r[0];
    br_dev[k].len = (uint8_t)len;
    const unsigned char *d = r + 9;
    for (int i = 0; i + 1 < len && d[i]; i += d[i] + 1) {
      if (i + 1 + d[i] > len) break;
      if (d[i + 1] != 0x09 && d[i + 1] != 0x08) continue;
      int l = d[i] - 1, m = 0;
      for (; m < l && m < 12; m++) {
        char c = (char)d[i + 2 + m];
        br_dev[k].name[m] = (c >= 32 && c < 127) ? c : '.';
      }
      br_dev[k].name[m] = 0;
      if (!br_has_name(d, len)) br_dev[k].name[0] = 0;   /* (only ours is said) */
      break;
    }
  }
  br_dev[k].n++;
  br_dev[k].sum += rssi;
}
static void br_dev_say(void) {
  for (int k = 0; k < br_devs; k++) {
    char t[96], *p = mm_int(mm_put(t, "br dev "), k);
    /* others' devices by a 16-bit fold of the address only, never their address or name */
    uint32_t f = 0;
    for (int i = 0; i < 6; i++) f = (f * 31u + br_dev[k].a[i]) & 0xFFFFu;
    p = mm_hex(mm_put(p, " id="), f, 4);
    p = mm_int(mm_put(p, " t="), br_dev[k].type);
    p = mm_int(mm_put(p, " len="), br_dev[k].len);
    p = mm_int(mm_put(p, " n="), (int32_t)br_dev[k].n);
    p = mm_int(mm_put(p, " rssi="), br_dev[k].sum / (int32_t)(br_dev[k].n ? br_dev[k].n : 1));
    mm_put(mm_put(p, " name="), br_dev[k].name);
    line(t);
  }
  char t[40];
  mm_int(mm_put(t, "br dev more "), (int32_t)br_dev_more);
  line(t);
}
static int br_event(const unsigned char *b, int n) {
  if (b[0] != 0x3E || n < 4 || b[2] != 0x02) return 0;
  int i = 4;
  for (int r = 0; r < b[3] && i + 9 <= n; r++) {
    int len = b[i + 8];
    if (i + 9 + len + 1 > n) break;
    int32_t rssi = (int32_t)(signed char)b[i + 9 + len];
    br_adv++;
    br_adv_sum += rssi;
    br_dev_note(b + i, len, rssi);
    if (br_has_name(b + i + 9, len)) {
      br_ag++;
      br_ag_sum += rssi;
      if (rssi < br_ag_min) br_ag_min = rssi;
      if (rssi > br_ag_max) br_ag_max = rssi;
    }
    i += 9 + len + 1;
  }
  return 1;
}

int bt_app_start(const mm_api_t *api) {
  char t[64], *p;
  (void)api;
  br_t0 = now_ms();
  p = mm_int(mm_put(t, "br armed "), (int32_t)BR_MHZ);
  p = mm_int(mm_put(p, " patch "), BR_PATCH);
  p = mm_hex(mm_put(p, " tab@ "), *(volatile uint32_t *)0x1CFC88u, 8);
  line(t);
  return 0;
}

static void br_say(void) {
#if BR_RT || BR_EST
  char t[300], *p = mm_int(mm_put(t, "br s="), br_sec);
#else
  char t[128], *p = mm_int(mm_put(t, "br s="), br_sec);
#endif
  int32_t n = br_n ? (int32_t)br_n : 1;
  p = mm_int(mm_put(p, " n="), (int32_t)br_n);
  p = mm_int(mm_put(p, " dbm="), br_sum * 10 / n);
  p = mm_int(mm_put(p, "/"), br_min);
  p = mm_int(mm_put(p, "/"), br_max);
  p = mm_hex(mm_put(p, " r2="), br_r2, 4);
  p = mm_int(mm_put(p, " adv="), (int32_t)br_adv);
  if (br_adv) p = mm_int(mm_put(p, " advdbm="), br_adv_sum / (int32_t)br_adv);
  p = mm_int(mm_put(p, " ag="), (int32_t)br_ag);
  if (br_ag) {
    p = mm_int(mm_put(p, " agdbm="), br_ag_sum * 10 / (int32_t)br_ag);
    p = mm_int(mm_put(p, "/"), br_ag_min);
    p = mm_int(mm_put(p, "/"), br_ag_max);
  }
#if BR_EST
  p = mm_int(mm_put(p, " est="), br_est_n ? (int32_t)(br_est_sum / br_est_n) : -1);
  p = mm_int(mm_put(p, "/"), (int32_t)(br_est_max >> 8));
  p = mm_int(mm_put(p, " en"), (int32_t)br_est_n);
  p = mm_int(mm_put(p, " to"), (int32_t)br_est_to);
  p = mm_hex(mm_put(p, " "), BR_DDC, 8);
  p = mm_hex(mm_put(p, " "), BR_DE0, 8);
  br_est_n = br_est_to = br_est_max = br_est_sum = 0;
#endif
#if BR_RT
  p = mm_int(mm_put(p, " rt="), br_rt_gmin);
  p = mm_int(mm_put(p, "-"), br_rt_gmax);
  p = mm_int(mm_put(p, "/"), br_rt_amin);
  p = mm_int(mm_put(p, "-"), br_rt_amax);
  p = mm_hex(mm_put(p, " "), BR_RTW, 8);
  p = mm_int(mm_put(p, " k"), (int32_t)br_rt_n);
  if (br_rt_n) {
    p = mm_int(mm_put(p, " g10="), (int32_t)(br_rt_gsum * 10u / br_rt_n));
    p = mm_int(mm_put(p, " a10="), (int32_t)(br_rt_asum * 10u / br_rt_n));
    p = mm_put(p, " h");
    for (int i = 0; i < 12; i++) p = mm_int(mm_put(p, i ? "," : "="), (int32_t)(br_rt_h[i] * 1000u / br_rt_n));
  }
  br_rt_reset();
#endif
  line(t);
  br_adv_all += br_adv;
  br_ag_all += br_ag;
  br_adv = br_ag = 0;
  br_adv_sum = 0;
  br_ag_sum = 0;
  br_ag_min = 127;
  br_ag_max = -128;
  br_n = 0;
  br_sum = 0;
  br_min = 127;
  br_max = -128;
}

int bt_app_poll(uint32_t now) {
  if (!br_on) {
    if (now - br_t0 < BR_START_MS) return 0;
    char t[48];
    static const u8 events[8] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x3F};
    static const u8 le_events[8] = {0x02, 0, 0, 0, 0, 0, 0, 0};   /* advertising reports */
    dev_hci_set_event_mask(events);      /* (both start at zero, and BT_NO_ADV skips adv_start's) */
    ll_hci_set_event_mask(le_events);
#if BR_STEPS
    br_step_poll();
#else
    br_patch(1);
#endif
    ll_hci_scan_set_params(0, 160, 160);  /* passive, 100 ms windows back to back */
    int r = ll_hci_scan_enable(1, 0);
    br_frame = (volatile uint8_t *)(uintptr_t)(*(volatile uint32_t *)0x1CFC84u + 36u +
                                               28u * (uint32_t)config_btctler_le_hw_nums);
    char *p = mm_int(mm_put(t, "br scan rc "), r);
    mm_hex(mm_put(p, " frame "), (uint32_t)(uintptr_t)br_frame, 8);
    line(t);
#if BR_AGC
    br_agc_regs("br agc was");
    btagc_init();
    br_agc_regs("br agc now");
#endif
#if BR_EST
    br_est_start();
#endif
#if BR_RT
    br_rt_reset();
#endif
    br_min = 127;
    br_max = -128;
    br_on = 1;
    br_sec_t = now;
#if BR_GRAB_MS
    br_grab_t = now;
#endif
#if BR_REGS_MS
    br_regs_t = now;
    br_regs();
#endif
    return 0;
  }
  if (now - br_t0 >= BR_MS) return 1;
#if BR_STEPS
  br_step_poll();
#else
  br_patch(0);                           /* again, in case the layer rebuilt the table */
#endif
  for (int i = 0; i < 16; i++) {
    int32_t d = ble_analog_get_rssi((void *)br_frame);
    br_r2 = *(volatile uint16_t *)(br_frame + 316);
#if BR_RT
    br_rt_take();
#endif
    br_n++;
    br_sum += d;
    if (d < br_min) br_min = d;
    if (d > br_max) br_max = d;
  }
#if BR_EST
  br_est_take();
#endif
#if BR_GRAB_MS
  if (now - br_grab_t >= BR_GRAB_MS) {
    br_grab();
    br_grab_t = now_ms();
  }
#endif
#if BR_REGS_MS
  if (now - br_regs_t >= BR_REGS_MS) {
    br_regs_t = now;
    br_regs();
  }
#endif
  if (now - br_sec_t >= 1000u) {
    br_sec_t = now;
    br_sec++;
    br_say();
#if BR_SPEC
#if BR_SWEEP && BR_PATCH
    if (br_sec % (int)BR_SPEC_S == 0) br_spec_say(br_sweep_i < 0 ? 0 : br_sweep_khz[br_sweep_i]);
#elif BR_SCOPE
    if (br_sec % (int)BR_SPEC_S == 0) br_spec_say((BR_SCOPE_LO + br_scope_i * BR_SCOPE_STEP) * 1000);
#else
#if BR_GAIN
    if (br_sec % (int)BR_SPEC_S == 0) br_spec_say(br_gain_code);
    br_gain_poll();
#else
    if (br_sec % (int)BR_SPEC_S == 0) br_spec_say(0);
#endif
#endif
#endif
    if (BR_UNPATCH_S && br_sec == (int)BR_UNPATCH_S) br_unpatch();
    if (br_sec % 20 == 0) br_dev_say();
  }
  return 0;
}

void bt_app_end(void) {
  char t[64], *p;
  if (br_on) ll_hci_scan_enable(0, 0);
#if BR_EST
  br_est_stop();
#endif
  br_dev_say();
  p = mm_int(mm_put(t, "br end adv="), (int32_t)(br_adv_all + br_adv));
  p = mm_int(mm_put(p, " ag="), (int32_t)(br_ag_all + br_ag));
  mm_int(mm_put(p, " drop="), (int32_t)in_drop);
  line(t);
}
