/* loud_host: [S12] loud.h on this machine, for tests/test_uv21_sotto.py: int16 on stdin, int16 out.
   SPDX-License-Identifier: MIT */
#include <stdio.h>
#include "loud.h"

int main(void) {
  int16_t x;
  int32_t env = 0;
  while (fread(&x, 2, 1, stdin) == 1) {
    int32_t y = loud(x, &env);
    if (y > 32767 || y < -32768) return 1;
    x = (int16_t)y;
    fwrite(&x, 2, 1, stdout);
  }
  return 0;
}
