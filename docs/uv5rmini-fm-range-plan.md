# UV-5R Mini: AC695N SDR frequency-range expansion test plan

*2026-12-10, run 2026-12-11 (results at the end). Follow-up bench trials to [uv5rmini-fm-receiver.md](uv5rmini-fm-receiver.md) after `HF_CON1` bit 1 gave ~600 kS/s complex baseband I/Q (PR #465 / #466). Derived from JieLi's `fw-AC63_BT_SDK` `cpu.a` (`fm_rf.c.o`, `fm_emitter.c.o`, `clock.c.o`), `clock_hw.h`, and `btctrler.a` (`analog.c.o`). Implemented in `radios/uv5rmini/mod/fmprobe.c` as `FP_MODE 19` (`FP_RNG_SUB` 1 to 4).*

## Current limits and hardware clues from `cpu.a`

Fundamental tuning currently reaches **~65 to 189 MHz** (`VCO = 4 * dy * (f - 2143 kHz)`, VCO ~3.765–4.50 GHz, `dy = 6..15`), plus **1.25 m (223.440 MHz)** on the LO's 3rd harmonic (`3 LO - IF`). Four findings in `cpu.a` (`br23`) point to untested hardware levers:

1. **The VCO lock/window comparator (`WLA_CON30[6:5]`) is not broken — `fm_pll_bank_scan()` turns it off at exit.** At entry, `fm_pll_bank_scan()` sets `WLA_CON24` bit 25 (`0x02000000`, with bit 19 `0x00080000` set by `fm_rf_part_init`); at exit it clears both bits, which is why `WLA_CON30[6:5]` always read `0` in `mini-fmprobe-a` and `mini-fmlock-a`. Also, `vco_trim_freq()` hard-codes `vco_max = vco_min + 500` (~4.265 GHz), so JieLi's scan stopped at bank `0x30` (48) and never scanned banks `0x2F..0x00`.
2. **`mini-fmhunt-b` only flipped PLL charge-pump / loop-filter bits, not the divider.** `fm_set_freq(pll_mode=1 vs 2)` shows `WLA_CON23` bits `[29:27]` and `[23:20]` select charge-pump / loop-filter settings for 24 vs 48 MHz PFD. Untested bitfields sit directly around `dy` (`WLA_CON23[10:7]`): `WLA_CON23[19:11]` (bits 11 and 14 are turned on last by `fm_rf_init()`), `WLA_CON23[6:1]`, `WLA_CON26[3:0]` (`0xD`, right beside PLL `N`), `WLA_CON22[25:5]`, and `WLA_CON21` (shared with BT `analog.c.o`).
3. **Quadrature square-wave LO harmonics explain `3 LO - IF`, and coherent I/Q adds ~23–30 dB over `fmrx_pw()`.** For a 90-degree quadrature square-wave LO, the 3rd harmonic has reversed phase sequence (`3 * -90 = -270 == +90 deg`), so `3 LO - IF` (covering **~187–560 MHz** continuously) lands in the `+IF` passband while `3 LO + IF` falls in the rejected image; the 5th harmonic rotates forward (`5 LO + IF`, **~315–940 MHz**). `mini-fmharm-b` missed 440.850 MHz using `fmrx_pw()` (14 kHz BW, 1 dB steps); coherent I/Q integration (~73 Hz bin across 16 halves) adds ~23 dB of processing gain, and `WLA_CON19` (LNA resonant tank bits outside `lna_atten`/`lna_en`) plus the BK4829 PCB band switch were never varied.
4. **The FM digital IF is derived from `PLL_CLK480M` (`PLL_CON1` bit 24):** `480 / 224 = 2.1429 MHz` (`fs=1`), `480 / 256 = 1.8750 MHz` (`fs=2`, inside 160 m), and `480 / 320 = 1.5000 MHz` (`fs=0`, inside MW AM). That enables a direct-IF HF feedthrough check and a `752 kS/s` (`ADC_CON[3:2]=00`) I/Q check.

## Proposed trials (`mod/fmprobe.c`, `FP_MODE 19`)

All trials are receive-only RAM modules. Test sources stay legal and inside the bench rules: the Pluto only on 70 cm (440.850) and the standing 145.750 and 223.440 channels (`tools/bench_jeff_ok.py`), at gain -30 or lower; below 70 MHz (which the Pluto can't reach anyway) the IC-7100 at RF 0 on 1.874 and 51.999 MHz USB under Jeff's OK of 2026-12-10 (one job id each in `bench_jeff_ok.py`). Nothing is sent on 291.5, 300 or 400 MHz (military aircraft and weather-satellite bands) or on 1.5 / 2.143 MHz (not amateur).

Build options added for the runs: `FP_RG_START_S` (wait first, so the job's source is already on), `FP_RG_OFF_KHZ` (trial 3 tuning offset, default 2), `FP_RG_W21` (trial 2 also flips WLA_CON21, shared with the Bluetooth analog; default 0), `FP_RG_DIV_KHZ` and `FP_RG_DY` (trial 2's tuning and divider), `FP_RG_HF_ONLY` (trial 4 Part B alone).

The I/Q detector reads the half at `tap` when HF_CON1 bit 5 is set after a switch, else `tap + 1024`, as the discriminator's halves work; that mapping is not yet checked for the I/Q layout. A wrong half would tear the record (lower coherence), not move a carrier. Build with the same JieLi links as `fmprobe.c`:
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

Drive a Pluto carrier on `FP_LISTEN_KHZ` (`145750 kHz`). For 6 m, the IC-7100 sends a 2 kHz tone on 51.999 MHz USB (52.001 MHz) while the module tunes so a hidden `/2` LO (`FP_RG_DIV_KHZ=101839`) or `WLA_CON23` bit 11 as a 5th `dy` bit (`FP_RG_DIV_KHZ=251383 FP_RG_DY=4`, so `dy` 20) would land the tone at +10 kHz.

- **Procedure:**
  1. Read non-destructive per-bit hold masks on `WLA_CON21..26` (`fp rhm REG was held`).
  2. Park at a locked baseline (`FP_LISTEN_KHZ - 10 kHz` when directly reachable, otherwise VCO `4056 MHz`, `dy = 7`), enable `HF_CON1` bit 1 I/Q mode and `WLA_CON24[25,19]`, and flip each untested bit individually:
     - `WLA_CON23`: bits `1..6`, `11..19`, `24..26`, `30..31`
     - `WLA_CON26`: bits `0..3`, `16..19`
     - `WLA_CON22`: bits `5..12`, `14..25`
     - `WLA_CON21`: bits `0..15`, only with `-D FP_RG_W21=1` (shared with the Bluetooth analog)
  3. Log `fp rd REG BIT vt pw dmean pk_hz snr10 pk_p flr_p miss` using the coherent 16-half (13.6 ms, 73 Hz bin) I/Q detector.
  4. Optional `-D FP_RG_WLA_SWEEP=1`: when a bit keeps PLL lock (`vt == 0`) but shifts the carrier away, sweep VCO `3770..4490 MHz` in 20 MHz steps to locate the new divider ratio.
- **Pass / signal criteria:** Any bit that keeps PLL lock (`vt == 0`) while changing the effective LO divider (`2 * dy` reaching ~375 MHz, or `8 * dy` / `dy >= 16` reaching ~30–65 MHz).

### Trial 3 (`FP_RNG_SUB=3`): Coherent I/Q harmonic rolloff (187–560 MHz) + `WLA_CON19` LNA tank + BK4829 band switch

Load `n5` and enable `HF_CON1` bit 1 I/Q mode. Run against a Pluto carrier at `FP_RG_RF_KHZ` (`223440` or `440850 kHz`) with `FP_RG_HARM` (`3` for `3 LO - IF`, `5` for `5 LO + IF`, or `1` for fundamental).

- **Procedure:**
  1. Step the BK4829 through three band states via `A->tune(...)`: UHF (`440.850 MHz`), VHF (`145.750 MHz`), and 1.25 m (`223.440 MHz`).
  2. For each BK4829 state, tune the AC695N FM receiver to the predicted harmonic tuning at offsets `-FP_RG_OFF_KHZ, 0, +FP_RG_OFF_KHZ` (default 2 kHz; `n5`'s passband is about +-14 kHz, so +-5 kHz x 3 would fall off it) (`fp rh`). A genuine `N`-th harmonic carrier moves by `N` times the offset in the I/Q spectrum (`+-6 kHz` for the 3rd harmonic at 2 kHz), distinguishing it unambiguously from internal spurs.
  3. At offset `0`, sweep every untested bit of `WLA_CON19` (`0..15`, `19..31`) to find LNA resonant-tank capacitor/bias bits that boost UHF or lower-VHF SNR (`fp rl`).
- **Pass / signal criteria:** Coherent I/Q peak moving by `N` times the offset across the tuning triad, and measurable SNR delta across BK4829 band switches or `WLA_CON19` tank bits.

### Trial 4 (`FP_RNG_SUB=4`): Direct-IF HF feedthrough (1.500 / 1.875 / 2.143 MHz) and `752 kS/s` I/Q check

- **Procedure:**
  1. Test all four `ADC_CON[3:2]` / `CLK_CON1[23:22]` IF modes (`fs=1` 2143 kHz, `fs=2` 1875 kHz, `fs=0` 1500 kHz, and `ADC_CON[3:2]=00` ~752 kS/s) in `HF_CON1` bit 1 I/Q mode:
     - First on `FP_LISTEN_KHZ` (2 m Pluto CW at `145.750 MHz`, LO offset `-10 kHz` and `+10 kHz` — plus a coarse LO sweep for `ADC_CON[3:2]=00` to pinpoint its exact IF frequency and verify 752 kS/s I/Q phase rotation).
     - Second with the FM LO parked out of band (`100 MHz`) and then with `WLA_CON23` bit 11, bit 14, and `WLA_CON24` bit 14 cleared individually, while the IC-7100 sends a 2 kHz tone on 1.874 MHz USB (1.876 MHz, near the 1875 kHz IF; `-D FP_RG_HF_TEST=1 -D FP_RG_HF_ONLY=1`) to measure direct-IF feedthrough (`fp rif`).
- **Pass / signal criteria:**
  - Clean I/Q carrier line at `~752 kS/s` (±376 kHz span) and its exact IF frequency;
  - Detectable direct-IF peak near `1875 kHz` (opening 160 m reception).

## Recommended bench order

1. **Run 1 (`FP_MODE=19 -D FP_RNG_SUB=1`, ~10 s, no Pluto):** Immediate VCO comparator confirmation, full 128-bank map (closes the 4.263–4.390 GHz gap), and VCO LDO ceiling test.
2. **Run 2 (`FP_MODE=19 -D FP_RNG_SUB=2`, ~30 s, Pluto on `145.750 MHz`, then the IC-7100 on 52 MHz):** Highest-upside search for a hidden `/2` or `dy >= 16` divider bit.
3. **Run 3 (`FP_MODE=19 -D FP_RNG_SUB=3`, ~30 s each at `223.440` and `440.850 MHz`):** Coherent I/Q harmonic sensitivity, BK4829 band-switch coupling check, and `WLA_CON19` LNA tank tuning.
4. **Run 4 (`FP_MODE=19 -D FP_RNG_SUB=4`, ~25 s):** `752 kS/s` I/Q confirmation, then the direct-IF HF check with the IC-7100 on 1.876 MHz.

## Results (2026-12-11)

Jobs and modules: project folder `uv5rmini/fmprobe/y/` (trial 1) and `z/` (the rest). `snr10` in the lines is dB x 10.

| Trial | Run | Result |
| --- | --- | --- |
| 1 | mini-fmrange1-a | **The comparator works** with WLA_CON24 bits 25 and 19 set: 0 locked, 2 target below the bank's window, 1 above. **All 128 banks together cover 3.77-4.61 GHz with no gap** (families of 16, 10-30 MHz windows each), so about 65-194 MHz by lock; reception above ~4.50 GHz is still to be shown with a marker. VCO1 LDO trim 3 adds ~10 MHz at the top; PLL mode 1 or 2 makes no difference. |
| 2 | mini-fmrange2-b (145.740, Pluto 145.750) | No bit moves the carrier (+10.2 kHz, 45 dB). WLA_CON23 bits 1 and 11, WLA_CON22 bit 9 and WLA_CON26 bits 17-18 lose it. Holds: WLA_CON22 `0x03FFDFE0`, WLA_CON23 `0xC70FF87E`, WLA_CON24 `0xFDF7BFFF`, WLA_CON25 all, WLA_CON26 `0xFFFF000F`. |
| 2, 6 m | mini-fm6m-a (/2 LO), mini-fm6m-b (dy 4 + WLA_CON23 bit 11) | **Nothing at 52 MHz.** Bit 11 brings the PLL into lock at dy 4 but kills the signal path, so it is not a 5th dy bit. |
| 3 | mini-fmrange3-b (223.440) | The detector works: carrier **51 dB** clear with the BK4829 on 145.750 or 223.440, 37 dB with it on 440.850; moves 3 x the +-2 kHz steps (+-6 kHz). |
| 3 | mini-fmrange3-a, mini-fmrange3-c (440.850) | **Nothing heard.** First run unlocked (vt 2 at VCO 4134.6, dy 7); with bank 58 forced it locked, still only 13-22 dB noise peaks. WLA_CON19: bits 11 and 23 cut the signal, no bit helped. |
| 4, Part A | mini-fmrange4-a | fs 1 / fs 2 / fs 0 all give clean I/Q (carrier at +-10.06 kHz, ~42 dB). **ADC_CON[3:2] = 00 is 752 kS/s I/Q at the same 2143 kHz IF**: a 25 kHz IF step moves the carrier 25 kHz (20 on the detector's 601.6 kS/s scale); strong over 2075-2225 kHz. |
| 4, Part B | mini-fmhf-a (IC-7100 1.876 MHz, RF 0) | **No direct-IF feedthrough.** The one steady line (-18 kHz in the 1875 kHz mode) fits a broadcast station near 99.7 MHz through the parked LO. |

Net gain: the gapless 65-194 MHz lock range and a 752 kS/s I/Q mode (+-376 kHz for the panadapter). 70 cm on the 3rd harmonic, a hidden divider and HF through the IF all came up empty.

## Follow-up: 128-bank scan in `fm_rx.h` and Trial 5 (`FP_RNG_SUB=5`)

Two open items fell out of the 2026-12-11 results:

1. **Direct 65–194 MHz tuning in `radios/uv5rmini/mod/fm_rx.h`:** `fmrx_init()` now runs a fast binary-search scan (`fx_bank_scan()`) across all 128 VCO banks using the PLL window comparator (`WLA_CON24[25,19]` + `WLA_CON30[6:5]`, turned back off on exit), records each bank's locked window (`fx_blo[128]` / `fx_bspan[128]`), updates `fx_bank_lo` / `fx_bank_hi` across the full ~3.77–4.61 GHz lock range, and picks the bank with the largest margin inside its lock window (`fx_bank_get()`) in `fmrx_tune()`, with automatic fallback to JieLi's `fm_bank_get()`.
2. **Trial 5 (`FP_MODE 19 -D FP_RNG_SUB=5`, `rg_wla26` in `radios/uv5rmini/mod/fmprobe.c`):** In `mini-fmrange2-b`, `WLA_CON26` held writes on all 16 upper bits (`0xFFFF000F`). Flipping bit 17 (`1 -> 0`) pushed the comparator to `vt = 2` (target below bank window) and flipping bit 18 (`0 -> 1`) pushed it to `vt = 1` (target above bank window) while leaving receiver noise alive (`pw = -58 / -56`, unlike signal-path kills `w23.1`, `w23.11`, `w22.9` at `-86..-95`), and bits `[31:20]` were never tested. Meanwhile, `mini-fmrange3-b` showed a +14 dB jump on 223.440 MHz when switching the BK4829 from `440.850` to `145.750` or `223.440 MHz`.
   - **Source:** Pluto CW on `FP_LISTEN_KHZ` (`145.750 MHz`, gain -30 or lower, standing bench channel).
   - **Procedure (~15 s):**
     1. **Part A (`fp r26b`):** Across all four states of `WLA_CON26[18:17]` (`0..3`, default `1`), binary-search representative banks (`0, 1, 16, 48, 58, 112, 127`) over `800–9600 MHz` (`ref = 48 MHz`) to see whether bits `[18:17]` shift the VCO core frequency or scale the PFD reference / feedback prescaler.
     2. **Part B (`fp r26c`):** For each `WLA_CON26[18:17]` state and candidate reference scaling (`12, 16, 24, 32, 36, 48, 64, 72, 96 MHz`), find a locked bank and probe I/Q for the `+10 kHz` Pluto carrier at `145.750 MHz`.
     3. **Part C (`fp rd w26`):** Flip each untested upper bit `WLA_CON26[31:20]` individually on `145.740 MHz`.
     4. **Part D (`fp r26bk`):** Measure 2 m (`145.740 MHz`) carrier SNR with the BK4829 tuned to `440.850`, `145.750`, and `223.440 MHz` to check whether the same PCB band-switch coupling helps on 2 m.


