# The UV-32 base in C

The UV-32's own firmware, MIT: SURF on the shared BK4819/BK4829 receive core
([docs/bk-core.md](../../../docs/bk-core.md), stage 4). Receive only.

**Emulator only.** It was built before the radio arrived, so nothing here has run on a radio. It
is not to be flashed before the bring-up image ([`../bringup`](../bringup)) has confirmed the pins
and the keys on the radio itself.

    make -C radios/uv32 base          # build/base.bin (about 20 KB of the 120 KB app area)
    python3 -m pytest tests/test_uv32_base.py

![SURF on the emulated UV-32](surf-emulated.png)

## What is in it

| File | What |
| --- | --- |
| `start.c`, `base.ld` | the app's two-word header, the reset handler, the stack probe; the stack is the 4 KB under the bootloader's interrupt jump table (0x20001000), `.data` and `.bss` sit above it |
| `plat.c` | pins, time (SysTick alone, polled), the battery's converter |
| `rt.c` | the divide and memory helpers a Cortex-M0 build calls (no library is linked) |
| `con.c` | the console on the K-plug cable: the banner on `?`, a reset on the bootloader's command 42 |
| `panel.c` | the 240 x 320 panel on its 8-bit parallel bus |
| `keys.c` | the key matrix, as SURF's key codes |
| `bk.c` | the RF chip's pins, its start-up by chip ID, a tune with the receive path |
| `text.c` | the 6x10 and 10x20 fonts (the UV-21 base's glyphs) |
| `surf.c` | SURF: the UV-21's `uv21_surf.c`, included with this radio's layout |
| `main.c` | the boot order |

Shared, not copied: `c/common/bk4829.c` (the bus and the receive-only gate), `bk_rx.inc` (the
receiver), `bk_start.inc` (the start-up words by chip ID, new with this base), `surf_core.inc` and
`surf_rx1.inc` (SURF's scale and its one-receiver state machine), `radios/uv21/surf/uv21_surf.c`
(SURF's screen and keys) and `radios/uv21/base/mono_glyphs.h`.

## The screen

SURF is the UV-21's, laid out for a screen with nearly four times the dots, each about half the
size: 63 bins of 4 rows each, labels and the title in the 6x10 font, the frequency and its level
in the 10x20, bars up to 60 dots, and a history strip of 136 sweeps. `uv21_surf.c` gained
`SCR_W`, `SURF_COLS` and an overridable `HN` for this; the UV-21's own object code is unchanged
byte for byte. There is no frame buffer: every fill, line of text and strip column is a window
opened and closed.

## The keys

| Key | In SURF |
| --- | --- |
| digits, `*`, `#` | as on the UV-21 (zoom 1/3, demodulator 4, centre 5, gain 7/8/9, hold 0, `*` the squelch and waterfall modes, `#` the step; held `#`: type a frequency) |
| UP / DOWN | tune one channel; held: repeats |
| OK | say the bar's frequency and level on the cable; held: the CW wake listens here |
| Back | leave a typed range |
| upper / lower side key | jump to the next peak up / down |
| P1 | the next band; held: CUSTOM centred here |
| P2 | type a custom range |

The knob (PC8 / PC9) and PTT are not read yet.

## What it never does

`tests/test_uv32_base.py` checks each on the emulated board:

- no RF chip write but through the receive-only gate: REG_36 only ever "PA off", REG_30 only the
  receiver's states, no transmit switch on the chip's GPIOs;
- the transmit paths (PC1, PC2) and the transmit lamp (PC6) are never driven;
- no flash register is written, no interrupt is enabled, the clocks stay as the bootloader left
  them;
- the SPI flash is left asleep (stock keeps it there; awake it is said to stop the power switch).

## Where the facts come from

- Pins: [`../bringup/board.h`](../bringup/board.h) and `hw.h`. Every one is from the WaveX
  project's hardware notes, and three more facts are read from its source (GPL-3: facts only, no
  code): which matrix position is which key, PC0 being the VHF receive path and PC3 the UHF one,
  and PC4 high switching the speaker amplifier on.
  [docs/uv32-characteristics.md](../../../docs/uv32-characteristics.md) has them all, each marked
  as documented, not measured.
- The register map: the STM32F0's, which the FT32F072 is said to follow. Only SysTick, GPIO,
  USART1 and the ADC are used.
- The RF chip's start-up words: Baofeng's own for a BK4829, read from the UV-21 Pro's stock image.
  They stand in until the UV-32's dump shows what its stock firmware sends.

## Not there yet

- **A BK4819.** There are no start-up words for it: the base says `rf id=4819 start=none`, leaves
  the chip as it woke and still runs SURF, which then hears nothing. The radio's dump decides.
- **The calibration.** The crystal trim (SPI flash 0xF216) is not read: the SPI flash stays
  asleep, and the base says `xtal=8` (no correction).
- **The level in dBm.** SURF uses the UV-21's offset (-174); this radio's is not measured. The
  bars and the squelch work on the level over the floor, so they don't depend on it.
- **Interrupts, and with them RAM modules.** Receiving on the cable is a poll, good for `?` and
  command 42. Modules over the cable need the serial interrupt, which on this chip goes through
  the bootloader's jump table; the dump shows how.
- The knob, PTT, the battery's thresholds, a backlight timer, GPS, Bluetooth, the FM chip.
- **Speed.** The strip is redrawn whole after each sweep: 34,000 dots, about 20 ms by estimate.
  Measured on the radio first, then worth a look.
