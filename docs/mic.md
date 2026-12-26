# The mic input in the base image

Jeff, 2026-12-23: "Go ahead and add the mic input in the base firmware image." This follows the
mic input plan: a shared mic interface and the transmit gate go into each radio's base image. The
reader's later stages (filters, AGC, the sotto encoder, SSB) stay in RAM modules.

## What every base gets

- **A mic call for modules.** It opens the mic (keyed), then 8 kHz samples arrive in a ring the
  module provides. The module reads them without waiting, and closes the mic when done. The call
  reports the source it got: the RF chip's converter stream (`MIC_GP0`), an ADC pin (`MIC_ADC`), a
  Bluetooth headset (`MIC_HEADSET`), or `MIC_NONE` on a radio with no route, so a module can fall
  back.
- **The transmit gate.** Live mic use (mic sotto, SSB from the mic) needs the RF chip's mic
  converter on while keyed with the PA on. The base allows that only under these limits:
  - The module keyed through the base's transmitter call (the K6: `tx_on`) at the radio's low
    power.
  - A frequency `mic_air_ok` takes. Since level 21 (Jeff's choice for the USB transceiver,
    2026-12-25) that is the US amateur 2 m, 1.25 m and 70 cm bands: 144-148, 222-225 and 430-450
    MHz (not 420-430: Lynden is north of Line A). Level 20 took 430-450 MHz and the standing
    145.750 / 223.440 MHz test channels only. Each limit sits 10 kHz in from the edge, so a
    signal stays inside. 6 m (50-54 MHz) joins only after an outboard
    low-pass filter is fitted and a harmonic check passes (`MIC_AIR_6M`).
  - Anywhere else the old rule holds: the mic only with the PA off.
  - REG_37 stays refused. From level 21, inside the gate and keyed, a module may write REG_36
    (the PA's level, for a polar SSB envelope), each field at most the radio's calibrated low
    power word (`mic_pa_ok`). So nothing goes above low power.
  - Every transmission still IDs as AG7EW. That is the module's part, as for any test
    transmission.
- **A claim on the parts.** While the base holds the mic's comparator and timers, a module can't
  take them, and the other way round.

## The shared part

`c/common/mic.h` and `mic.c` (MIT) don't touch any hardware:

- `mic_air_ok(hz)`: the transmit gate's frequencies.
- `mic_pa_ok(value, low)`: whether a REG_36 value stays at or under the low power word `low`.
- `mic_start`, `mic_feed`, `mic_read`: the sample feed for a radio that counts a 1-bit stream
  with two 16-bit counters (one free-running, one counting only while the stream is high).
  - Each pair of reads becomes an integrate-and-dump sample, 2 x high - elapsed.
  - The sample is scaled to the nominal step, so interrupt jitter doesn't modulate the level.
  - A read later than 1.5 steps fills the steps it covered.
  - A full ring drops the newest samples and counts them.
- Samples are signed at 8 kHz, ±24000 full scale, with the stream's offset left in.

Host test: `tests/test_mic.py` (on `c/common/mic_host.c`). It covers the gate's edges (70 cm,
the test channels, 2 m calling, airband) and the feed: scaling, jitter, fills, the 16-bit wraps
and a full ring. It also runs a modelled stream with ±40 clocks of jitter.

## The low end (to check on our radios)

Tyler's flux_radio commit ffe584b3 (2026-12-23) reports that the GP0 mic path loses about 10 dB
at 100 Hz, 8 dB at 200 Hz and 5 dB at 325 Hz, like one high-pass pole near 450 Hz. His fix is a
+12 dB bass shelf below 160 Hz, applied to the samples before the encoder.

- How he measured it isn't stated. His usual stimulus is an AIOC through the jack, so coupling
  capacitors may be part of the loss. The built-in mic's balance is unmeasured.
- The base hands modules the raw samples, so a reader that wants a flat low end applies its own
  shelf.
- On our 0x4819 K6 the check is one micgp0 take with 100, 200, 325 and 1000 Hz tones, comparing
  GP0 with PA11 in the same take. Compare the two paths, not absolute levels, since a bench HT's
  speaker plays little bass.
