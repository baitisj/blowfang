# The UV-21 Pro base in C

The UV-21 Pro's firmware. It replaced the Rust port that was in `../fw` (GPL-3, from
bf-5rh-firmware-open) one stage at a time, following the plan "Blowfang: from Rust to C, radio by
radio", step 1; the Rust port left the tree at stage E (`git log -- radios/uv21/fw`). MIT.

    make -C radios/uv21 base          # build/base.bin (the 60 KB app area at most, checked)
    python3 -m pytest tests/test_uv21_base.py tests/test_uv21_equiv.py tests/test_uv21_surf.py

## How it is written

From facts, not translated from the Rust source:

- what the running Rust image did, recorded in the emulator by
  [`sim/uv21/equiv.py`](../../../sim/uv21/equiv.py) (kept since stage E as
  [`tests/data/uv21/rust`](../../../tests/data/uv21/rust)): every RF chip transaction, panel command,
  console line, SPI flash command, pin change and peripheral setup, and black-box probes of it
  (for example: the power switch's sense line reading "off" at boot is not trusted);
- the AT32F421 reference manual's register map;
- code the project already owns: the bring-up image ([`../bringup`](../bringup), the board's
  pins in `board.h`), the 120 MHz clock switch in [`../mod/clk120.c`](../mod/clk120.c) (run on
  the radio), [`../surf`](../surf), `c/common`, and `tools/uv21_kdh.py` (the bootloader's frames).

[`FACTS.md`](FACTS.md) keeps the measured facts the C is written from, and which of `../fw`'s files
came from upstream and which this project added, and marks the few facts that had to be read off
`../fw` (bit timing, masks, key timings, the settings layout). Nothing here is copied or
paraphrased from `../fw`. Anything that ever has to be derived from GPL-3 code goes in a folder of
its own, labelled GPL-3, never here and never in `c/common`.

## Stages

`STAGE` names the last one done. Until stage E, `tests/test_uv21_equiv.py` and
`tests/test_uv21_base.py` ran the Rust port and the C base side by side, and `test_uv21_surf.py`,
`test_uv21_mod.py` and `test_uv21_sottorx.py` ran every test on both images. Since stage E they
hold the C base to the Rust port's record (`tests/data/uv21/rust/`, made from the stage D head).

| Stage | Adds | Done when |
|-------|------|-----------|
| A boots (done) | start-up and stack probe (`start.c`), 120 MHz from HICK (`clock.c`), the console and the bootloader's command 42 (`con.c`), uptime (`uptime.c`), power latch and sense (`main.c`) | `tests/test_uv21_base.py`: boots, start line first, the Rust port's clock/serial/timer/vector setup, command 42 resets at any moment, the sense line's guard |
| B drivers (done) | BK4829 bus and receive-only gate in one place (`c/common/bk4829.c`, shared, host test under sanitizers) with the board pins and stock setup (`bk.c`), SysTick waits (`delay.c`), panel (`panel.c`), read-only SPI flash with the calibration, settings and battery thresholds (`nor.c`), keys (`keys.c`), battery (`adc.c`), backlight timer (`main.c`) | `tests/test_uv21_base.py`: the boot equals the Rust port's in every stream, with the fast bus and bit by bit, on a blank and a calibrated SPI flash; the gate on every write; key numbers, SURF's key events, the backlight delay |
| C SURF (done) | the glue to `../surf/uv21_surf.c` (`surf.c`: keys, housekeeping, power switch, alive line, CW wake), the 5x5, 6x10 and 10x20 fonts (`text.c`, `mono_glyphs.h`), the tune and the front end's band switch modes (`bk.c`) | the whole equivalence script but the cable question (stage D) equals the Rust port's in every stream and every panel pixel, also bit by bit and with a calibration; every test in `test_uv21_surf.py` on both images |
| D modules (done) | the 12 KB arena shared by SURF, modules and the receiver (`surf.c`), the `um` cable lines and signed modules over the cable and the air (`umod.c`, `c/common/mod_core.c`), the sotto 1200 receiver's glue and screen (`sotto.c`, `../sotto`), 64-bit shift helpers (`rt.c`) | the whole equivalence script equals the Rust port's; `test_uv21_mod.py`, `test_uv21_sottorx.py` and `test_uv21_surf.py` on both images |
| E swap (code done; the radio check waits on Jeff's go) | `../fw`, its CI step and `make port` removed; tests on the C base alone, held to the Rust port's record; `sim/uv21`, SoapyFang, `test_uv21_port.py` and the Mini's font generator moved onto the base; the radio-common crate's host tests moved to the K6 workflow | every UV-21 test green with no Rust for this radio; on the radio: one hands-free flash of the CI artifact, its checks, and a hands-free flash back to the last Rust image |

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
- The crystal trim's product is split so it cannot wrap (the Rust port's 32-bit one wraps from
  1.0737 GHz with the largest trim); below that the words are the same.
- Stage C, after Gemini's review: GPIO5/6 of the RF chip go low when the 6 key leaves a mode that
  drove them (the Rust port left GPIO6 high after UHF, also on VHF); SURF's milliseconds wrap at
  2^32 (uptime / 10 jumped back to 0 after 4.97 days); a 5x5 line that starts left of the screen
  still draws its right end (the Rust port's coverage ran from its first character, off screen);
  text, fills and pixel windows far off the screen cannot overflow `int`; pixels and the window's
  end go only to a window that was opened.
- Stage D, after Gemini's review: a module from the air runs only as a whole image at an 8-aligned
  place (its length the header's, its entry inside the code and even), as mc_check already
  required of it where it landed; the Rust port checked only the magic.
- Text and console lines are bytes: each byte over 0x7F draws as `?` and goes to the console as
  it is. The Rust port turned a string that wasn't UTF-8 into a single `?` and drew a UTF-8
  character as one `?`. SURF only writes ASCII.
- RAM: the 12 KB arena, as the Rust port's; about 3 KB of stack stays untouched (the Rust port's
  2.3 KB).

For the emulator's fast RF bus the base names its entry points `bk_read_reg`, `bk_write_bits` and
`delay_us` (register in R0, value back in R0), and the USART1 handler `USART1`.
