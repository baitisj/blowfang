/* SPDX-License-Identifier: MIT
 * Small things the system image's files share. */
#ifndef MINI_SYS_H
#define MINI_SYS_H
#include "../core/jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

#define SYS_NUM "11"               /* the image's number, in every line it says */
#define SYS_PFX "BFSY " SYS_NUM " "

/* a short wait counted in loop passes, for pin and bus timing (no clock needed) */
static inline void sys_wait(u32 n)
{
    for (volatile u32 i = 0; i < n; i++)
        ;
}

/* a pin as a plain output: no pulls, its input buffer on */
static inline void out_plain(u32 port, u32 pin, int level)
{
    u32 m = 1u << pin;

    PORT_PU(port) &= ~m;
    PORT_PD(port) &= ~m;
    PORT_DIE(port) |= m;
    pin_out(port, pin, level);
}

#endif