- That take ran on 2026-12-24: PA11 heard the tones, and the GP0 half read nothing (the
  comparator never saw PB1 high). Until the route works, the K6 backend below must not be
  flashed. `c/k6/mod/gp0diag.c` checks the pin and the comparator apart, receive only
  (`docs/k6-mic-probe.md`, "The first take, and gp0diag").
- gp0diag on the bench found every part working, keyed and in receive. The flat take was a
  micgp0 bug: it wrote a REG_33 value read before keying, the core refused it (keying lights the
  TX LED bit), and GP0 never drove PB1. Fixed, and a hands-free take reads the stream (rest +0.013,
  room noise). The base backend reads REG_33 fresh, so it never had the bug. The tone take
  found the GP0 route's low end within about 2 dB of the PA11 route's from 200 to 700 Hz, so the
  K6 backend is clear for the next base flash.

## The K6 (built)

- **Backend.** `c/k6/mic_k6.c` reads the FD6818's mic converter stream on GP0 (PB1). COMP1 watches
  it and gates TIM3, and TIM15 runs free (`c/k6/mod/gp0gate.h`, Tyler Carr's flux_radio PR 46,
  MIT, facts only). TIM15's compare 1 interrupt fires every 12,000 clocks (8 kHz), reads both
  counters and feeds the ring. That costs about 150 cycles a sample, under 2 % of the CPU.
- **The interrupt.** The K6 has no VTOR. The bootloader's table is mapped at rest, and it has no
  handler for TIM15. Our SRAM table (`hal::txdog`) is mapped only while keyed, so the mic opens
  only keyed: `irq_vector` points TIM15's slot at `mic_k6_isr` and refuses while the table isn't
  mapped. Keying down closes the mic first, and `txdog`'s return to rest masks TIM15 too, so the
  interrupt can never reach the bootloader's `b .`.
- **Module API level 20** (`c/k6/k6_mod.h`, `radios/k6/fw/src/app/pager.rs`):
  `mic(KM_MIC_OPEN | KM_MIC_READ | KM_MIC_CLOSE, buf, n)`.
  - Open sets REG_30's mic bit, REG_34 = 12 and REG_33 bit 8 clear, and puts them back on close.
  - The mic gains (REG_18, REG_7D) and the transmit audio mute (REG_50 bit 15) stay the
    module's, through `fd_write`.
  - `tx_off` and the module's return close the mic too.
- **Module API level 22** (`KM_MIC_OPEN_16K = 3`, `KM_MIC_HZ_16K = 16000`):
  - Opens the same GP0 capture at 16 kHz (TIM15 compare every 6,000 clocks) with a running 1-pole
    DC blocker (`mic_dc_block`, alpha = 1/512, ~5 Hz corner, same ±24000 full scale).
  - Existing `KM_MIC_OPEN` (0) stays 8 kHz with raw DC untouched so older modules behave identically.
  - `k6_tim15_isr` divides the 16 kHz interrupt by 2 for `ssbtx_k6` so the polar SSB player stays at
    8 kHz, and `sk_tick` skips redundant `REG_70` / `REG_36` SPI writes when unchanged.
- **The gate.** In `fd_write` and `tx_pa`:
  - The mic bit is taken with the PA on when keyed on a frequency `mic_air_ok` takes.
  - `tx_pa(1)` leaves the bit on there, and clears it anywhere else.
  - `tx_on` already forces low power and the module band lock (2 m and 70 cm; level 21 adds
    1.25 m; 6 m stays receive only until an outboard low-pass filter is fitted). REG_37 stays refused.
  - Level 21: REG_36 is taken keyed inside the gate when `mic_pa_ok` passes it against the
    driver's low power word (`fd6818.rs pa_low_word`).
- **Cost.** +1,520 B of flash on the 8 kHz voice + EXPLORE image (3,160 B left), and +64 B of
  RAM0.
- **Tests.**
  - `tests/test_k6_mic_base.py` runs `mic_k6.c` itself in the emulator against the modelled
    stream (both 8 kHz raw and 16 kHz DC-blocked). It checks the sample level and tone, that it puts
    every part back, and that a module holding TIM3 keeps it.
  - The same file drives levels 20–22 from a module, through the harness's model of the image
    (`tests/test_k6_i2s.py`).
  - The Rust adapter is checked by the image build only. It has not run on a radio.
