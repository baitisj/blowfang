/* The base image's mic input, shared by every blowfang radio (docs/mic.md; Jeff 2026-12-23: "Go
 * ahead and add the mic input in the base firmware image").
 *
 * Two parts, neither tied to a radio:
 *
 * - The transmit gate. mic_air_ok(hz) says whether the RF chip's mic converter may be on while
 *   the PA is on, keyed on hz: inside 70 cm (430-450 MHz) or on one of the two standing test
 *   channels (145.750 and 223.440 MHz simplex), each MIC_AIR_EDGE in from its edge so an FM
 *   signal stays inside. The base adds what it knows of its own transmitter: keyed by a module's
 *   tx_on, at the radio's low power. Outside these the base keeps the old rule, the mic only with
 *   the PA off. The callsign is the module's (every test transmission IDs as AG7EW).
 *
 * - The sample feed. A radio whose RF chip puts its mic converter's 1-bit stream on a pin the MCU
 *   can count (the K6: GP0 on PB1, a comparator gating TIM3 with it; Tyler Carr's flux_radio
 *   PR 46, MIT, measured 45.5 dB) reads two 16-bit counters at each sample time: a free-running
 *   one (the time) and one that counts only while the stream is high. mic_feed turns each pair of
 *   reads into integrate-and-dump samples, 2 x high - elapsed, scaled to the nominal step (a late
 *   read is scaled back), one sample per step the reads cover (a read later than 1.5 steps fills
 *   the steps it covered with their mean), into a ring the module gave. mic_read takes them out.
 *   The radio's backend calls mic_feed from its sample interrupt; nothing here touches hardware.
 *
 * Samples are signed 16-bit at MIC_HZ, full scale +-MIC_FS (all ones / all zeros), with the
 * stream's own offset left in (a module removes the DC it wants to). A radio with no route
 * reports MIC_NONE and the module falls back.
 * SPDX-License-Identifier: MIT */
#ifndef BLOWFANG_MIC_H
#define BLOWFANG_MIC_H

#include <stdint.h>

#define MIC_HZ 8000u
#define MIC_FS 24000                 /* a sample's full scale */

/* the source a radio's mic input reads */
#define MIC_NONE 0                   /* no route on this radio (or this image) */
#define MIC_GP0 1                    /* the RF chip's converter stream, counted on a pin */
#define MIC_ADC 2                    /* analog audio on an ADC pin */
#define MIC_HEADSET 3                /* a Bluetooth headset */

/* the transmit gate's frequencies, Hz */
#define MIC_AIR_EDGE 10000u
#define MIC_AIR_70CM_LO 430000000u
#define MIC_AIR_70CM_HI 450000000u
#define MIC_AIR_2M_LO 145737500u     /* the 2 m experimental segment around 145.750 */
#define MIC_AIR_2M_HI 145762500u
#define MIC_AIR_125_HZ 223440000u    /* 223.440 simplex */

typedef struct {
  int16_t *ring;                     /* the module's buffer, a power of two samples */
  uint32_t mask;
  volatile uint32_t head;            /* written by mic_feed only */
  volatile uint32_t tail;            /* written by mic_read only */
  volatile uint32_t lost;            /* samples dropped on a full ring */
  uint32_t fills;                    /* reads that covered more than one step */
  uint16_t step;                     /* clocks a sample */
  uint16_t t, h;                     /* the last read */
} mic_t;

/* 1 if the mic converter may be on with the PA on, keyed on hz; else 0 */
int mic_air_ok(uint32_t hz);

/* The feed set up on ring (n samples: a power of two, 16 or more), step clocks a sample, the
   counters' first read t (time) and h (high time). 0, or -1 for a ring it can't use. */
int mic_start(mic_t *m, int16_t *ring, uint32_t n, uint32_t step, uint16_t t, uint16_t h);

/* The counters read again (the sample interrupt): the samples since the last read into the
   ring. Returns the steps the read covered (0 if under half a step: it waits for the next). */
uint32_t mic_feed(mic_t *m, uint16_t t, uint16_t h);

/* Up to n samples out of the ring into out; returns how many. Never waits. */
uint32_t mic_read(mic_t *m, int16_t *out, uint32_t n);

#endif
