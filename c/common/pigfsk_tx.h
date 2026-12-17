/* pigfsk_tx.h: the sending side of PigAlarm's 16-FSK (modem/pigfsk.py, docs/pigfsk.md) in plain
   C for any radio that makes audio tones (the UV-5R Mini's radios/uv5rmini/mod/pig16tx.c, or
   PigAlarm's own relay): 30 bytes in, 240 tone numbers out, and each tone's frequency.

     uint8_t sym[PFT_NSYM];
     pft_symbols(payload30, sym);                 the packet: tone k = sym[i] for symbol i
     pft_tone_x16(k, n)                           tone k's frequency x 16 (600 Hz + k x 8000 / n)
     pft_bk_word(k, n)                            the same as a BK4819/BK4829 tone word (REG_71)

   A symbol lasts n / 8000 s (n = 160 quick, 320 fast, 640 slow, 1280 slower); the tones run back to back,
   phase continuous, with no gap. The bytes: payload, CRC-16/CCITT-FALSE, the tail-biting K=7
   rate 1/3 code (133 171 165), coded bit i to slot i x 467 mod 768, 4 bits a symbol MSB first,
   Gray coded; the frame C16 D96 C16 D96 C16 with the Welch-Costas array C16.

   No division, no 64-bit arithmetic, no library calls, no writable statics.
   SPDX-License-Identifier: MIT */
#ifndef PIGFSK_TX_H
#define PIGFSK_TX_H
#include <stdint.h>

#define PFT_PAYLOAD 30
#define PFT_NSYM 240
#define PFT_CODED 768

static const uint8_t PFT_COSTAS[16] = {
    2,
    8,
    9,
    12,
    4,
    14,
    10,
    15,
    13,
    7,
    6,
    3,
    11,
    1,
    5,
    0,
};

static uint16_t pft_crc16(const uint8_t *d, int n) {
  uint32_t c = 0xFFFF;
  int i, b;
  for (i = 0; i < n; i++) {
    c ^= (uint32_t)d[i] << 8;
    for (b = 0; b < 8; b++) c = (c & 0x8000u) ? ((c << 1) ^ 0x1021u) & 0xFFFFu : (c << 1) & 0xFFFFu;
  }
  return (uint16_t)c;
}

static uint32_t pft_parity(uint32_t v) {
  v ^= v >> 4;
  v ^= v >> 2;
  v ^= v >> 1;
  return v & 1u;
}

/* info bit i (0..255): the payload's bits MSB first, then the CRC's */
static uint32_t pft_info_bit(const uint8_t *pay, uint32_t crc, uint32_t i) {
  uint32_t byte = i >> 3;
  uint32_t v = byte < PFT_PAYLOAD ? pay[byte] : byte == PFT_PAYLOAD ? crc >> 8 : crc & 0xFFu;
  return (v >> (7u - (i & 7u))) & 1u;
}

/* 30 bytes -> sym[240], the tone of each symbol */
static void pft_symbols(const uint8_t *pay, uint8_t *sym) {
  static const uint8_t G[3] = {0133, 0171, 0165};
  uint8_t slots[PFT_CODED / 8];
  uint32_t crc = pft_crc16(pay, PFT_PAYLOAD), reg = 0, i, j, slot = 0, d = 0;
  for (i = 0; i < sizeof(slots); i++) slots[i] = 0;
  for (i = 256u - 6u; i < 256u; i++) reg = ((reg << 1) | pft_info_bit(pay, crc, i)) & 127u;
  for (i = 0; i < 256u; i++) {
    reg = ((reg << 1) | pft_info_bit(pay, crc, i)) & 127u;
    for (j = 0; j < 3u; j++) {             /* coded bit 3i + j -> slot (3i + j) x 467 mod 768 */
      if (pft_parity(reg & G[j])) slots[slot >> 3] |= (uint8_t)(0x80u >> (slot & 7u));
      slot += 467u;
      if (slot >= PFT_CODED) slot -= PFT_CODED;
    }
  }
  for (i = 0; i < PFT_NSYM; i++) {
    uint32_t part = i < 16u ? 0u : i < 112u ? 1u : i < 128u ? 2u : i < 224u ? 3u : 4u;
    if (!(part & 1u)) {
      sym[i] = PFT_COSTAS[i - part * 56u];  /* Costas at 0, 112, 224 */
    } else {
      uint32_t v = (uint32_t)(slots[d >> 1] >> ((d & 1u) ? 0 : 4)) & 15u;
      sym[i] = (uint8_t)(v ^ (v >> 1));    /* Gray */
      d++;
    }
  }
}

/* tone k's frequency x 16 for symbols n samples long at 8 kHz (a whole number for n = 160, 320,
   640, 1280) */
static uint32_t pft_tone_x16(uint32_t k, uint32_t n) {
  uint32_t step = n == 160u ? 800u : n == 320u ? 400u : n == 640u ? 200u : 100u;   /* 8000 / n x 16 */
  return 9600u + k * step;
}

/* the BK4819 / BK4829 tone word (REG_71, 10.32444 a Hz) of tone k: x16 x 42289 / 65536 */
static uint16_t pft_bk_word(uint32_t k, uint32_t n) { return (uint16_t)((pft_tone_x16(k, n) * 42289u + 32768u) >> 16); }

#endif
