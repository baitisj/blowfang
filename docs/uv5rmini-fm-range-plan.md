# UV-5R Mini: AC695N SDR frequency-range expansion test plan

*2026-12-10. Paper only: proposed follow-up bench trials to [uv5rmini-fm-receiver.md](uv5rmini-fm-receiver.md) after `HF_CON1` bit 1 gave ~600 kS/s complex baseband I/Q (PR #465 / #466). Derived from JieLi's `fw-AC63_BT_SDK` `cpu.a` (`fm_rf.c.o`, `fm_emitter.c.o`, `clock.c.o`), `clock_hw.h`, and `btctrler.a` (`analog.c.o`). Implemented in `radios/uv5rmini/mod/fmprobe.c` as `FP_MODE 19` (`FP_RNG_SUB` 1 to 4).*

## Current limits and hardware clues from `cpu.a`

Fundamental tuning currently reaches **~65 to 189 MHz** (`VCO = 4 * dy * (f - 2143 kHz)`, VCO ~3.765–4.50 GHz, `dy = 6..15`), plus **1.25 m (223.440 MHz)** on the LO's 3rd harmonic (`3 LO - IF`). Four findings in `cpu.a` (`br23`) point to untested hardware levers:

1. **The VCO lock/window comparator (`WLA_CON30[6:5]`) is not broken — `fm_pll_bank_scan()` turns it off at exit.** At entry, `fm_pll_bank_scan()` sets `WLA_CON24` bit 25 (`0x02000000`, with bit 19 `0x00080000` set by `fm_rf_part_init`); at exit it clears both bits, which is why `WLA_CON30[6:5]` always read `0` in `mini-fmprobe-a` and `mini-fmlock-a`. Also, `vco_trim_freq()` hard-codes `vco_max = vco_min + 500` (~4.265 GHz), so JieLi's scan stopped at bank `0x30` (48) and never scanned banks `0x2F..0x00`.
2. **`mini-fmhunt-b` only flipped PLL charge-pump / loop-filter bits, not the divider.** `fm_set_freq(pll_mode=1 vs 2)` shows `WLA_CON23` bits `[29:27]` and `[23:20]` select charge-pump / loop-filter settings for 24 vs 48 MHz PFD. Untested bitfields sit directly around `dy` (`WLA_CON23[10:7]`): `WLA_CON23[19:11]` (bits 11 and 14 are turned on last by `fm_rf_init()`), `WLA_CON23[6:1]`, `WLA_CON26[3:0]` (`0xD`, right beside PLL `N`), `WLA_CON22[25:5]`, and `WLA_CON21` (shared with BT `analog.c.o`).
3. **Quadrature square-wave LO harmonics explain `3 LO - IF`, and coherent I/Q adds ~23–30 dB over `fmrx_pw()`.** For a 90-degree quadrature square-wave LO, the 3rd harmonic has reversed phase sequence (`3 * -90 = -270 == +90 deg`), so `3 LO - IF` (covering **~187–560 MHz** continuously) lands in the `+IF` passband while `3 LO + IF` falls in the rejected image; the 5th harmonic rotates forward (`5 LO + IF`, **~315–940 MHz**). `mini-fmharm-b` missed 440.850 MHz using `fmrx_pw()` (14 kHz BW, 1 dB steps); coherent I/Q integration (~73 Hz bin across 16 halves) adds ~23 dB of processing gain, and `WLA_CON19` (LNA resonant tank bits outside `lna_atten`/`lna_en`) plus the BK4829 PCB band switch were never varied.
4. **The FM digital IF is derived from `PLL_CLK480M` (`PLL_CON1` bit 24):** `480 / 224 = 2.1429 MHz` (`fs=1`), `480 / 256 = 1.8750 MHz` (`fs=2`, inside 160 m), and `480 / 320 = 1.5000 MHz` (`fs=0`, inside MW AM). That enables a direct-IF HF feedthrough check and a `752 kS/s` (`ADC_CON[3:2]=00`) I/Q check.

## Proposed trials (`mod/fmprobe.c`, `FP_MODE 19`)

All trials are receive-only RAM modules. Build with the same JieLi links as `fmprobe.c`:
`--jl-lib cpu.a:clock.c.o --jl-lib cpu.a:efuse.c.o --jl-lib cpu.a:p33.c.o --jl-lib cpu.a:fm_rf.c.o --jl-lib cpu.a:fm_init.c.o --jl-lib cpu.a:fm_scan.c.o --jl-lib cpu.a:fm_inside_api.c.o`.

### Trial 1 (`FP_RNG_SUB=1`): Window comparator + 128-bank VCO map + LDO trims

No external signal source required (~10 s run).

- **Procedure:**
  1. Verify `WLA_CON30[6:5]` at 3000, 4000, and 5000 MHz with `WLA_CON24` bits 25 and 19 clear vs. set (`fp vc`).
  2. With `WLA_CON24 |= (1u << 25) | (1u << 19)`, sweep all 128 banks (`0..127`) across `FP_RNG_VLO..FP_RNG_VHI` (default `3400..5200 MHz`, step `10 MHz`), recording each bank's locked span `[lo, hi]` where `vt == 0` (`fp vb BANK lo hi cnt vt_lo vt_hi`).
  3. On extreme banks (`0, 1, 15, 16, 31, 48, 127`), sweep VCO1 LDO trim (`WLA_CON25[11:10]` = `0..3`), divider LDO trim (`WLA_CON25[9:8]` = `0..3`), and `pll_mode 1` (24 MHz PFD) vs `pll_mode 2` (48 MHz PFD) (`fp vl`).
- **Pass / signal criteria:**
  - `WLA_CON30[6:5]` transitions cleanly across `01 / 00 / 10` once `WLA_CON24[25,19]` are set;
  - Complete bank map across 4.263–4.390 GHz and exact VCO ceiling/floor; any upward push from VCO1 LDO trim = `3`.

### Trial 2 (`FP_RNG_SUB=2`): Untested divider, prescaler, and BT-PLL cross-connect bit hunt

Drive a Pluto CW carrier on `FP_LISTEN_KHZ` (run once at `145750 kHz`, then optionally at `52000 kHz` for 6 m, `223440 kHz` for 1.25 m, or `291500 kHz` for `2 * 145.75 MHz`).

- **Procedure:**
  1. Read non-destructive per-bit hold masks on `WLA_CON21..26` (`fp rhm REG was held`).
  2. Park at a locked baseline (`FP_LISTEN_KHZ - 10 kHz` when directly reachable, otherwise VCO `4056 MHz`, `dy = 7`), enable `HF_CON1` bit 1 I/Q mode and `WLA_CON24[25,19]`, and flip each untested bit individually:
     - `WLA_CON23`: bits `1..6`, `11..19`, `24..26`, `30..31`
     - `WLA_CON26`: bits `0..3`, `16..19`
     - `WLA_CON22`: bits `5..12`, `14..25`
     - `WLA_CON21`: bits `0..15`
  3. Log `fp rd REG BIT vt pw dmean pk_hz snr10 pk_p flr_p miss` using the coherent 16-half (13.6 ms, 73 Hz bin) I/Q detector.
  4. Optional `-D FP_RG_WLA_SWEEP=1`: when a bit keeps PLL lock (`vt == 0`) but shifts the carrier away, sweep VCO `3770..4490 MHz` in 20 MHz steps to locate the new divider ratio.
- **Pass / signal criteria:** Any bit that keeps PLL lock (`vt == 0`) while changing the effective LO divider (`2 * dy` reaching ~375 MHz, or `8 * dy` / `dy >= 16` reaching ~30–65 MHz).

### Trial 3 (`FP_RNG_SUB=3`): Coherent I/Q harmonic rolloff (187–560 MHz) + `WLA_CON19` LNA tank + BK4829 band switch

Load `n5` and enable `HF_CON1` bit 1 I/Q mode. Run against a Pluto CW carrier at `FP_RG_RF_KHZ` (e.g. `223440`, `300000`, `400000`, `440850 kHz`) with `FP_RG_HARM` (`3` for `3 LO - IF`, `5` for `5 LO + IF`, or `1` for fundamental).

- **Procedure:**
  1. Step the BK4829 through three band states via `A->tune(...)`: UHF (`440.850 MHz`), VHF (`145.750 MHz`), and 1.25 m (`223.440 MHz`).
  2. For each BK4829 state, tune the AC695N FM receiver to the predicted harmonic tuning at offsets `-5, 0, +5 kHz` (`fp rh`). A genuine `N`-th harmonic carrier moves by `N * 5 kHz` in the I/Q spectrum (`+-15 kHz` for 3rd harmonic, `+-25 kHz` for 5th), distinguishing it unambiguously from internal spurs.
  3. At offset `0`, sweep every untested bit of `WLA_CON19` (`0..15`, `19..31`) to find LNA resonant-tank capacitor/bias bits that boost UHF or lower-VHF SNR (`fp rl`).
- **Pass / signal criteria:** Coherent I/Q peak moving by `+-N * 5 kHz` across the `-5 / 0 / +5 kHz` tuning triad, and measurable SNR delta across BK4829 band switches or `WLA_CON19` tank bits.

### Trial 4 (`FP_RNG_SUB=4`): Direct-IF HF feedthrough (1.500 / 1.875 / 2.143 MHz) and `752 kS/s` I/Q check

- **Procedure:**
  1. Test all four `ADC_CON[3:2]` / `CLK_CON1[23:22]` IF modes (`fs=1` 2143 kHz, `fs=2` 1875 kHz, `fs=0` 1500 kHz, and `ADC_CON[3:2]=00` ~752 kS/s) in `HF_CON1` bit 1 I/Q mode:
     - First on `FP_LISTEN_KHZ` (2 m Pluto CW at `145.750 MHz`, LO offset `-10 kHz` and `+10 kHz` — plus a coarse LO sweep for `ADC_CON[3:2]=00` to pinpoint its exact IF frequency and verify 752 kS/s I/Q phase rotation).
     - Second with the FM LO parked out of band (`100 MHz`) and then with `WLA_CON23` bit 11, bit 14, and `WLA_CON24` bit 14 cleared individually, while the Pluto drives CW directly at `1500`, `1875`, or `2143 kHz` (`-D FP_RG_HF_TEST=1`) to measure direct-IF feedthrough (`fp rif`).
- **Pass / signal criteria:**
  - Clean I/Q carrier line at `~752 kS/s` (±376 kHz span) and its exact IF frequency;
  - Detectable direct-IF CW peak at `1500`, `1875`, or `2143 kHz` (opening 160 m / MW reception).

## Recommended bench order

1. **Run 1 (`FP_MODE=19 -D FP_RNG_SUB=1`, ~10 s, no Pluto):** Immediate VCO comparator confirmation, full 128-bank map (closes the 4.263–4.390 GHz gap), and VCO LDO ceiling test.
2. **Run 2 (`FP_MODE=19 -D FP_RNG_SUB=2`, ~30 s, Pluto CW on `145.750 MHz`, then `52.000 MHz` / `291.500 MHz`):** Highest-upside search for a hidden `/2` or `dy >= 16` divider bit.
3. **Run 3 (`FP_MODE=19 -D FP_RNG_SUB=3`, ~30 s each at `223.440` and `440.850 MHz`):** Coherent I/Q harmonic sensitivity, BK4829 band-switch coupling check, and `WLA_CON19` LNA tank tuning.
4. **Run 4 (`FP_MODE=19 -D FP_RNG_SUB=4`, ~25 s):** `752 kS/s` I/Q confirmation and direct-IF HF check (`1.500 / 1.875 / 2.143 MHz`).
