/* hw_fft.h: the AC695N's FFT block, driven from a RAM module (no JieLi code linked).
 *
 * Facts from JieLi's media.a hw_fft.c.o (fw-AC63_BT_SDK, Apache-2.0: its register writes read
 * with llvm-dis, 2026-12-11) and the SDK's include_lib/media/.../hw_fft.h and
 * cpu/br23/audio_demo/audio_fft_demo.c:
 *   - the block's registers at 0x102000 (JL_FFT: CON, CADR, TEST0, TEST1);
 *   - a run: CON = 0, CON |= 1 << 8, CADR = the address of a context {config, in, out}, CON |= 1,
 *     wait for CON bit 7, then CON |= 1 << 6 (the done flag cleared);
 *   - the config word: N << 16 | is_real << 1 | same_address, and for a forward FFT
 *     ((log2 N - 2) << 4 | (log2 N - 1) << 8) complex, ((log2 N - 3) << 4 | (log2 N - 2) << 8)
 *     real; an inverse one 0x34 | (log2 N - 1) << 8 complex, 0x24 | (log2 N - 2) << 8 real;
 *   - data are 32-bit words, a complex one interleaved real, imaginary; N is 64 at least.
 * What the block does to the scale, and which sign its exponent has, the module measures at
 * start against the software FFT (mod/iqpan_core.h) and says on the cable. JieLi waits for
 * bit 7 with no limit; here the wait gives up, so a block that never answers costs nothing.
 * SPDX-License-Identifier: MIT */
#ifndef HW_FFT_H
#define HW_FFT_H
#include <stdint.h>

#define HWFFT_CON (*(volatile uint32_t *)0x102000u)
#define HWFFT_CADR (*(volatile uint32_t *)0x102004u)

typedef struct {
  uint32_t config;
  const int32_t *in;
  int32_t *out;
} hwfft_ctx_t;

static uint32_t hwfft_config(uint32_t n, uint32_t log2n, int same, int inverse, int real) {
  uint32_t c = n << 16 | (uint32_t)(real != 0) << 1 | (uint32_t)(same != 0);
  if (!inverse) c |= real ? ((log2n - 3u) << 4 | (log2n - 2u) << 8) : ((log2n - 2u) << 4 | (log2n - 1u) << 8);
  else c |= real ? (0x24u | (log2n - 2u) << 8) : (0x34u | (log2n - 1u) << 8);
  return c;
}

static hwfft_ctx_t hwfft_ctx __attribute__((aligned(8)));

/* one run; 0 done, -1 the block never said done (spins: about 20 ms at 48 MHz) */
__attribute__((unused)) static int hwfft_run(uint32_t config, const int32_t *in, int32_t *out) {
  uint32_t spin = 0;
  hwfft_ctx.config = config;
  hwfft_ctx.in = in;
  hwfft_ctx.out = out;
  HWFFT_CON = 0;
  HWFFT_CON |= 1u << 8;
  HWFFT_CADR = (uint32_t)(uintptr_t)&hwfft_ctx;
  HWFFT_CON |= 1u;
  while (!(HWFFT_CON & 0x80u))
    if (++spin > 200000u) {
      HWFFT_CON = 0;
      return -1;
    }
  HWFFT_CON |= 1u << 6;
  return 0;
}
#endif
