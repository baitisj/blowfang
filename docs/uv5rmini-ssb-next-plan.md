# UV-5R Mini SSB: Clean-Room Next-Stage Plan & Bench Matrix

> **On the air, 12-24.** The envelope's -1.75 ms, the fast bus (no Image 16 needed) and SSB made live on the radio all work; APC costs clarity as the model said. The numbers are in `uv5rmini-characteristics.md`. What follows is the plan as it stood on 12-22.

**Status:** Stage 1A host tooling is implemented on branch `feat/mini-ssb-apc-lead` and ready for zero-flash bench testing on Image 12–15 (the envelope's offset and the treble row corrected from the captures on 12-22, nothing here has been on the air yet) (`Runs A–D`). **Stage 1B (`BUS_HALF_US` `3u -> 1u`, Image 16)** is the immediate next step in this plan (`Runs E–F`) to double the SPI write rate to `6–8 kHz`. Stage 2 (optional `REG_40` TX / dynamic DPD) and Stage 3 (RT-950 Pro) follow behind Stage 1A/1B bench results.

---

## 1. Clean-Room & License Boundary

Blowfang is **MIT-licensed**. Some external BK4829 polar-SSB projects (for example, HIRAM / FerriteFW) are distributed under **PolyForm Noncommercial 1.0.0**, which is incompatible with MIT.

All work in this plan strictly observes a clean-room boundary:

- **Zero copied artifacts:** No source code, C/Python snippets, FIR filter taps, lookup tables, or measured hardware constants from non-commercial repositories may be copied or adapted into Blowfang.
- **Public literature + Blowfang measurements only:** Every DSP stage is written from scratch under MIT from general published signal-processing methods—Kahn Envelope Elimination and Restoration (EER), Hershberger Controlled-Envelope SSB (CESSB) via alternating projections, fractional timing lead / inverse-RC digital predistortion (DPD), and zero-phase shelving EQ—parameterized solely by Blowfang's own bench tables (`radios/uv5rmini/tools/data/fskhold_cal.json`, `bias_cal.json`, `pagain_map.json`) and Pluto captures.

---

## 2. Baseline Forensic Findings (`mini-fmssb23`, Image 12–15)

The current best on-air UV-5R Mini SSB capture is `docs/ssb-course/audio/mini-on-air-best.flac` (`mini-fmssb23`: `4,000` writes/s at 120 MHz, `--gains pagain_map.json --pa 120 --deep --env-hz 100 --env-div 8`, PR #558).

Bench-side mains hum is resolved (`-35.3 / -37.2 dBc` at `±120 Hz` on the CW dah, down from `-18 dBc` in earlier captures). Raw STOI against the reference clip is `0.71 / 0.76` (`0.791 / 0.811` band-passed aligned; `spec_corr = 0.844 / 0.848`).

Comparing `mini-on-air-best.flac` against the host receiver model (`radios/uv5rmini/tools/mini_fmssb_model.py`) isolates five remaining bottlenecks:

1. **The envelope arrives about 1.75 ms before the phase.** Corrected 12-22 (this row first said the envelope was `0.88 ms` late). Three checks on the kept captures agree on the sign:
   - `mini_fmssb_demod.py --skew` (the host model against the capture's IQ, the envelope moved both ways): 1.75 to 2.00 ms early on both overs of `mini-fmssb23`, `mini-fmssb23c` and `mini-fmssb17`.
   - The envelope and the frequency each matched to the model on their own: 1.5 to 1.8 ms early in six voice runs, at 2,000 and 4,000 writes a second.
   - The capture's own envelope moved later by 1.75 ms before the demodulator: `mini-fmssb17` STOI 0.70/0.75 -> 0.74/0.77, `mini-fmssb23c` 0.73/0.77 -> 0.74/0.77. Moved earlier, every clip but the 50 Hz one loses 0.02 to 0.03.
   So `REG_70`'s path is the slow one, and the lead to send is about `-1.75 ms`. It does not explain all of `mini-fmssb17`: with the skew taken out its loud codes are still 4 to 5 dB rms off their level, in the first 2 ms after a change. That costs only about 0.01 STOI, and a power-control loop model does not explain it at the held bias (see `uv5rmini-characteristics.md`).
2. **No treble loss was found.** Corrected 12-22 (this row first gave a loss of 1.2 to 2.7 dB). Over the voice alone (the idents left out), the part of the received signal that matches the model is flat within 1 dB from 300 to 2300 Hz in `mini-fmssb23c` and 1 to 3 dB up from 2300 to 2700 Hz. The whole received spectrum is 1 to 5 dB hotter than the model above 1100 Hz: the rest is distortion. Measuring the whole clip counts the ident's 697 Hz note as speech, which reads as a loss higher up. `--preemph` stays available, off.
3. **Opposite-sideband and adjacent-channel regrowth (`~22.7 dB` USB/LSB, `~25.2 dB` upper-adjacent `2.8–6 kHz`).** Low-pass filtering the polar envelope `|a(t)|` at `100 Hz` after extracting instantaneous frequency breaks the Hilbert pair `(a_I, a_Q)` and regrows LSB and out-of-band energy.
4. **Coarse bottom rungs of `pagain_map.json` at `pa = 120`.** Steps are `0.2–2.6 dB` down to `-12.1 dB`, then jump sharply: `C8 (-12.1 dB) -> C5 (-17.8 dB) -> C4 (-25.1 dB) -> C3 (-35.0 dB)`.
5. **SPI bus ceiling (`BUS_HALF_US = 3u` in `radios/uv5rmini/system/rf.c:84`).** At 120 MHz, each register write takes `205–226 µs` (`~4.5–5 kHz` max), capping `fmssb.c` at `4,000` writes/s and forcing `FS_ENVG` to steal phase slots (`--env-div 8` or `4`).

---

## 3. Stage 1A — Zero-Flash Host DSP Improvements (Ready Now on Image 12–15)

Implemented on this branch in `radios/uv5rmini/tools/mini_fmssb.py` and `radios/uv5rmini/tools/mini_fmssb_model.py` with no firmware flash required:

- **Clean-room iterative APC-CESSB (`--apc`, `--apc-hz`, `--apc-iter`, `--apc-knee`):** Alternates between smooth soft-knee amplitude limiting + zero-phase envelope low-pass (`--apc-hz`, defaulting to `--env-hz`) and projection back onto the analytic `300–2700 Hz` USB passband before polar extraction.
  - *It costs intelligibility in the model:* scored against the original speech, the 11 s clip's STOI drops from `0.80` to `0.70` at either knee (85 Hz, div 8, lead `-1.75`), so the ear and the bench decide it.
  - *Simulated on exact Image 12/15 `pa = 120 --gains --deep` hardware (`4k/d8`, `lp = 85 Hz`, `knee = 0.55`):* USB/LSB suppression improves **`+22.7 dB -> +34.2 dB` (+11.5 dB)**, upper-adjacent (`2.8–6 kHz`) improves **`+25.2 dB -> +33.1 dB` (+7.9 dB)**, and PAPR drops **`14.3 dB -> 8.3 dB` (+6.0 dB average talk power)**.
- **Envelope shift (`--env-lead-ms`):** Moves the `REG_36` envelope against the `REG_70` phase writes before slot decimation and quantization, in whole write slots (0.25 ms at 4,000 a second). `> 0` is earlier, `< 0` later; the radio wants about `-1.75`.
  - *Simulated on the `700 + 900 Hz` pair (`4k/d4`, `env-hz 300`, the envelope 1.75 ms early):* `2f1-f2` drops from `-5.3` to `-23.5 dB`, purity rises from `2.9` to `15.5 dB`. The 12-16 pairs on air (`mini-tone4`) had `-9.7 dB` and `4.0 dB`.
- **Zero-phase HF pre-emphasis shelf (`--preemph`):** Smooth raised-cosine shelf boost above `1.3 kHz` (`--preemph 2.0` dB) without phase distortion, kept as an option (off by default).
  - Off for the runs below: the captures show no treble loss (section 2).
- **Host model parity (`mini_fmssb_model.py`):** Added `--gains` (`FS_ENVG` driver-gain table support), `--env-lag-ms` (the envelope against the phase, late or early), `hi_adj_db` (`2.8–6 kHz` adjacent-channel rejection), and `--selftest` (CI-covered, `numpy`/`scipy` only).

### 3.1 Bench Test Matrix for Hamlet (Image 12–15, Zero Flash)

All commands assume the repo root and use the existing `mod/fmssb.c` build flow (`-D FS_SEQ_ALT -D FS_CW_SSB=1 -D FS_CPU_MHZ=120`, `--level 6`). Always score both against the host model (`mini_fmssb_model.py`) and on-air Pluto IQ (`mini_fmssb_demod.py` + `iqslice` spectrum).

#### Run A — Isolate `REG_36` Lag vs. Settling on Two-Tone Pairs

Goal: determine whether `mini-fmssb17`'s `4.3 dB` RMS error at `--env-hz 300` was caused by the envelope's offset or true driver-gain settling limits.

```bash
python3 radios/uv5rmini/tools/mini_tonegrid.py wav /tmp/pairs.wav --pairs --lead 1.46

for LEAD in 0.0 -1.0 -1.75 -2.5 0.88; do
  python3 radios/uv5rmini/tools/mini_fmssb.py \
    radios/uv5rmini/tools/data/fskhold_cal.json radios/uv5rmini/mod/fmssb_seq_alt.h \
    --wav /tmp/pairs.wav --secs 5.9 --rate 4000 \
    --env radios/uv5rmini/tools/data/bias_cal.json \
    --gains radios/uv5rmini/tools/data/pagain_map.json \
    --pa 120 --deep --env-div 4 --env-hz 300 --env-lead-ms="$LEAD"
  # Host prediction, the envelope 1.75 ms early (--out is a directory containing seq_env.wav):
  python3 radios/uv5rmini/tools/mini_fmssb_model.py \
    radios/uv5rmini/tools/data/fskhold_cal.json radios/uv5rmini/mod/fmssb_seq_alt.h /tmp/pairs.wav \
    --gains radios/uv5rmini/tools/data/pagain_map.json --env-lag-ms=-1.75 \
    --out "/tmp/model_pairs_lead${LEAD}"
  python3 radios/uv5rmini/tools/mini_tonegrid.py score "/tmp/model_pairs_lead${LEAD}/seq_env.wav" --pairs --t0 1.5
  # Build & transmit on hamlet, then score the on-air demod wav with:
  # python3 radios/uv5rmini/tools/mini_tonegrid.py score <demod.wav> --pairs --t0 <t0>
done
```

*What to record:* `700+900 Hz (0 dB)`, `1000+1200 Hz (-6 dB, -12 dB)`, and `700+1100 Hz (0 dB)` IMD3 (`2f1-f2`, `2f2-f1`), purity, and level error across `LEAD`. The `-6/-12 dB` `1000+1200 Hz` pairs stay on the fine upper rungs of `pagain_map.json` and isolate AM/PM lag most cleanly (host model, lead `-1.75` against `0`: `2f1-f2` from `-8.7` to `-22.6 dB` at `-6 dB` and from `-14.3` to `-26.2 dB` at `-12 dB`, purity `+8..+10 dB`). `0.88` is the first guess, kept to show the sign on air.
*Pass criterion:* If `LEAD = -1.75 ms` raises `1000+1200 Hz (-6/-12 dB)` purity by `>= 4 dB` and drops `2f1-f2` below `-20 dBc`, the offset was the primary limiter and `env-hz 250–300 / div 4` becomes viable on air.

#### Run B — Speech A/B: Envelope Lead (No Compression)

Goal: test cleaner voice intelligibility without changing dynamic range.

1. **B0 (Control / `mini-fmssb23` baseline):**
   `--rate 4000 --pa 120 --deep --env-div 8 --env-hz 100`
2. **B1 (`100 Hz` envelope + lead):**
   `--rate 4000 --pa 120 --deep --env-div 8 --env-hz 100 --env-lead-ms=-1.75`
3. **B2 (`250 Hz` envelope + lead):**
   `--rate 4000 --pa 120 --deep --env-div 4 --env-hz 250 --env-lead-ms=-1.75`

*What to record:* Raw & band-passed STOI, `spec_corr`, `AIR - SIM` band deltas (`300–2700 Hz`), and listening check.
*Pass criterion:* Higher STOI and ESTOI vs. B0 (host model, the envelope 1.75 ms early: B0 `0.785`, B1 `0.800`, B2 `0.810`).

#### Run C — Speech A/B: Clean-Room APC-CESSB (Spectral Purity & Talk Power)

Goal: measure on-air opposite-sideband suppression, upper-adjacent splatter, PAPR, and voice naturalness.

1. **C1 (APC smooth-only, no compression):**
   `--rate 4000 --pa 120 --deep --env-div 8 --env-hz 85 --apc --apc-hz 85 --apc-knee 1.0 --env-lead-ms=-1.75`
2. **C2 (APC-CESSB with `0.55` soft knee, `+6 dB` talk power):**
   `--rate 4000 --pa 120 --deep --env-div 8 --env-hz 85 --apc --apc-hz 85 --apc-knee 0.55 --env-lead-ms=-1.75`

*What to record from Pluto raw IQ (`iqslice`) + demod:*
- Opposite-sideband ratio: USB (`+300..+2700 Hz`) vs. LSB (`-2700..-300 Hz`) in dB.
- Upper-adjacent splatter: USB vs. `+2800..+6000 Hz` in dB.
- Envelope PAPR (peak/RMS in dB) and on-air STOI (both vs. original reference and vs. APC-processed reference).
- Subjective ear check (check for pumping or graininess at `--apc-knee 0.55` vs. `1.0`).

*Pass criterion:* On-air USB/LSB improves by `>= 6 dB` over B0 (targeting `>= 30 dB`) and upper-adjacent improves by `>= 4 dB` with clean, intelligible speech.

#### Run D (Optional Zero-Flash Probe) — 2D `(bias, driver-gain)` Bottom Rungs

Before flashing Image 16, inspect whether stepping `REG_36` bias slightly below `pa = 120` only on the quietest codes (`C8 -> C3`, `-12` to `-35 dB`) can fill the `5–10 dB` gaps in `pagain_map.json` without exciting the `~80 Hz` bias settling lag seen in Image 11. This can be probed offline from existing `pagain_map.json` + `bias_cal.json` data and a short `gainprobe.c` sweep if warranted.

---

## 4. Stage 1B (Immediate Next Step) — Faster BK4829 SPI (`BUS_HALF_US` `3u -> 1u`, Image 16)

> **Superseded (12-22): no flash needed.** A RAM module can drive the bus itself: `mod/bus_fast.h`, with `mod/busprobe.c` to find the shortest wait the chip takes and `fmssb.c -D FS_FAST=W` for the voice at 6,000 and 8,000 writes/s. Run those before considering Image 16. The estimate below is also too low: the half bits are only about 150 µs of the 184 to 226 µs, the pin calls the rest, so 1 µs half bits would reach about 110 to 125 µs, not 65 to 85.

Immediately after Stage 1A (`Runs A–C`), drop `BUS_HALF_US` from `3u` to `1u` in a focused Image 16 firmware PR (requires flash approval) to remove the `4,000` writes/s ceiling and unlock `6,000–8,000` writes/s SSB on air.

### 4.1 Exact Firmware Change & Built-In Safety Net

- **Target file:** `radios/uv5rmini/system/rf.c:84` — change `#define BUS_HALF_US 3u` to `#define BUS_HALF_US 1u` (keeping `#define BUS_FAST_MIN 2u` at line 85).
- **Existing hardware guard (`bus_speed()` + `bus_good()`, `rf.c:295-325`):** At boot (`rf_init()`) and again whenever a module raises the CPU clock (`rf_bus_retime()` via `cpu_clk_set(api, 120)`), `bus_speed()` times `passes_16us()`, computes `bus_wait = clamp((p * BUS_HALF_US + 15u) / 16u, BUS_FAST_MIN, BUS_SLOW)`, then runs `bus_good()` (8× `rf_reg(0x00) == RF_ID`, 4× write/readback test patterns on `0x38`, final `RF_ID` check). If any readback fails, it automatically falls back to `BUS_SLOW` (`60u`).
- **Expected bus speed:** Matches the BK4819/BK4829 `1 µs` half-bit timing used on other radios in this repo, reducing one register write at 120 MHz from `~205–226 µs` down to `~65–85 µs` (`11–15 kHz` bus rate; `rf_bus()` reports `bus_wait << 16 | bus_us`).
- **Pre-flash gates:** Run `emu_system.py` + `txtest.c` + full CI image build, and get explicit flash approval before flashing Image 16 to the radio.

### 4.2 Bench Verification Matrix for Image 16 (`BUS_HALF_US = 1u`)

#### Run E — Bus Timing & Reliability Check (Unkeyed + `fmssb.c` Pacing)

1. Boot Image 16 and verify `rf_bus()` at stock 48 MHz (`bus_wait` decreased from `BUS_HALF_US=3u` and `bus_wait != 60`, confirming `bus_good()` passed without fallback).
2. Run a short `fmssb.c` clip at `FS_CPU_MHZ=120` and inspect the pre-key telemetry line (`fms bus us=<N> mhz=120`, `fmssb.c:270-278`) and post-key `fms end ... late=<L>`:
   - Confirm `fms bus us` drops from `~200 µs` into the `~65–85 µs` range.
   - Confirm `late=0` at `--rate 6000` (`167 µs`/slot) and test `--rate 8000` (`125 µs` average slot; because `fmssb.c` paces on `100 µs` ticks, `8,000` writes/s alternates `100, 100, 100, 200 µs`, so `late=0` requires `fms bus us < ~90 µs` — if `bus_us` sits near `90 µs`, use `--rate 6000` or `--rate 5000`).

#### Run F — High-Rate (`6,000` / `8,000` writes/s) SSB A/B

Re-run the winning Stage 1A recipe (lead, with and without `--apc`) at the higher write rate:

1. **F1 (`6,000` writes/s, fits full `11 s` clip in the `~90 KB` module arena):**
   `--rate 6000 --pa 120 --deep --env-div 12 --env-hz 85 --apc --apc-hz 85 --apc-knee 0.55 --env-lead-ms=<best_lead>`
   (plus an un-compressed control without `--apc` at `--env-hz 100` or `250`, `--env-div 6` or `12`).
2. **F2 (`8,000` writes/s, `4.5–9 s` clip, if Run E gets `late=0` at `8,000`):**
   `--rate 8000 --pa 120 --deep --env-div 16 --env-hz 85 --apc --apc-hz 85 --apc-knee 0.55 --env-lead-ms=<best_lead>`
   - *Simulated target (`8k/d16` APC-CESSB on Image 16):* **`+36.4 dB` USB/LSB** and **`+34.7 dB` upper-adjacent (`2.8–6 kHz`)**.
   - Also test `--env-div 8` at `8,000` writes/s (`1,000` env writes/s while still keeping `7,000` phase writes/s) on both `mini_tonegrid.py --pairs` and speech.

---

## 5. Stage 2 — Optional Firmware Follow-Ons (Image 16+)

Only pursue after Stage 1A + Stage 1B bench numbers are in hand:

1. **Optional `REG_40` live frequency modulation while keyed:**
   - Exposing `REG_40` writes during TX (currently refused while `tx_keyed` in `radios/uv5rmini/system/rf.c:192`; see `docs/bk-ssb-test-plan.md`) provides finer frequency steps and wider swing than `REG_70` tone gain without PLL recalibration, eliminating residual frequency-quantization noise on low-level speech.
2. **Optional dynamic envelope DPD:**
   - If Run A reveals first-order settling on `REG_36` in addition to pure delay, add a clean-room discrete lead filter (inverse single-pole compensator) in `mini_fmssb.py` before quantization.

---

## 6. Stage 3 — RT-950 Pro (`radios/rt950/` & `c/common/ssb_polar.c`)

Carry the validated clean-room MIT DSP blocks onto the RT-950 Pro live polar SSB path (`c/common/ssb_polar.c`, `DAC2` on `PA5` for PA bias envelope, `REG_40` `exp = 7` for direct carrier frequency modulation):

1. **Online overlap-add APC-CESSB:** Implement a small fixed-block (e.g., 128-sample Hann OLA) clean-room alternating-projection CESSB stage in `c/common/ssb_polar.c` (using standard FFT/Hilbert projection, freshly written MIT) ahead of polar extraction to enforce band-limited envelope + high average talk power in real time.
2. **Bench-calibrated inverse PA AM-AM LUT:** Measure the RT-950 Pro PA transfer curve (`DAC2` code vs. Pluto RF amplitude) on Blowfang's own bench and invert it into a monotonic lookup table.
3. **Discrete inverse-RC lead DPD:** Measure the `DAC2` RC filter step response on the RT-950 bench, fit its single-pole time constant `tau`, and apply a clean-room discrete lead pre-emphasis (`y[n] = (x[n] - a * x[n-1]) / (1 - a)`, clamped to DAC rails) so the physical PA envelope tracks the phase stream with minimal AM/PM lag.
