/* bt13_rx.h: the AC695N's 2.4 GHz radio as a plain receiver, with no Bluetooth stack: its LO tuned
 * by fractional-N to any frequency 2.17-2.75 GHz, the receive chain at its top gain, and the raw
 * tap (0x1CFCB4) giving complex I/Q at 6 MS/s, zero IF (a carrier f above the LO shows at +f).
 *
 * The register values are those found and measured by mod/btsdrprobe.c (runs mini-btsdr-c,
 * mini-13cm-man-b; docs/uv5rmini-bluetooth.md): the RF block's clocks and modem defaults as
 * JieLi's RF_mdm_init and bt_analog_part_init leave them, the receiver as its RX preset 0 (WLA2
 * bit 24 on, WLA1[19:18] = 10, zero IF, the PGA at btrx_dctrim's top). The transmitter is never
 * switched on. b13_close puts the crystal's capacitors, the clocks, WL_CON and WLA20/21 back.
 *
 * The caller gives B13_API (an mm_api_t pointer) and includes mini_mod.h first.
 * SPDX-License-Identifier: MIT */
#ifndef BT13_RX_H
#define BT13_RX_H
#include <stdint.h>

#define B13_R(a) (*(volatile uint32_t *)(a))
#define B13_CLK_CON1 B13_R(0x1E0010u)
#define B13_WL_CON B13_R(0x1F1800u)
#define B13_CORE0 B13_R(0x1C0000u)
#define B13_WLA(n) B13_R(0x1E1900u + 4u * (n))
#define B13_MDM(o) B13_R(0x1CFC00u + (o))
#define B13_TAP B13_MDM(0xB4u)              /* [31:16] words to take, [15:0] the tap's mode */
#define B13_DST B13_MDM(0xB8u)              /* where they go */
#define B13_OSC_MASK (0xFFu << 11)
#define B13_OSC_11 ((11u << 11) | (11u << 15))
#define B13_FS 6000000u                     /* the tap's rate (run mini-btcw-a) */

static uint32_t b13_osc, b13_clk1, b13_w20, b13_w21, b13_wl;
static uint16_t b13_blo[128];               /* each VCO bank's lowest locked MHz (0: none) */
static uint8_t b13_bspan[128];
static uint8_t b13_up;

static void b13_nop(unsigned n) {
  while (n--) __asm__ volatile("nop");
}

static uint32_t b13_vt(void) {             /* the PLL's window comparator: 0 locked, 2 low, 1 high */
  uint32_t v = B13_WLA(30);
  v |= B13_WLA(30);
  v |= B13_WLA(30);
  return (v >> 1) & 3u;
}

static void b13_comp(int on) {
  if (on) {
    B13_WLA(10) |= 0x20u;
    B13_WLA(21) = (B13_WLA(21) & ~0x380u) | 0x80u;
  } else {
    B13_WLA(10) &= ~0x20u;
  }
  b13_nop(100);
}

/* the LO to lo_khz in bank b (f = (N + frac / 2^24) x 24 MHz); the comparator's answer */
static uint32_t b13_tune_in(uint32_t lo_khz, uint8_t b, int comp) {
  uint32_t n = lo_khz / 24000u, rem = lo_khz % 24000u;
  uint32_t q1 = (rem << 12) / 24000u, r1 = (rem << 12) % 24000u;
  uint32_t frac = (q1 << 12) | ((r1 << 12) / 24000u);
  B13_WLA(11) = ((uint32_t)(b & 0x7Fu) << 22) | 0x6526u;
  B13_WLA(12) = ((n & 0xFFu) << 18) | 0x0377u;
  B13_WLA(13) = frac & 0xFFFFFFu;
  b13_comp(comp);
  B13_WLA(9) |= 0x20u;
  B13_WLA(9) &= ~0x80u;
  B13_API->delay_us(15);
  B13_WLA(9) |= 0x80u;
  B13_API->delay_us(150);
  return b13_vt();
}

