/* mod_core (c/common/mod_core.c): a module image's header and tag checks, the first thing a radio
 * does with bytes that came off the air. Built with a fixed test key (-DMC_KEY=...). libFuzzer
 * reads the tag it's compared with out of the comparison, so it also gets past the tag and into
 * the replay rule: that's its coverage, not a forgery (a radio's key isn't in its compares'
 * reach). Nothing accepted is run.
 * SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <string.h>
#include "../mod_core.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
  uint8_t *a = malloc(size ? size : 1);   /* exact size: a read past n is caught */
  memcpy(a, data, size);
  (void)mc_tag(a, (unsigned)size, "K6M", 20);
  (void)mc_tag(a, (unsigned)size, "U2M", 20);
  (void)mc_check(a, (unsigned)size, "K6M", 20);
  free(a);
  return 0;
}
