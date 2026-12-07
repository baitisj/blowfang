/* minilink.h: the packet a K6 and a UV-5R Mini pass each other on 440.850 (c/k6/mod/minilink.c,
   radios/uv5rmini/mod/link.h): the Mini's Bluetooth serial pipe carried on to another radio.

   On the air it is the K6 pager's packet through the chips' own FSK modems (the FD6818 in the
   K6, the BK4829 in the Mini), PHY F: FFSK 1200/1800 Hz at 1800 baud, 16 bytes of preamble, the
   sync 07 6B 3E 36, 64 bytes, the chips' CRC and scrambler off. The 64 bytes, PN9-whitened as
   the pager's:

     0      ML_MAGIC
     1      type: ML_DATA, or ML_ECHO (a K6's answer to a ML_DATA: "E:" and the bytes it heard)
     2      sequence number, the sender's own count
     3      n, the data bytes (0..ML_MAX)
     4..43  data
     46..50 the call sign, AG7EW (every over also ends with it in Morse)
     62,63  CRC-16/CCITT-FALSE of bytes 0..61, high byte first

   The two chips hand a FIFO word's bytes over in different orders (sottorx_core.h SR_SWAP), so
   a receiver tries a packet both ways (ml_open) and a sender need not know.

   No divide, no statics: a K6 module is position independent with nothing writable.
   SPDX-License-Identifier: MIT */
#ifndef MINILINK_H
#define MINILINK_H
#include <stdint.h>

#define ML_MAGIC 0xABu
#define ML_DATA 1
#define ML_ECHO 2
#define ML_MAX 40
#define ML_LEN 64
#define ML_HZ 440850000u
#define ML_CALL "AG7EW"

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
  if (n > ML_MAX) n = ML_MAX;
  for (int i = 0; i < ML_LEN; i++) pkt[i] = 0;
  pkt[0] = (uint8_t)ML_MAGIC;
  pkt[1] = (uint8_t)type;
  pkt[2] = (uint8_t)seq;
  pkt[3] = (uint8_t)n;
  for (int i = 0; i < n; i++) pkt[4 + i] = data[i];
  for (int i = 0; i < 5; i++) pkt[46 + i] = (uint8_t)ML_CALL[i];
  c = ml_crc16(pkt);
  pkt[62] = (uint8_t)(c >> 8);
  pkt[63] = (uint8_t)c;
  ml_pn9(pkt);
}

/* air: 64 bytes as the FIFO gave them. out: the packet, plain. 0: not one of ours; 1: it was in
   air order; 2: each word's two bytes came swapped */
static inline int ml_open(const uint8_t *air, uint8_t *out) {
  for (int swap = 0; swap < 2; swap++) {
    for (int i = 0; i < ML_LEN; i++) out[i] = air[swap ? i ^ 1 : i];
    ml_pn9(out);
    if (out[0] == ML_MAGIC && out[3] <= ML_MAX &&
        ml_crc16(out) == ((uint32_t)out[62] << 8 | out[63]))
      return 1 + swap;
  }
  return 0;
}

#endif