/* each bank's window, 2300-2600 MHz (a binary search to a lock, then its edges MHz by MHz) */
static void b13_banks(void) {
  for (uint32_t b = 0; b < 128u; b++) {
    uint32_t a = 2300u, c = 2600u, hit = 0u, lo, hi;
    b13_blo[b] = 0u;
    b13_bspan[b] = 0u;
    for (int it = 0; it < 12 && a <= c; it++) {
      uint32_t mid = (a + c) >> 1, vt = b13_tune_in(mid * 1000u, (uint8_t)b, 1);
      if (vt == 0u) {
        hit = mid;
        break;
      }
      if (vt == 2u) a = mid + 1u;
      else if (vt == 1u) c = mid - 1u;
      else break;
    }
    if (!hit) continue;
    lo = hi = hit;
    for (int k = 0; k < 60 && lo > 2300u; k++) {
      if (b13_tune_in((lo - 1u) * 1000u, (uint8_t)b, 1) != 0u) break;
      lo--;
    }
    for (int k = 0; k < 60 && hi < 2600u; k++) {
      if (b13_tune_in((hi + 1u) * 1000u, (uint8_t)b, 1) != 0u) break;
      hi++;
    }
    b13_blo[b] = (uint16_t)lo;
    b13_bspan[b] = (uint8_t)(hi - lo > 255u ? 255u : hi - lo);
  }
  b13_comp(0);
}

/* the bank with mhz furthest inside its window */
static uint8_t b13_bank(uint32_t mhz) {
  uint8_t best = 64u;
  int32_t best_m = -1;
  for (uint32_t b = 0; b < 128u; b++) {
    uint32_t lo = b13_blo[b], hi = lo + b13_bspan[b], dl, dh;
    if (!lo || mhz < lo || mhz > hi) continue;
    dl = mhz - lo;
    dh = hi - mhz;
    if ((int32_t)(dl < dh ? dl : dh) > best_m) best_m = (int32_t)(dl < dh ? dl : dh), best = (uint8_t)b;
  }
  return best;
}

/* the LO to lo_khz, settled for a grab; the comparator's answer (0: locked) */
static uint32_t b13_tune(uint32_t lo_khz) {
  uint32_t vt = b13_tune_in(lo_khz, b13_bank(lo_khz / 1000u), 1);
  b13_comp(0);
  B13_API->delay_us(2000);
  return vt;
}

/* words of I/Q (I low 16 bits, Q high) into dst; 1 when the tap finished */
static int b13_grab(uint32_t *dst, uint32_t words) {
  uint32_t spin = 0;
  B13_DST = (uint32_t)(uintptr_t)dst;
  B13_TAP = (words << 16) | 1u;
  while (B13_TAP > 0xFFFFu && ++spin < 2000000u) {}
  return B13_TAP <= 0xFFFFu;
}

/* the RF block up and receiving (JieLi's bt_rf_init clocks, RF_mdm_init, bt_analog_part_init and
   RF_analog_init(0), the TX left off), the bank table made: about half a second */
