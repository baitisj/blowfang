/* bk_rx.inc: the BK4819 family's receiver, shared by every radio that carries one (the K6's
   FD6818, the UV-21's, the Mini's and the RT-950's BK4829s, the UV-32's 4819 or 4829).
   Receive only. SPDX-License-Identifier: MIT

   The shared core's driver half (docs/bk-core.md, "R48"): the register words and the order a
   receiver is set up in, written from the facts the radios have measured and checked against
   their recorded register streams. It never writes the PA (REG_36), never sets REG_30's transmit
   bits and never drives REG_33's transmit GPIOs: transmitting stays behind each radio's own gate.

   It is an .inc so that both kinds of build can take it. A RAM module is one source file and
   #includes it; an image includes it in the file that needs it. Everything is static inline:
   whatever a file does not call costs nothing, even under -Wall -Werror.

   The constants are always defined. The register functions come only when the includer has
   said how to reach the chip:
     BK_H                  the handle's type (the radio API pointer, say)
     BK_RD(h, c, reg)      read register reg of chip c (0 on a one-chip radio) through h
     BK_WR(h, c, reg, v)   write it
   A one-chip radio ignores c; the RT-950 passes the chip it means. A file may include this one
   for the constants first and again with BK_WR defined for the functions. The functions keep the
   radios' own order of reads and writes exactly: the UV-21's recorded streams
   (tests/test_uv21_equiv.py) and test_uv21_surf's write-for-write checks hold them to it. */
#ifndef BK_RX_INC
#define BK_RX_INC
#include <stdint.h>

/* ---- the audio path, REG_47: the AF output's source in bits 11-8 ---- */
#define AF_FM 0x6140u
#define AF_AM 0x6740u           /* AF 7 (Aura and egzumer's AM set-up, docs/k6-afsweep.md) */
#define AF_DSB 0x6540u          /* AF 5, the firmwares' "USB": with REG_3D 0 (zero IF) it is DSB */
#define AF_MUTE 0x6040u

/* ---- the IF filter, REG_43 ---- */
#define BK_BW_WIDE 0x3028u      /* 25 kHz: the stock firmwares' wide (UV-21, Mini, RT-950) */
#define BK_BW_NARROW 0x4008u    /* 12.5 kHz, as the UV-21's stock firmware */
#define BK_BW_NARROW_K6 0x4048u /* 12.5 kHz, as the K6's driver (and jm's RT-950 base) */
/* the narrowest (6.25 kHz: RF and weak-signal bandwidth 3, AF bandwidth 1, as the open
   firmwares' "narrower"), for a parked DSB or CW listen */
#define BW_NARROWER 0x3658u

/* ---- the receiver's state, REG_30 ---- */
#define BK_RX_IDLE 0x0000u
#define BK_RX_ARM 0x0200u       /* the step before BK_RX_ON: the stock firmwares write both, in order */
#define BK_RX_ON 0xBFF1u

/* ---- fixed receiver gains, REG_13 (LNA short [9:8], LNA [7:5], mixer [4:3], PGA [2:0]) ----
   from the most down: about 0, -7, -12, -17, -22, -27, -33 and -45 dB by egzumer's table of the
   steps; -7 is Aura's own top AGC entry. REG_7E bit 15 (with 0xB000) holds the gain fixed. */
static const uint16_t GAINS[] __attribute__((unused)) = {
    0x03FFu,
    0x03BEu,
    0x037Eu,
    0x035Eu,
    0x033Eu,
    0x031Eu,
    0x031Cu,
    0x031Au};

/* ---- the chip's squelch ----
   glitch close (REG_4D [7:0]), glitch open (REG_4E [7:0]), noise close/open (REG_4F), RSSI
   open/close (REG_78); open all the way = egzumer's squelch 0: glitch 255, noise 127, RSSI 0 */
static const uint8_t SQ_REGS[4] __attribute__((unused)) = {
    0x4D,
    0x4E,
    0x4F,
    0x78};

/* ---- the frequency word ----
   REG_38 (low) and REG_39 (high) hold the frequency in 10 Hz units. The crystal correction is a
   calibration index 0-16, 8 the zero point, 0.5 ppm a step (the UV-21's and the UV-32's factory
   byte); BK_XTAL is that in tenths of a ppm. */
static const uint8_t BK_XTAL[17] = {40, 35, 30, 25, 20, 15, 10, 5, 0, 5, 10, 15, 20, 25, 30, 35, 40};

