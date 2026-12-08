/* string.h for RAM modules built by tools/mini_mod.py (the pi32v2 compiler has no C library):
 * the declarations shared C such as the sotto codec (c/fixed/) includes. A module that uses
 * them defines them itself (mod/mm_libc.h does).
 * SPDX-License-Identifier: MIT */
#ifndef MM_STRING_H
#define MM_STRING_H
#include <stddef.h>
void *memset(void *d, int c, size_t n);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
#endif
