/* minilink.h: the packet a K6 and a UV-5R Mini pass each other on 440.850 (c/k6/mod/minilink.c,
   radios/uv5rmini/mod/link.h): the Mini's Bluetooth serial pipe carried on to another radio.

   On the air it is the K6 pager's packet through the chips' own FSK modems (the FD6818 in the
   K6, the BK4829 in the Mini), PHY D at 2400 baud: plain 2-FSK, the pager's fast rung. Not the
   pager's default, the FFSK tones at 1800 baud: a BK4829 never finds a sync in that mode (the
   UV-21's, docs/uv21-sotto1200.md jobs s12rx1 and s12rx2b; the Mini's, 76 packets from a K6 at
   -53 dBm on 2026-12-07 and not one sync), and it reads D/2400 well.

   A packet on the air: 64 bytes of 0x55, the sync 07 6B 3E 36, the 64 bytes; the chips' CRC
   and scrambler off. A chip sends 16 bytes of preamble of its own and then its sync word, and
   after a bare carrier that is too short a run for a BK4829, which misses the first packet
   after silence with it (the same notes, "Packet 0": 48 bytes and it is there every time).
   Every packet here is a first packet. So a sender sets its chip's sync word to 55 55 55 55,
   which makes it 20 bytes of preamble, and puts ML_PRE more, the real sync and the packet in
   the FIFO (ml_air). The 64 bytes, PN9-whitened as the pager's:

     0      ML_MAGIC
     1      type: ML_DATA, or ML_ECHO (a K6's answer to a ML_DATA: "E:" and the bytes it heard)
     2      sequence number, the sender's own count
     3      n, the data bytes (0..ML_MAX)
     4..43  data
     46..50 the call sign, AG7EW (every over also ends with it in Morse)
     62,63  CRC-16/CCITT-FALSE of bytes 0..61, high byte first
   A ML_WIDE packet (the UV-5R Mini's headset sotto, radios/uv5rmini/mod/link.h) carries its data
   in bytes 4..61 (n up to ML_WIDE_MAX) and no call sign there: its sender keys AG7EW in Morse at
   the end of its transmissions and every 10 minutes (97.119), as every over here can.

   The two chips hand a FIFO word's bytes over in different orders (sottorx_core.h SR_SWAP), and
   plain FSK has a polarity which the chip's sync search does not mind (the pager learns its
   own, docs/k6-fsk24.md), so a receiver tries a packet four ways (ml_open) and a sender need
   not know.

   No divide, no statics: a K6 module is position independent with nothing writable.
   SPDX-License-Identifier: MIT */
#ifndef MINILINK_H
#define MINILINK_H
#include <stdint.h>

#define ML_MAGIC 0xABu
#define ML_DATA 1
#define ML_ECHO 2
#define ML_MAX 40
#define ML_WIDE 3               /* data in bytes 4..61, no call sign in the packet */
#define ML_WIDE_MAX 58
#define ML_LEN 64
#ifndef ML_HZ                    /* a module may give its own (pignus.c: the owner's, c/common/pigcfg.h) */
#define ML_HZ 440850000u
#endif
#ifndef ML_CALL
#define ML_CALL "AG7EW"
#endif
#define ML_REG58 0x00E9u        /* REG_58: direct FSK both ways, the receive bandwidth for 2.4 k */
#define ML_REG72 0x60CBu        /* REG_72: 2400 baud (x 10.32444) */
#define ML_TXGAIN 0x00E0u       /* REG_70 while sending: the deviation (the pager's GAIN_D) */
#define ML_BAUD 2400u
#define ML_PRE 44               /* 0x55 bytes a sender puts in the FIFO ahead of the sync */
#define ML_AIR (ML_PRE + 4 + ML_LEN)    /* a sender's FIFO bytes for a packet: 112, 56 words */

/* byte i (0 .. ML_AIR - 1) of what a sender's FIFO holds for the packet pkt (ml_frame's) */
static inline uint8_t ml_air(const uint8_t *pkt, int i) {
  if (i < ML_PRE) return 0x55;
  if (i < ML_PRE + 4) return (uint8_t)(0x363E6B07u >> (8 * (i - ML_PRE)));
  return pkt[i - ML_PRE - 4];
}

/* PN9 (x^9 + x^5 + 1 from 0x1FF) over the 64 bytes: whitens and de-whitens */
static inline void ml_pn9(uint8_t *b) {
  uint32_t s = 0x1FF;
  for (int i = 0; i < ML_LEN; i++) {
    b[i] ^= (uint8_t)s;
    for (int k = 0; k < 8; k++) s = (s >> 1) | (((s ^ (s >> 5)) & 1u) << 8);
  }
}

static inline uint32_t ml_crc16(const uint8_t *p) {
  uint32_t c = 0xFFFF;
  for (int n = ML_LEN - 2; n--;) {
    c ^= (uint32_t)*p++ << 8;
    for (int k = 0; k < 8; k++) c = (c & 0x8000u) ? (c << 1) ^ 0x1021u : c << 1;
  }
  return c & 0xFFFFu;
}

/* pkt: the 64 bytes for the air (first byte on air first) of a packet of this type */
static inline void ml_frame(uint8_t *pkt, int type, int seq, const uint8_t *data, int n) {
  uint32_t c;
  int max = type == ML_WIDE ? ML_WIDE_MAX : ML_MAX;
  if (n > max) n = max;
  for (int i = 0; i < ML_LEN; i++) pkt[i] = 0;
  pkt[0] = (uint8_t)ML_MAGIC;
  pkt[1] = (uint8_t)type;
  pkt[2] = (uint8_t)seq;
  pkt[3] = (uint8_t)n;
  for (int i = 0; i < n; i++) pkt[4 + i] = data[i];
  if (type != ML_WIDE)
    for (int i = 0; i < 5; i++) pkt[46 + i] = (uint8_t)ML_CALL[i];
  c = ml_crc16(pkt);
  pkt[62] = (uint8_t)(c >> 8);
  pkt[63] = (uint8_t)c;
  ml_pn9(pkt);
}

/* air: 64 bytes as the FIFO gave them. out: the packet, plain. 0: not one of ours; 1: it was in
   air order; 2: each word's two bytes came swapped; 3 and 4: the same with every bit inverted */
static inline int ml_open(const uint8_t *air, uint8_t *out) {
  for (int way = 0; way < 4; way++) {
    for (int i = 0; i < ML_LEN; i++) out[i] = (uint8_t)(air[way & 1 ? i ^ 1 : i] ^ (way & 2 ? 0xFF : 0));
    ml_pn9(out);
    if (out[0] == ML_MAGIC && out[3] <= (out[1] == ML_WIDE ? ML_WIDE_MAX : ML_MAX) &&
        ml_crc16(out) == ((uint32_t)out[62] << 8 | out[63]))
      return 1 + way;
  }
  return 0;
}

#endif