/* the word for hz with trim index idx (out of range: none). word x ppm / 1e7 in two parts, so it
   cannot overflow anywhere in the chip's range; the same as a plain 32-bit product wherever that
   fits (below 1.07 GHz with any trim) */
static inline uint32_t bk_rx_word(uint32_t hz, uint32_t idx) {
  uint32_t word = hz / 10u, t;
  if (idx > 16u) idx = 8u;
  t = BK_XTAL[idx];
  uint32_t adj = word / 10000000u * t + word % 10000000u * t / 10000000u;
  return idx > 8u ? word + adj : word - adj;
}

#endif /* BK_RX_INC */

/* the functions: once, the first time it is included with BK_WR defined (a file may take the
   constants alone first) */
#if defined(BK_WR) && !defined(BK_RX_FNS)
#define BK_RX_FNS

/* (a one-chip radio's BK_RD and BK_WR may use neither the handle nor the chip) */
#define BK_USE(h, c) ((void)(h), (void)(c))

/* the frequency word into REG_38 then REG_39 */
static inline void bk_rx_freq(BK_H h, int c, uint32_t word) {
  BK_USE(h, c);
  BK_WR(h, c, 0x38u, (uint16_t)(word & 0xFFFFu));
  BK_WR(h, c, 0x39u, (uint16_t)(word >> 16));
}

/* the receiver on: REG_30 `first` (BK_RX_ARM in the stock firmwares; the UV-21's narrow tune
   wrote BK_RX_IDLE) then BK_RX_ON. `first` loses REG_30's transmit bits (0x000E) whatever the
   caller passes, so no call here can start the transmitter, gate or no gate. A radio that waits
   between the two writes (the RT-950's stock ~50 us) writes them itself, for now. */
static inline void bk_rx_arm(BK_H h, int c, uint16_t first) {
  BK_USE(h, c);
  BK_WR(h, c, 0x30u, (uint16_t)(first & ~0x000Eu));
  BK_WR(h, c, 0x30u, BK_RX_ON);
}

/* the demodulator: AM (AF 7), zero-IF DSB (AF 5 with REG_3D 0) or FM. Off FM the AFC is off
   (REG_73 bit 4). REG_3D is written only once a zero IF has been used (*zif sticks at 1): 0 for
   DSB, else r3d, its value as the firmware had it. Returns the AF word for REG_47, which the
   caller writes when the audio is on. */
static inline uint16_t bk_rx_demod(BK_H h, int c, int am, int zero_if, uint8_t *zif, uint16_t r3d,
                                   uint16_t r73) {
  uint16_t af = (uint16_t)(am ? AF_AM : zero_if ? AF_DSB : AF_FM);
  BK_USE(h, c);
  if (zero_if || *zif) {
    *zif = 1;
    BK_WR(h, c, 0x3Du, (uint16_t)(zero_if ? 0u : r3d));
  }
  BK_WR(h, c, 0x73u, (uint16_t)((r73 & ~0x10u) | (am || zero_if ? 0x10u : 0u)));
  return af;
}

/* the squelch open all the way (open: the four words saved in sq first), or sq put back */
static inline void bk_rx_squelch(BK_H h, int c, int open, uint16_t sq[4]) {
  int k;
  BK_USE(h, c);
  if (open)
    for (k = 0; k < 4; k++) sq[k] = (uint16_t)BK_RD(h, c, SQ_REGS[k]);
  BK_WR(h, c, 0x4Du, (uint16_t)(open ? (sq[0] & 0xFF00u) | 0xFFu : sq[0]));
  BK_WR(h, c, 0x4Eu, (uint16_t)(open ? (sq[1] & 0xFF00u) | 0xFFu : sq[1]));
  BK_WR(h, c, 0x4Fu, (uint16_t)(open ? 0x7F7Fu : sq[2]));
  BK_WR(h, c, 0x78u, (uint16_t)(open ? 0x0000u : sq[3]));
}

/* the gain: fixed at GAINS[g - 1], or (g 0) the AGC as the firmware had it, r13 and r7e being
   REG_13 and REG_7E as read before */
static inline void bk_rx_gain(BK_H h, int c, int g, uint16_t r13, uint16_t r7e) {
  BK_USE(h, c);
  BK_WR(h, c, 0x13u, (uint16_t)(g ? GAINS[g - 1] : r13));
  BK_WR(h, c, 0x7Eu, (uint16_t)(g ? (r7e & 0x0FFFu) | 0xB000u : r7e));
}

#endif /* BK_WR */
