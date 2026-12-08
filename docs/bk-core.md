# The shared BK4819/BK4829 receive core (R48 + S1C)

Jeff, 2026-12-08: "I think we're far enough along" to build the common core across the BK radios,
with the UV-21, Mini, UV-32 and RT-950 threads consulted. It has two parts:

- **R48**: one receive driver for the BK4819/BK4829 chip family.
- **S1C**: one state machine for the one-receiver SURF.

Both are MIT C in `c/common`, written fresh from facts, with a Gemini review per stage. They run
emulator-only until Jeff gives a flash line.

## Where each radio stands

| Radio | Chip | Language | Licence of its radio code | Reaches the chip through |
| --- | --- | --- | --- | --- |
| UV-21 Pro | BK4829 | C base (Rust gone, #385) | MIT | `c/common/bk4829.c` bus and gate; `uv_api_t.fd_read/fd_write` for SURF |
| UV-5R Mini | BK4829 | C (JieLi clang) | MIT in `system/`, `mod/`; `fw/` is GPL-3 (facts only) | `system/rf.c` (has the transmit gate); `mini_mod.h` for modules |
| UV-32 | BK4819 or 4829, by batch | C (`radios/uv32/base`, emulator only) | MIT | `c/common/bk4829.c` bus and gate; `uv_api_t.fd_read/fd_write` for SURF |
| RT-950 Pro | 2 x BK4829 | C | GPL-3 (`port/`, `src/surf2.c`) | jm's driver, one bus, CS per chip |
| UV-K6 | FD6818 (= BK4819) | Rust base, C modules | GPL-3 base, MIT modules | `fd6818.rs`; `radio_api.h` for modules |

The K6 joins last, when a new K6 feature gives a reason to move its base to C (Jeff, 12-07).

## What already is shared

- `bk4829.{c,h}`: the bit-banged bus and the receive-only gate, in one place.
- `bk_power.{c,h}`: the factory PA tables. It is used only by radios that transmit.
- `surf_core.inc`: SURF's scale, sweep of one bin, floor, peaks and carets. It is used by the K6
  module, the RT-950 and the UV-21, and the Mini gets it through `uv21_surf.c`. It also holds the
  REG_47 AF words and the REG_13 gain table.
- `uv21_surf.c`: the one-receiver state machine (listen first, sweep while quiet, park on a signal,
  hush on every retune; fast passes, wake look, the four `*` modes). The Mini includes it whole.
  `surf2.c` on the RT-950 is a GPL-3 copy of the same machine, in its own words.

## R48: the receive driver

The driver is `c/common/bk_rx.inc`. It is an `.inc` of `static inline` functions so both kinds of
build can take it, and whatever a file doesn't call costs nothing, even under `-Wall -Werror`:

- A RAM module is one source file, so it `#include`s the driver.
- An image includes it in the file that needs it.

The constants are always there: the REG_47 AF words, the REG_43 filters, the REG_30 states, the
REG_13 gain table, the squelch registers and the crystal table. The register functions come only
once the includer says how to reach the chip:

```c
#define BK_H const uv_api_t *                      /* the handle's type */
#define BK_RD(h, c, reg) (h)->fd_read(reg)        /* chip c: 0 on a one-chip radio */
#define BK_WR(h, c, reg, v) (h)->fd_write(reg, v)
#include "../../../c/common/surf_core.inc"       /* (which includes bk_rx.inc) */
```

So there is no function pointer table and no context struct. The same calls work in each place:

- through the UV-21 base's bus (`bk_write_reg`, behind its gate);
- through a module API whose `fd_write` returns `int` (the K6);
- for either of the RT-950's chips (`rf_write(c, ...)`).

The driver is made of building blocks, not one fixed tune, because the radios' tune orders differ
and every radio's current RF stream must stay identical:

| Function | What it does |
| --- | --- |
| `bk_rx_word(hz, idx)` | The frequency word in 10 Hz units, with the crystal correction (index 0-16, 8 = none, 0.5 ppm a step: the UV-21's and the UV-32's factory byte). It is split so it can't overflow, and is exact against 64-bit arithmetic. |
| `bk_rx_freq` | REG_38 then REG_39. |
| `bk_rx_arm(first)` | REG_30 `first`, then `0xBFF1`. `first` always loses REG_30's transmit bits. |
| `bk_rx_demod` | FM, AM or zero-IF DSB: REG_3D (only once a zero IF has been used), REG_73's AFC bit. It returns the REG_47 word. |
| `bk_rx_squelch` | Opens all the way (saving REG_4D/4E/4F/78 first), or puts them back. |
| `bk_rx_gain` | The AGC as the firmware had it, or REG_13/7E fixed from `GAINS`. |

Each function keeps the radios' order of reads and writes exactly.
`c/common/bk_rx_host.c` and `tests/test_bk_rx.py` check each one under ASan and UBSan. They
also check that no function writes REG_36 or REG_33, or REG_30's transmit bits.

Not shared yet, because the radios differ and each difference needs its own fact:

- the narrow filter: the UV-21's stock `0x4008` against the K6's and jm's `0x4048`, both defined;
- the dBm offset: the UV-21 SURF uses -174, the RT-950 -160;
- the RT-950's demod extras (REG_31/42/2A/2B) and its ~50 us wait inside the arm;
- the start-up tables. The UV-21 and the Mini send the same Baofeng words. The RT-950 sends
  Radtel's, with its receive overrides REG_1C 07C0, REG_43 3028, REG_48 B2BF and REG_37 9F1F.

BK4819 and BK4829 need different start-up values. WaveX's notes say a 4819 is deaf on the 4829
values, and the audio values differ too. So the tables, when they come, are opt-in per file and
chosen by REG_00.

The driver never writes REG_36 (PA), never sets REG_30's transmit bits, and never drives REG_33's
GPIOs. Transmitting stays behind each radio's own gate: the Mini's image gate, the receive-only
gate in `bk4829.c`, and the RT-950's rx-only patch.

These stay board facts, outside the driver:

- the band and path pins: the UV-21's PA13/PA14 and GPIO5/6, the RT-950's PB0/PE12/PE13 + PC4,
  and the Mini's `system/rf.c`;
- audio power;
- which chip owns which band;
- the SPI calibration addresses.

## S1C: the one-receiver SURF

`c/common/surf_rx1.inc` holds `uv21_surf.c`'s state machine:

- `check_bar`, `sweep_step`, `park_step` and `listen`: listen first, sweep while the middle is
  quiet, park and play on a signal, hush on every retune;
- `watch` and `fast_step`: the fast passes;
- `hold_step`: hold;
- `wake_look`: the CW wake;
- `hget` through `hist_col`: the history strip's ring of levels;
- `moved`.

The RT-950's `surf2.c` held a GPL-3 copy of the same functions. Diffed, it differed in only five
places, so both now include the one file, and those five places are hooks:

| Hook | What it does |
| --- | --- |
| `SR_MOVED` | The RT-950 picks its receiving chip. |
| `SR_WAKE_HZ` | Where the wake channel comes from. |
| `SR_NO_WAKE` | The RT-950's PTT. |
| `SR_OTHER` | The RT-950's wake look on the other chip. |
| `SR_WOKE` | The UV-21 tells its firmware. |
| `SR_NARROW` | The narrowest filter for a parked DSB or CW listen. |
| `SR_COL_PUSHED` | The RT-950 counts columns. |

The Mini gets it through `uv21_surf.c`.

What stays per radio:

- the screen: the UV-21's 128x160, the Mini's colour stripes, the RT-950's 240x320;
- the keys;
- the chip glue (`read_at`, `audio`, `hush`, ...);
- the pacing constants;
- the `sf_t` fields.

Later, when the UV-32 port comes:

- Two ways to move. `tune(hz, wide)` is the full set-up, about 30 ms on the Mini with the band
  switch. `hop(hz, settle_us)` moves only the frequency; the Mini's ultra scan lives on it. A hop
  must never cross a band switch or a chip boundary, such as 300 MHz on the UV-21 and RT-950:
  the machine tunes there and paces for it.
- Per-radio pacing as data: `CHK_MS`, `WAKE_MS` and the settle time. The RT-950's sweep wait is
  still being chosen (3 ms now, stock 10 ms).
- `poll()` called often, with every pixel block closed between calls. The Mini answers its cable
  words and screen grab at poll.
- No framebuffer: the UV-32 has about 16 KB RAM, so drawing goes in spans through the radio's
  hooks.
- No interrupts of its own: the UV-32 is an M0 whose loader owns the vectors.
- The tall 240x320 screen could be shared by the RT-950 and the UV-32.

## Stages and gates

Each stage is one PR, reviewed by Gemini. It may land before the UV-21's pending radio check;
that thread refills its hashes.

1. **R48a.** `bk_rx.inc`. The UV-21 base's tune, and the chip calls of the UV-21's and the K6's
   SURF (squelch, gain, demod), move onto it. The RT-950's `surf2.c` gets the constants through
   `surf_core.inc`.
   - Gates: `test_uv21_equiv` against the recorded Rust runs; `test_uv21_base`; `test_uv21_surf`
     (pixels, and `am_gain`/`squelch` write for write); `test_uv21_mod`; `test_uv21_sottorx`;
     `test_k6_surf`; `test_rt950_surf`; `test_bk_rx`.
   - Images need not stay byte-identical. The Mini's SURF module includes `uv21_surf.c`, so it
     changes too: same size by default, +8 B at level 2. Its CI builds it with JieLi's clang.
2. **S1C.** `surf_rx1.inc` out of `uv21_surf.c`, and the RT-950's `surf2.c` drops its copy for
   it. The Mini's `mod/surf.c` comes along, since it includes `uv21_surf.c`.
   - Gates: the UV-21 streams and pixels stay equal; `test_rt950_surf` and `test_rt950_board`;
     the Mini's CI module and simulator steps.
3. **RT-950 chip calls.** Done for SURF's own calls: `surf2.c`'s demod, squelch, gain and AM FIX
   gain go through `bk_rx` on the receiving chip (same writes, same order; the image is +48 B, with
   `squelch` kept out of line so `-Os` doesn't copy it into its three callers). The chip switch's
   put-backs (REG_47/48/3D/73 on the old chip) stay in `surf2.c`: they are the RT-950's two-chip
   facts.
   - Not moved: the tune. `port/jm_glue.c` still tunes through jm's `bk4829_set_frequency` (with
     the demod extras REG_31/42/2A/2B and the ~50 us wait) and keeps `rx_state()` and the bench's
     cable pokes (p/r/w/t/s/d). Moving it onto `bk_rx_freq`/`bk_rx_arm` changes what the radio
     receives with, so it waits for a radio check, with `rx-expected.py`'s register table as the
     gate.
   - Gates: `sim/rt950` and the board tests.
4. **UV-32.** Built ahead of the radio, on the emulated board only: `radios/uv32/base` is a C
   base whose main screen is `uv21_surf.c` (so `surf_rx1.inc`, `surf_core.inc` and `bk_rx.inc`)
   on the 240x320 screen, with the chip reached through `c/common/bk4829.c`.
   - `bk_start.inc`: the start-up words, chosen by REG_00. `bk_start(h, c, id)` writes the
     BK4829's sequence (Baofeng's, as the UV-21's stock firmware sends it) and returns 1; for any
     other ID it writes nothing and returns 0, and the caller says so. The BK4819's table is
     added when a radio with that chip (or its stock firmware) is read: until then such a radio
     runs on the chip's reset values, which the image reports as `start=none`.
   - The UV-21's base still carries its own copy of the BK4829 words in `radios/uv21/base/bk.c`.
     Moving it onto `bk_start.inc` is a later, byte-for-byte change with `test_uv21_base` as the
     gate.
   - `uv21_surf.c` learned a second screen size: the width (`SCR_W`, 128 unless the radio says),
     the column layout (`SURF_COLS`) and the strip length (`HN`) can now be given by the
     includer, and a history bin may be more than 2 rows tall. With nothing defined the UV-21's
     object code is byte for byte what it was.
   - Gates: `tests/test_uv32_base.py` (the image on the emulated board: what it writes to the
     chip and to which pins, the screen, the keys, the cable, the wake), the UV-21's and the
     Mini's SURF tests unchanged.
   - Open until the radio is here: which chip it has, the pins and keys (the bring-up image
     confirms them first), the level offset, and interrupts through the loader's RAM table.

Not in scope: transmit, the Mini's link gears (the default gain 0x00E0 against the gears' 0x00C0
is still open with Jeff), the Mini's `system/rf.c` (the Bluetooth threads' image 8 is in flight
there), and the K6's Rust base.
