/* doghang_dead: doghang.c's dead loop (calls nothing at all): the IWDG resets the radio in about
   30 s, and the next boot says `K6 WDOG on csr=... iwdg-reset`. API level 4.
   SPDX-License-Identifier: MIT */
#define DOGHANG 2
#include "doghang.c"
