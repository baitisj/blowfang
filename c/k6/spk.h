/* spk.h: level 18's sound player (spk.c). Samples at K6_SPK_HZ, signed, +-1000 full scale (the
 * PWM's middle +- half its top), clipped. SPDX-License-Identifier: MIT */
#ifndef K6_SPK_H
#define K6_SPK_H
#include <stdint.h>
#define K6_SPK_HZ 16000u
/* 0, or -1 when it is already open */
int k6_spk_open(void);
/* n samples, each written as the timer's next update comes (n / 16 ms); -1 when not open */
int k6_spk_play(const int16_t *s, int n);
void k6_spk_close(void);
#endif
