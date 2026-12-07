/* The UV-21 Pro base in C: the run-time helpers clang calls for 64-bit shifts (the ARM EABI's
 * __aeabi_llsl / llsr / lasr), which the sotto decoder (libsotto_uv21.a) uses; the Rust port got
 * them from compiler_builtins. Shift counts 0-63. SPDX-License-Identifier: MIT */
#include <stdint.h>

uint64_t __aeabi_llsl(uint64_t x, int n);
uint64_t __aeabi_llsr(uint64_t x, int n);
int64_t __aeabi_lasr(int64_t x, int n);

uint64_t __aeabi_llsl(uint64_t x, int n) {
  uint32_t lo = (uint32_t)x, hi = (uint32_t)(x >> 32);   /* (>> 32 of a 64-bit: a register move) */
  if (n == 0) return x;
  if (n >= 32) hi = lo << (n - 32), lo = 0;
  else hi = hi << n | lo >> (32 - n), lo <<= n;
  return (uint64_t)hi << 32 | lo;
}

uint64_t __aeabi_llsr(uint64_t x, int n) {
  uint32_t lo = (uint32_t)x, hi = (uint32_t)(x >> 32);
  if (n == 0) return x;
  if (n >= 32) lo = hi >> (n - 32), hi = 0;
  else lo = lo >> n | hi << (32 - n), hi >>= n;
  return (uint64_t)hi << 32 | lo;
}

int64_t __aeabi_lasr(int64_t x, int n) {
  uint32_t lo = (uint32_t)x;
  int32_t hi = (int32_t)((uint64_t)x >> 32);
  if (n == 0) return x;
  if (n >= 32) lo = (uint32_t)(hi >> (n - 32)), hi >>= 31;
  else lo = lo >> n | (uint32_t)hi << (32 - n), hi >>= n;
  return (int64_t)((uint64_t)(uint32_t)hi << 32 | lo);
}
