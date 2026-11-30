/* mod_rx: a signed RAM module's chunks off the air, for a radio other than the K6 (the UV-21 first,
 * Jeff 2026-11-30: modules over the air for speaker and mic tests, the cable out).
 *
 * The chunks are the K6's (c/k6/k6_mod.h, modem/k6mod.py packets): a pager packet (L 64 or XL 128
 * bytes, PN9-whitened like every packet) whose de-whitened bytes are
 *     0 0xAB   1 transfer id   2 chunk number   3 chunks   4..len-3 image bytes   len-2 CRC-16 (BE)
 * with the CRC the pager's (sp_crc16 over bytes 0..len-3). The image they carry is mod_core's
 * (mod_core.h): mc_check it once mr_packet says MR_DONE. Only 0xAB: no reply-wanted chunks (0xAE),
 * since a radio that only listens can't answer.
 *
 * Needs sp_pn9 and sp_crc16 (c/k6/sotto_pager.c), which every radio that hears pager packets links.
 * SPDX-License-Identifier: MIT */
#ifndef MOD_RX_H
#define MOD_RX_H
#include <stdint.h>

#define MR_MAGIC 0xAB

enum {
  MR_NOT_MINE = 0,                  /* not a module chunk: hand it to the pager */
  MR_CHUNK = 1,                     /* a new chunk stored */
  MR_DUP = 2,                       /* a chunk already held */
  MR_DONE = 3,                      /* the last chunk: the image is whole (mr_bytes), mc_check it */
  MR_BAD_CRC = -1,
  MR_BAD_CHUNK = -2                 /* chunk number or count out of range for dst */
};

typedef struct {
  uint8_t xfer, have, count, active;   /* transfer id, chunks held / expected, 1 while partway */
  uint32_t bytes;                      /* image bytes held once MR_DONE */
  uint8_t seen[32];                    /* one bit a chunk (255 at most) */
} mr_t;

/* one packet (whitened, as received) into dst (cap bytes). A chunk of another transfer starts a
   new one. */
int mr_packet(mr_t *m, const uint8_t *payload, int len, uint8_t *dst, unsigned cap);
void mr_reset(mr_t *m);
#endif
