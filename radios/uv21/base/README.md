# The UV-21 Pro base in C

The C base that replaces the Rust port in [`../fw`](../fw) (GPL-3, from bf-5rh-firmware-open),
one stage at a time, following the plan "Blowfang: from Rust to C, radio by radio", step 1. MIT.

    make -C radios/uv21 base          # build/base.bin (the 60 KB app area at most, checked)
    python3 -m pytest tests/test_uv21_base.py tests/test_uv21_equiv.py

## How it is written

From facts, not translated from the Rust source:

- what the running Rust image does, recorded in the emulator by
  [`sim/uv21/equiv.py`](../../../sim/uv21/equiv.py): every RF chip transaction, panel command,
  console line, SPI flash command, pin change and peripheral setup, and black-box probes of it
  (for example: the power switch's sense line reading "off" at boot is not trusted);
- the AT32F421 reference manual's register map;
- code the project already owns: the bring-up image ([`../bringup`](../bringup), the board's
  pins in `board.h`), the 120 MHz clock switch in [`../mod/clk120.c`](../mod/clk120.c) (run on
  the radio), [`../surf`](../surf), `c/common`, and `tools/uv21_kdh.py` (the bootloader's frames).

[`FACTS.md`](FACTS.md) keeps the measured facts the C is written from, and which of `../fw`'s files
came from upstream and which this project added, and marks the few facts that had to be read off
`../fw` (bit timing, masks, key timings, the settings layout). Nothing here is copied or paraphrased from `../fw`. Anything that ever has to be derived from GPL-3
code goes in a folder of its own, labelled GPL-3, never here and never in `c/common`.

## Stages

`STAGE` names the last one done; `tests/test_uv21_equiv.py` runs the whole Rust vs C script from
stage C on.

| Stage | Adds | Done when |
|-------|------|-----------|
| A boots (done) | start-up and stack probe (`start.c`), 120 MHz from HICK (`clock.c`), the console and the bootloader's command 42 (`con.c`), uptime (`uptime.c`), power latch and sense (`main.c`) | `tests/test_uv21_base.py`: boots, start line first, the Rust port's clock/serial/timer/vector setup, command 42 resets at any moment, the sense line's guard |
| B drivers (done) | BK4829 bus and receive-only gate in one place (`c/common/bk4829.c`, shared, host test under sanitizers) with the board pins and stock setup (`bk.c`), SysTick waits (`delay.c`), panel (`panel.c`), read-only SPI flash with the calibration, settings and battery thresholds (`nor.c`), keys (`keys.c`), battery (`adc.c`), backlight timer (`main.c`) | `tests/test_uv21_base.py`: the boot equals the Rust port's in every stream, with the fast bus and bit by bit, on a blank and a calibrated SPI flash; the gate on every write; key numbers, SURF's key events, the backlight delay |
| C SURF | the glue to `../surf/uv21_surf.c`, fonts, TUNE, squelch and monitor keys, CW wake | the whole equivalence script and `test_uv21_surf.py` |
| D modules | the 12 KB arena, `um` cable lines, signed modules, modules over the air | `test_uv21_mod.py`, `test_uv21_mod_air.py`, sotto, `apiprobe` |
| E swap | `../fw` removed; one hands-free flash with a flash back to the last Rust image | on the radio |

## Where it differs from the Rust port on purpose

- A fault, or an interrupt nothing handles, resets the MCU instead of hanging, so the bootloader
  gets command 42 again with no hands.
- The console's banner says `port c1` (the Rust port says `port 21`); the equivalence test masks
  the name and the build id.
- The receive-only gate looks at the register number the chip will see (bits 7 and up dropped
  first); the Rust port's gate compared the whole byte, so a write to 0xB0 would have reached
  REG_30 ungated (no caller does that).
- A microsecond wait longer than SysTick's 24 bits (139,810 us) goes in pieces; the Rust port's
  wraps (it never asks for one that long).
- Stage B only: with no SURF yet, the base idles polling the keys every millisecond and prints
  `surf key c=NN` for each event SURF will get, for the tests.

For the emulator's fast RF bus the base names its entry points `bk_read_reg`, `bk_write_bits` and
`delay_us` (register in R0, value back in R0), and the USART1 handler `USART1`.
