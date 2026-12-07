/* mm_arena.h: where a Mini RAM module lives. Numbers only: the link scripts read this file
 * too. SPDX-License-Identifier: MIT */
#ifndef MM_ARENA_H
#define MM_ARENA_H
#define MM_ARENA 0x00010000            /* where a module's image is put */
#define MM_ARENA_SIZE 0x00016000       /* 88 KB: the image, then the module's own RAM */
#endif