- **Not yet on a radio.** It goes into the K6's next base flash, with the keypad lock and the
  watchdog. First comes the bench check of the plan's stage 2: `micgp0` beside `mickrec`, keyed
  with the PA off and the cable out.

## Per-model plan

Each radio gets the interface and the gate in its next base flash, with the route its own probe
finds. A radio with no internal route reports `MIC_NONE`. Its gate change waits until a route
exists, since there is nothing to gate.

| Radio | Base image | Route | Status |
| --- | --- | --- | --- |
| UV-K6 | `radios/k6/fw` (Rust, calls the C core) | GP0 stream on PB1: COMP1 + TIM3, TIM15 interrupt | built in this change; next base flash |
| UV-5R Mini | `radios/uv5rmini/system` (C) | GP0 reaches no MCU input pin (gp0find, 2026-12-24); the built-in mic reaches only the BK4829 (REG_64, a level); the jack's mic line is on PC6 (JieLi codec, `mod/miccodec.c`); the Bluetooth headset works today | the base's interface backed by the PC6 codec (a jack or headset mic, cable out), or the Bluetooth headset |
| UV-21 Pro | `radios/uv21/base` (C) | GP0 wiring unknown; one comparator (AT32F421), unused PB1/PA12/PA3 | **GP0 reaches PB1**, as on the K6 (gp0find on the radio, 2026-12-25, job uv21-gp0find-b: PB1 followed all 63 steps, the control none; codes 13 and 14 put a bitstream on PB1, about 1,900 edges in 4,096 reads). Code 12, the mic converter, stays flat in receive: the base's receive-only gate strips REG_30's mic bit (0x0004 is in 0x000E) while the VCO/PLL bits are on. With those bits off the gate lets the mic bit through, and the **mic stream reaches PB1** (micpb1 on the radio, 2026-12-25, job uv21-micpb1-h, cable in, room quiet): control 0 edges, mic bit about 2,700 edges and 2,035 ones in 4,096 CPU reads; 2,000 samples of 2,048 reads sat at -10 (dev 5, -33..+16). The take's 4.1 M reads took 546 ms, so the CPU loop reads about 7.5 M samples/s, a little above the converter's 6.5 Mbit/s: a CPU reader can follow the stream, though it keeps the CPU busy, and a DMA reader would free it; keying with the mic on: the level-2 base (`radios/uv21/base/tx.c`, Jeff 2026-12-25 "Also let it transmit") keys on 70 cm at the factory's low power and gives `mic(UM_MIC_OPEN/READ/CLOSE)`, read by the CPU on PB1 (READ waits n / 8000 s); `radios/uv21/mod/txcheck.c` checks it after the flash (on the radio 2026-12-25: pass); `radios/uv21/mod/mictones.c` is the armed cable-out tone take (the K6's chord), its Goertzel bins set from the reader's sample rate as measured on the cycle counter, since READ's 8 kHz comes from a count of PB1 reads and can be off by a few per cent |
| UV-32 | `radios/uv32/base` (C) | not looked at yet | probe first |
| RT-950 Pro | `radios/rt950` (C) | EARO to PA2 on ADC1 (FerriteFW, facts only); the idle-chip mic step is unmeasured | the plan's stage 4, then `MIC_ADC` |
| MD-UV380 | `firmware/uv380-openrtx` | OpenRTX's own mic path | not in this plan |

## Mini: gp0find's result (2026-12-24)

Job mini-gp0find-b ran receive only with the cable in. GP0 was toggled through REG_33 bits 8 and 0
in a 63-step pattern, and no input pin on ports A, B or C followed it, directly or inverted. Every
REG_34 code, 0 to 15 (the IF stream's 13 included), gave no edges on any input pin. Pins set up as
outputs or alternate functions (USB, the chip bus) aren't watched, so GP0 may be wired to one of
those, or nowhere. Either way the GP0 method doesn't apply to the Mini. Its mic interface would
read the JieLi codec on PC6, which carries the jack's mic line (an external or headset mic, with
the cable out), or the Bluetooth headset. The built-in mic reaches only the BK4829.

