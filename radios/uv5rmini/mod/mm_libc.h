/* mm_libc.h: memset, memcpy, memmove and memcmp for a RAM module that links C written for a C
 * library (the sotto codec). The compiler also calls memset and memcpy itself for struct
 * clears and copies. Include it once, in the module's one C file.
 * SPDX-License-Identifier: MIT */
#ifndef MM_LIBC_H
#define MM_LIBC_H
#include <string.h>

void *memset(void *d, int c, size_t n) {
  unsigned char *p = d;
  while (n--) *p++ = (unsigned char)c;
  return d;
}

void *memcpy(void *d, const void *s, size_t n) {
  unsigned char *p = d;
  const unsigned char *q = s;
  while (n--) *p++ = *q++;
  return d;
}

void *memmove(void *d, const void *s, size_t n) {
  unsigned char *p = d;
  const unsigned char *q = s;
  if (p < q)
    while (n--) *p++ = *q++;
  else
    while (n--) p[n] = q[n];
  return d;
}

int memcmp(const void *a, const void *b, size_t n) {
  const unsigned char *p = a, *q = b;
  for (; n; n--, p++, q++)
    if (*p != *q) return *p - *q;
  return 0;
}
#endif
