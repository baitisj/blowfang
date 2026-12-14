# The Mini's CPU clock for modules

The UV-5R Mini's image boots and stays at **48 MHz**. A RAM module that needs more speed asks
for it with `radios/uv5rmini/mod/cpu_clk.h` and puts the image's clock back before it returns:

```c
#include "cpu_clk.h"

int got = cpu_clk_set(api, 120);   /* 48, 96 or 120: the MHz now, or 0 if refused */
unsigned now = cpu_clk_mhz();      /* read back from the clock registers */
...
cpu_clk_restore(api);              /* the image's clock again, before mm_main returns */
```

A module that ends by the watchdog needs no restore: the reset boots the image at 48 MHz.

## How it works

The system PLL already runs at 480 MHz, with a 192 MHz output. `CLK_CON2` (0x1E0014) picks the
CPU's clock from the PLL, and `SYS_DIV` (0x1E0008) keeps the slow bus (lsb) at 40-48 MHz,
which the 2.4 GHz radio needs.

| MHz | CLK_CON2 [5:0] | SYS_DIV lsb |
| --- | --- | --- |
| 48 | 0x20 (192 MHz / 4) | /1 (the boot state) |
| 96 | 0x10 (192 MHz / 2) | /2 = 48 MHz |
| 120 | 0x23 (480 MHz / 4) | /3 = 40 MHz |

After every change, `cpu_clk_set` and `cpu_clk_restore` call `api->bus_retime` (level 6 and
later). The image times the BK4829's bus with a CPU loop, so it must time it again after the
clock changes. `cpu_clk_set` refuses if the registers aren't the boot clock it was measured
from.

JieLi's own clock code (`clk_early_init` + `clk_set`, used by `mod/hs_clk.h` in the headset
modules) also reaches 96 and 120 MHz. But it deafens the 2.4 GHz receiver until a reset (run
mini-13cm-vid-s), so 13 cm modules use this header instead.

## Bench results

- **mini-cpuclk-a** (12-14, `mod/cpuclk.c`, image 10): 149 cycles of 48 → 96 → 120 → 48 MHz in
  170 s.
  - Loop counts were 48 / 96 / 120 (exact).
  - The BK4829's bus had 0 bad words out of about 180,000 written to and read back from 0x38. The
    bus retimed to a 10 / 19 / 25 wait.
  - RSSI on 145.750 MHz was the same at every speed, within 0.3 counts, both quiet (121) and
    with a Pluto carrier at -30 dB (201).
  - After the restore, the image read 48 MHz again.
- **FSTV round 4b** (runs mini-13cm-vid-r5b-r5l, `VID_CLKD` 4/6, the same registers): the 13 cm
  receiver syncs the picture at 96 and 120 MHz.
  - At 120 MHz the test card ran at 10.5-11 fps. The Steamboat loop (run r6c) did the same.

## Who uses it

- `mod/surf.c -D SURF_CPU_MHZ=48|96|120` (default 0: the clock left alone). SURF sets it after
  the FM receiver has started and restores it before it returns.
