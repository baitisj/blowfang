/* stdlib.h for RAM modules built by tools/mini_mod.py (the pi32v2 compiler has no C library):
 * the declarations shared C such as the sotto decoder (c/fixed/sotto_fx_dec.c) includes. A
 * module that uses calloc/free defines them itself, usually as macros for its own pool (mod/hssotto.c).
 * SPDX-License-Identifier: MIT */
#ifndef MM_STDLIB_H
#define MM_STDLIB_H
#include <stddef.h>
void *calloc(size_t n, size_t size);
void free(void *p);
#endif