static void b13_open(void) {
  if (b13_up) return;
  b13_osc = B13_WLA(8);
  b13_w20 = B13_WLA(20);
  b13_w21 = B13_WLA(21);
  b13_clk1 = B13_CLK_CON1;
  b13_wl = B13_WL_CON;
  B13_WLA(8) = (b13_osc & ~B13_OSC_MASK) | B13_OSC_11;
  B13_CLK_CON1 &= ~(0xC000u | 0xC0000u | 0x300000u);
  b13_nop(500);
  B13_WL_CON |= 0x80u;
  B13_WL_CON = (B13_WL_CON & ~0x001F0000u) | 0x000C0000u;
  b13_nop(500);
  B13_WL_CON |= 1u;
  b13_nop(500);
  B13_MDM(0x40u) |= 0x400u;
  B13_CORE0 |= 0xC0000000u;
  b13_nop(500);
  B13_MDM(0x40u) = 0xFFFFu & ~0x303u;
  B13_MDM(0x78u) = 0x1FFu;
  B13_MDM(0x9Cu) = (B13_MDM(0x9Cu) & ~0x00FF000Fu) | 0x00360008u;
  B13_MDM(0x9Cu) = (B13_MDM(0x9Cu) & 0x00FFFFFFu) | 0x36000000u;
  B13_MDM(0x98u) = 0x02360236u;
  b13_nop(10);
  B13_MDM(0xA0u) &= ~0xFFFFu;
  B13_MDM(0x48u) = 185u;
  B13_MDM(0x00u) = 0x04FFD144u;
  B13_MDM(0x04u) = 0x6E003CDEu;
  B13_MDM(0x08u) = 0x00100000u;
  B13_MDM(0x0Cu) = 0x80808080u;
  B13_MDM(0x10u) = 0x80007878u;
  B13_MDM(0x14u) = 0x10640080u;
  B13_MDM(0x18u) = 0u;
  B13_MDM(0x1Cu) = 0u;
  B13_MDM(0x20u) = 0x36000000u;
  B13_MDM(0x24u) = 0x7C6DA040u;
  B13_MDM(0x28u) = 0x0205C820u;
  B13_WLA(20) = 0u;
  B13_WLA(21) = 0x80u;
  B13_WLA(0) = 0x00448725u;
  B13_WLA(1) = 0x0C1C0000u;
  B13_WLA(2) = 0x0F718000u;
  B13_WLA(3) = 0x3A3A0E25u;
  B13_WLA(4) = 0x00000219u;
  B13_WLA(5) = 0x08B60DCEu;
  B13_WLA(6) = 0x1FFFF520u;
  B13_WLA(7) = 0u;
  B13_WLA(9) |= 0x0A1B9FE0u;
  B13_WLA(10) = 0x24FC4E0Au;
  B13_MDM(0x00u) &= ~0x0C000000u;
  B13_API->delay_us(1000);
  /* the receiver: preset 0 (WLA2 bit 24 on, WLA1[19:18] = 10, zero IF), the PGA at its top */
  B13_WLA(2) = (B13_WLA(2) & ~(7u << 12)) | (7u << 12) | 0x80u | (1u << 24);
  B13_WLA(3) = (B13_WLA(3) & ~(0xFu << 8)) | 0xA01u;
  B13_WLA(0) |= 1u << 18;
  B13_WLA(1) = (B13_WLA(1) & ~(3u << 18)) | (2u << 18);
  B13_MDM(0x50u) |= 0x40u;
  B13_MDM(0x24u) |= 0x80000000u;
  B13_MDM(0x50u) &= ~0x40u;
  B13_MDM(0x7Cu) |= 0x12u;                  /* the tap's set-up (btrx_dctrim's bits 1 and 4) */
  B13_MDM(0xA0u) |= 0x10000u;
  B13_API->delay_us(2000);
  b13_banks();
  b13_up = 1;
}

static void b13_close(void) {
  if (!b13_up) return;
  B13_WLA(10) &= ~0x20u;
  B13_MDM(0x7Cu) &= ~0x12u;
  B13_MDM(0xA0u) &= ~0x10000u;
  B13_WL_CON &= ~0x20u;
  b13_nop(1000);
  B13_WL_CON = b13_wl;                      /* (as found: the FM receiver shares the block) */
  b13_nop(1000);
  B13_CLK_CON1 = b13_clk1;
  b13_nop(1000);
  B13_WLA(8) = (B13_WLA(8) & ~B13_OSC_MASK) | (b13_osc & B13_OSC_MASK);
  B13_WLA(20) = b13_w20;
  B13_WLA(21) = b13_w21;
  b13_up = 0;
}
#endif
