/* The UV-32 base in C: the run-time helpers clang calls on a Cortex-M0, which has no divide
 * instruction (the ARM EABI's __aeabi_uidiv, uidivmod, idiv, idivmod), and the memory helpers it
 * may call for a struct copy or a cleared array. Written here; the image links no library.
 * SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <stdint.h>

uint32_t __aeabi_uidiv(uint32_t n, uint32_t d);
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d);
int32_t __aeabi_idiv(int32_t n, int32_t d);
uint64_t __aeabi_idivmod(int32_t n, int32_t d);
void *memcpy(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
void __aeabi_memcpy(void *d, const void *s, size_t n);
void __aeabi_memcpy4(void *d, const void *s, size_t n);
void __aeabi_memcpy8(void *d, const void *s, size_t n);
void __aeabi_memclr(void *d, size_t n);
void __aeabi_memclr4(void *d, size_t n);
void __aeabi_memclr8(void *d, size_t n);
void __aeabi_memset(void *d, size_t n, int c);

/* quotient and remainder, shift and subtract; a divide by zero gives 0 and the number back */
static uint32_t divmod(uint32_t n, uint32_t d, uint32_t *rem) {
  uint32_t q = 0;
  if (d) {
    for (int i = 31; i >= 0; i--) {
      if ((n >> i) >= d) {
        n -= d << i;
        q |= 1u << i;
      }
    }
  }
  *rem = n;
  return q;
}

uint32_t __aeabi_uidiv(uint32_t n, uint32_t d) {
  uint32_t r;
  return divmod(n, d, &r);
}

/* the EABI wants the quotient in r0 and the remainder in r1: a 64-bit return is exactly that */
uint64_t __aeabi_uidivmod(uint32_t n, uint32_t d) {
  uint32_t r, q = divmod(n, d, &r);
  return (uint64_t)r << 32 | q;
}

static uint32_t mag(int32_t v) { return v < 0 ? 0u - (uint32_t)v : (uint32_t)v; }

int32_t __aeabi_idiv(int32_t n, int32_t d) {
  uint32_t r, q = divmod(mag(n), mag(d), &r);
  return (int32_t)((n < 0) != (d < 0) ? 0u - q : q);
}

uint64_t __aeabi_idivmod(int32_t n, int32_t d) {
  uint32_t r, q = divmod(mag(n), mag(d), &r);
  if ((n < 0) != (d < 0)) q = 0u - q;
  if (n < 0) r = 0u - r;                    /* the remainder takes the dividend's sign */
  return (uint64_t)r << 32 | q;
}

void *memcpy(void *d, const void *s, size_t n) {
  uint8_t *a = d;
  const uint8_t *b = s;
  while (n--) *a++ = *b++;
  return d;
}

void *memset(void *d, int c, size_t n) {
  volatile uint8_t *a = d;                  /* (volatile: the loop must not become a memset call) */
  while (n--) *a++ = (uint8_t)c;
  return d;
}

void __aeabi_memcpy(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy4(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memcpy8(void *d, const void *s, size_t n) { memcpy(d, s, n); }
void __aeabi_memclr(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr8(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memset(void *d, size_t n, int c) { memset(d, c, n); }
