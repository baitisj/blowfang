# BK4819 / BK4829 SSB & Sub-Hz Carrier Modulation: Bench Test Plan

*2026-12-15. Paper only: staged bench test plan for Claude to execute against the hamlet bench (K6, UV-5R Mini, Pluto, IC-7100), motivated by hardware/register mechanisms read in `RAD950-Mode/hiram` (Radtel RT-950 Pro). **Status of Hiram figures:** We have read Hiram's source, not run it; every constant, SNR, suppression figure, and "Verified OTA" claim quoted from Hiram below (`0.36 Hz/LSB`, `ped = 246/248`, `~19 dB` SSB suppression, `+37 dB SNR`, etc.) is an **unverified external claim** until measured on our bench. **License boundary:** Hiram / FerriteFW is PolyForm Noncommercial 1.0.0; we take only the silicon and register hypotheses below and write all code fresh in MIT (or GPL-3 where required in `radios/rt950/`), reusing our own MIT DSP in `c/common/ssb_polar.{c,h}` and `c/common/tone_fsk.{c,h}`.*

## 1. Background: what `RAD950-Mode/hiram` claims to do

Previously we concluded that the BK4819/BK4829 has no direct carrier-offset register ([k6-own-fsk.md](k6-own-fsk.md), line 19) because `REG_38`/`REG_39` and `REG_3B` are latched until a `REG_30` cycle — leaving us with audio tones ([k6-ft8-wspr.md](k6-ft8-wspr.md)), the chip's 2FSK FIFO raced against `REG_70` gain writes ([k6-c4fm.md](k6-c4fm.md)), or hoped-for 10 Hz PLL dithering ([rt950-polar-sim.md](rt950-polar-sim.md)).

Hiram's source uses four hardware mechanisms on the RT-950 Pro (dual BK4829 + SI4732 + AT32F403A) with no soldering:

1. **All-ones CDCSS + `REG_40` as a live frequency modulator (key target: shaped 4FSK *and* SSB / weak-signal digital).**
   - Key in tone mode (`REG_30 = 0xC3FA`, `REG_70 = 0x0000` audio tones off), enable CDCSS with an all-ones 23-bit codeword:
     - `REG_07 = 0x0AD7` (134.4 Hz bit clock)
     - `REG_08 = 0x0FFF`, then `REG_08 = 0x87FF` (all 23 bits `1` -> constant DC `+1` into the fractional-N modulator)
     - `REG_51 = 0xA040` (CDCSS TX enable, normal polarity, gain 64 of 127; bit 13 clear `0x8040` inverts polarity; raising gain to `0x7F` = 127 should roughly double the span)
   - Write `REG_40 = 0x3000 | (exp << 8) | m` (`[11:8]` binary exponent `exp`, `[7:0]` 8-bit mantissa `m`, carrier sitting `(ped + m)` steps above the PLL base where Hiram quotes `ped ~ 246–248` — consistent with the `~REG_40^2.76` curve measured in [rt950-characteristics.md](rt950-characteristics.md)).
   - Hiram claims one SPI write moves the carrier continuously with **zero PLL unlock and zero `REG_30` toggle**, quoting:
     - `exp = 2`: `~0.36 Hz/LSB` (~92 Hz span) -> sub-Hz FT8, WSPR, FT4, JS8, QRSS
     - `exp = 3`: `~0.68–0.72 Hz/LSB` -> RTTY, FM-Hell, Polar BPSK31
     - `exp = 6`: `~5.64 Hz/LSB` (~1.45 kHz span) -> 2000 baud MSK144, JT4G
     - `exp = 7`: `~11.6 Hz/LSB` (~±1.5 kHz span) -> 6 kHz Polar EER SSB voice (PLL pre-shifted down + 1st-order sigma-delta feedback)
     - **`exp = 8` (extrapolated, untested) or `exp = 7` with `REG_51 = 0xA07F`:** should reach **`~±2.9 kHz`**, directly covering **shaped 4FSK** (`F1` 2400 Bd ±2.7 kHz, YSF ±2.7 kHz, M17 ±2.4 kHz, DMR ±1.944 kHz) without touching the 2FSK FIFO or `DAC1`!
2. **Dual-BK4829 linear receive (phase-preserving IF-tap replacement on RT-950 Pro).**
   - One BK4829 receives in AM mode (`REG_2B = 0x0500`) while the second runs as a weak local carrier 1.5 kHz below (`DAC2 = 0 V`, external PA off, adaptive `REG_36`), putting the linear beat on `PA2`.
   - Because this preserves carrier phase, it may substitute for the GP0 IF tap we cannot reach on the RT-950 — *for narrowband signals*. The fixed 3.1 kHz RX filter wall ([rt950-characteristics.md](rt950-characteristics.md#L59)) likely rules out wide `F1` (2400 Bd, ±2.7 kHz), even if Route 9 (`REG_47[11:8] = 9`) lifts the skirt to ~4–5 kHz. Hiram quotes `+37 dB SNR` on 70 cm, but publishes no **sensitivity (MDS) comparison against normal FM receive**; that must be measured.
3. **Polar EER envelope modulation.** On RT-950 Pro, MCU `DAC2` (`PA5`) modulates MOSFET PA bias at 6 kHz (above a ~32% turn-on knee, 0 V in silence); Hiram claims ~19 dB opposite-sideband suppression and ~33.5 dB carrier suppression in silence, matching [rt950-polar-sim.md](rt950-polar-sim.md)'s prediction for clamped 4–6 kHz updates.
4. **Live mic capture & HF SSB RX.** RT-950 uses the idle BK4829 (`REG_30 = 0x0306` -> `PA2`, the path we already found) for mic audio, and SI4732 (`< 30 MHz`, sliding-window BFO + leaking BK carrier into SI4732 for crystal cal) for HF RX. Our **UV-5R Mini** already has **both** native live voice inputs (`PC6` 16-bit audio codec in `radios/uv5rmini/mod/miccodec.c`, plus BT HFP in `mod/hsenc.c`) **and** true complex I/Q Weaver SSB RX on 2 m / 13 cm (`radios/uv5rmini/mod/ssb_core.h`).

### Fleet applicability summary

| Capability | UV-K6 (FD6818 / BK4819) | UV-5R Mini (BK4829 + AC695N) | UV-21 Pro (BK4829) | RT-950 Pro (2x BK4829 + SI4732) | UV-32 (BK4819/29) |
|---|---|---|---|---|---|
| All-ones CDCSS + `REG_40` carrier TX (shaped 4FSK, FT8, WSPR, MSK144) | **Test Stage 1 & 3** (zero flash) | **Test Stage 2 & 3** (2a zero flash; 2b gated image) | Carries over once TX gate exists | Claimed in Hiram; verify on bench (replaces `digi_tx.c` PLL dither) | Carries over once on bench |
| Polar EER envelope TX (BPSK31 / Voice SSB) | `REG_36` `PACTL` (needs FW API + SPI speed + RC check) | **Test Stage 4–5** (`REG_36` `PACTL` RC BW & knee check) | `REG_36` `PACTL` (after TX gate) | MCU `DAC2` (`PA5`), zero SPI | `REG_36` `PACTL` |
| Live mic capture while TX | No (1 chip, mic only to `MICIN`) | **Yes** (`PC6` 16-bit codec or BT HFP) | No (cable/stored audio only) | Yes (idle BK4829 `0x0306`) | No |
| Phase-preserving / true SSB RX | No (zero-IF DSB or deaf `-79 dBm` GP0) | **Yes on 2 m / 13 cm** (`ssb_core.h` I/Q); 70 cm DSB | No (zero-IF DSB) | SI4732 `<30 MHz`; **Test Stage 6** Dual-BK BFO MDS vs FM `>=30 MHz` | No (zero-IF DSB) |

---

## 2. Bench safety, compliance, and gating rules

Every run in this plan follows [bench-runner.md](bench-runner.md), [hamlet-permissions.md](hamlet-permissions.md), and [armed-tests.md](armed-tests.md):

- **Frequency:** `440.850 MHz` only (70 cm bench channel). Never key 2 m or airband without Jeff's explicit per-run approval.
- **Identification (FCC 97.119):** Every radio key-up sends `AG7EW` in CW/MCW (start and/or end of over), using the radio's existing tone generator (`REG_70`/`REG_71`) before/after CDCSS tests so the ID is unambiguous on any FM or USB monitor.
- **Power progression:** Start every new register sequence at **`pa = 0` (PA off, chip leakage only)** before enabling PA bias. Never exceed calibrated low power (`tx_pa(1)` on K6; `rf_tx_pa_max()` on Mini, with the `>= 6.31 V` battery gate intact).
- **Zero-flash first:** Stages **1** and **2a** run as signed RAM modules over the cable (`mod.run` / `mini.system`) with **no firmware flash**. Stage **2b** (Mini system image update) requires simulator verification (`emu_system.py`) and Jeff's explicit flash OK before touching flash.
- **Pluto capture:** Capture complex IQ around `440.850 MHz` (`tools/pluto_bench.py rx`, `250–500 kS/s` or `1 MS/s` as supported). Note from [uv5rmini-characteristics.md](uv5rmini-characteristics.md) that the Mini at `pa = 0` was below the Pluto stub's floor at RX gain 20, while the K6 at `pa = 0` was cleanly visible; raise Pluto RX gain (e.g., `50–65 dB`) for `pa = 0` runs, and only step to low PA (`pa = 1` or `104` on Mini, `tx_pa(1)` on K6) if `pa = 0` SNR is `< 15 dB`.
- **Hands-on steps:** Stage 5b (cable-out live mic on Mini `PC6`) must arm with `radios/uv5rmini/mod/arm_mini.h` (`PULL CABLE / THEN UP`) per [armed-tests.md](armed-tests.md).

---

## 3. Staged test plan

### Stage 1 — K6 (FD6818 / BK4819): All-ones CDCSS + `REG_40` characterization (ZERO FLASH)

**Goal:** Determine whether the older **BK4819 / FD6818** silicon supports DC-coupled all-ones CDCSS + `REG_40` carrier stepping the same way BK4829 does.

**Why zero flash:** K6's `api->fd_write` refuses only `0x30`, `0x33`, `0x36`, `0x37` ([k6-modules.md](k6-modules.md)). `0x07`, `0x08`, `0x40`, `0x51`, and `0x70` are all already writable from a level-3 RAM module.

**Deliverables:**
- `c/k6/mod/cdcss_probe.c` (level 3 RAM module, modeled on `c/k6/mod/tonewr.c`; `CD_PA=0` default, `-D CD_PA=1` optional if Pluto needs more SNR).
- `tools/cdcss_analyze.py` (host IQ analyzer reading Pluto `rx` capture; reusable for Stages 1, 2, and 4).

**On-radio sequence (total key-up `<= 16 s`, inside K6's module TX cap, on `440.850 MHz`):**
1. Wait for clear channel (`-90 dBm`), `tx_on(18000)`, `if (!CD_PA) tx_pa(0)`.
2. Save `0x40`, `0x51`, `0x07`, `0x70`. Send `AG7EW` MCW ID (`REG_70`/`REG_71`).
3. **Baseline carrier (0.5 s):** `0x70 = 0x0000`, `0x51 = 0x0000`. Records unmodulated PLL carrier `f_0` and phase noise floor.
4. **Prime all-ones CDCSS:** `0x07 = 0x0AD7`, `0x08 = 0x0FFF`, `0x08 = 0x87FF`, `0x51 = 0xA040`.
5. **Sub-test 1a — DC droop check (2.0 s):**
   - Hold `0x40 = 0x3200` (`exp = 2, m = 0`) for `1.0 s`.
   - Hold `0x40 = 0x32C8` (`exp = 2, m = 200`) for `1.0 s`.
   - *Checks:* Whether an internal AC high-pass decays the offset back toward `f_0` over 1 s.
6. **Sub-test 1b — Exponent, linearity & `±2.9 kHz` span ladder (5.5 s):**
   - With `REG_51 = 0xA040` (gain 64), for `exp` in `{2, 3, 5, 6, 7, 8, 9}`, step `m` in `{0, 64, 128, 192, 255}` (`150 ms` per step; 35 steps = `5.25 s`).
   - Then at `exp = 7`, raise **`REG_51 = 0xA07F`** (gain 127) and step `m = 0, 128, 255` (`100 ms` each = `0.3 s`).
   - *Checks:* Exact `Hz/LSB` slope at each exponent, `m = 0` pedestal, monotonicity, phase continuity across writes, and **whether `exp = 8` or `exp = 7` + `REG_51 = 0xA07F` cleanly reaches `±2.7–2.9 kHz`** (needed for shaped 4FSK: `F1`, YSF, M17, DMR) without saturating or wrapping.
7. **Sub-test 1c — Polarity / bipolar check (1.0 s):**
   - At `exp = 2, m = 200`: hold `0x51 = 0xA040` (`0.5 s`), then flip bit 13 to `0x51 = 0x8040` (`0.5 s`).
   - *Checks:* Whether inverted all-ones CDCSS gives a clean negative frequency offset `-df` below `f_0` (useful to know if symmetric bipolar modulation is possible without PLL pre-shift).
8. **Sub-test 1d — Modulation bandwidth (CDCSS-LPF check), step response & max SPI rate (2.0 s):**
   - At `exp = 7`, alternate `m = 40` and `m = 216` at `100 Hz` (`0.5 s`), `500 Hz` (`0.5 s`), `1000 Hz` (`0.5 s`), and `2400 Hz` / max loop rate (`0.5 s`). Log measured `us` per `fd_write` using `TIM14`/`TIM17`.
   - *Checks:* Confirms `REG_40` sits **after** any internal ~300 Hz sub-audio CDCSS low-pass filter (no amplitude roll-off from 100 Hz to 1–2.4 kHz), measures 10–90% step rise time and overshoot, and checks spur floor at symbol/audio-rate stepping.
9. Restore `0x51 = 0x0000`, then `0x07`, `0x40`, `0x70`. Send final `AG7EW` MCW ID, `tx_off()`.

**Pass / decision criteria:**
- **Pass (BK4819 confirmed):** DC droop `< 0.5 Hz/s` at `exp = 2, m = 200`; `R^2 > 0.999` linear slope across `m = 0..255`; zero carrier dropouts or PLL relock transients; flat deviation response through `>= 1–2.4 kHz` (proving `REG_40` bypasses any sub-audio CDCSS LPF); step settle `< 200 us`. -> Record measured constants (including `exp = 8` / `REG_51 = 0xA07F` max span) in [k6-characteristics.md](k6-characteristics.md) and enable K6 in Stage 3.
- **Fail (AC-coupled or no shift on FD6818):** Document exact behavior in [k6-characteristics.md](k6-characteristics.md) and focus Stages 3–5 on BK4829 radios (Mini, RT-950, UV-21).

---

### Stage 2 — UV-5R Mini (BK4829): Zero-Flash Smoke Test + Gated System Image

#### Stage 2a — Zero-flash CDCSS smoke check (current image 7+, RAM module)

In [radios/uv5rmini/system/rf.c](radios/uv5rmini/system/rf.c#L165-L181), `rf_poke` blocks `0x40` and `0x36` while keyed, **but allows `0x07`, `0x08`, and `0x51`**.

- **Deliverable:** `radios/uv5rmini/mod/cdcss_smoke.c` (level 3, `440.850 MHz`, `pa = 104` or `pa = 0` with high Pluto RX gain, `<= 8 s` over with `AG7EW` ID).
- **Procedure:** Key up, send ID, hold unmodulated carrier (`0.5 s`), enable all-ones CDCSS (`0x07 = 0x0AD7`, `0x08 = 0x0FFF / 0x87FF`), step `0x51 = 0xA000 | g` for `g` in `{0, 16, 32, 64, 96, 127}` (`0.4 s` each) plus inverted `0x8040` (`0.5 s`), clear `0x51 = 0`, send ID, unkey.
- **Pass criteria:** Pluto IQ shows flat, droop-free carrier steps scaling cleanly with `g` and flipping sign on `0x8040`. Confirms our Mini's BK4829 silicon before any flash PR.

#### Stage 2b — Gated system-image update (simulator-verified; requires Jeff's flash OK)

To run full `REG_40` modulation and `REG_36` `PACTL` envelope tests on the Mini without weakening safety gates, prepare a small PR to `radios/uv5rmini/system/`:

1. **`rf_poke(0x40, v)` allowed while `tx_keyed`:** `rf_tx_off()` already restores `tx_r40`, and `REG_40` cannot tune out of band (only adjusts deviation). Update `mod/txtest.c` and `system/emu_system.py` accordingly.
2. **Bounded `api->tx_pa_step(uint32_t pa)` (new API level bump):** Valid only while `tx_keyed && tx_pa > 0`. Clamps `pa <= tx_pa` (never exceeds the key-up's calibrated low-power cap `rf_tx_pa_max()`). Writes `bk_pa_word(pa, PA_GAIN_LOW)` directly to `0x36` (keeping `tx_keyed` and RF switches untouched so there is no relay/switch glitch). On `rf_tx_off()`, `0x36` returns to `PA_IDLE` as today.
3. **Faster verified bus option:** Allow `BUS_HALF_US = 1` (or `rf_bus_retime()` after `cpu_clk` boost) verified by `bus_good()`, targeting `<= 50–60 us` per BK4829 write (down from `245 us` on image 5) so two SPI writes (`REG_40` + `REG_36`) fit comfortably inside a `166 us` (6 kHz) or `125 us` (8 kHz) Polar EER tick.

**Gates:** `emu_system.py` + `tests/test_bench_mini_fm.py` green; verify all existing TX refusals (out-of-band, >10 s cap, battery `< 6.31 V`, `pa > rf_tx_pa_max()`) remain enforced; Jeff's OK before trial-flashing the Mini.

---

### Stage 3 — Constant-Envelope Digital TX: Sub-Hz FT8/WSPR & Shaped 4FSK

**Goal:** Prove two high-value constant-envelope TX applications that require **only** all-ones CDCSS + `REG_40` (no PA envelope modulation and no mic):
1. **3a — True SSB-carrier FT8 / FT4 / WSPR** (`exp = 2`, sub-Hz steps), replacing FM-audio-tone FT8 ([k6-ft8-wspr.md](k6-ft8-wspr.md)) and 10 Hz PLL dithering ([rt950-polar-sim.md](rt950-polar-sim.md)).
2. **3b — Shaped 4FSK (`F1` 2400 Bd ±2.7 kHz, DMR ±1.944 kHz, YSF ±2.7 kHz, M17 ±2.4 kHz)** (`exp = 8` or `exp = 7` + `REG_51 = 0xA07F`), replacing the K6's unshaped 2FSK-FIFO + `REG_70` latency-race workaround ([k6-c4fm.md](k6-c4fm.md)).

**Targets:**
- **K6** (`c/k6/mod/cdcss_ft8.c`, `cdcss_4fsk.c`) if Stage 1 passes (zero flash!).
- **UV-5R Mini** (`radios/uv5rmini/mod/cdcss_ft8.c`, `cdcss_4fsk.c`) after Stage 2b (note: Mini's `RF_TX_MAX_MS` is 10 s; FT8 is 12.64 s, so test **FT4 (4.48 s)** and **4FSK bursts** first within the 10 s cap, or bump the cap in a follow-up PR for full FT8/WSPR).

#### Sub-stage 3a — True SSB-carrier FT8 / FT4 / WSPR
1. Load the radio's own measured `REG_40` `exp = 2` slope from Stage 1 / Stage 2b (do not hardcode Hiram's `0.3612 Hz/LSB` unverified).
2. Compute exact GFSK mantissa stream `m[k]` from `c/common/tone_fsk.c` (using 1st-order sigma-delta feedback on `REG_40` LSBs for sub-0.1 Hz mean tone accuracy).
3. Key on `440.850 MHz` (so a USB receiver tuned to `440.8485 MHz` sees the signal near `1500 Hz` audio), send `CQ AG7EW CN87` (FT8 / FT4) or `AG7EW CN87 10` (WSPR on K6), plus `AG7EW` CW ID before/after.
4. Capture complex IQ on Pluto (`440.850 MHz`), mix down to 12 kHz USB WAV at `440.8485 MHz`, and decode with `sim/k6digi/ft8_wav.py` / `sim/k6digi/wsprref.py` (and optionally IC-7100 in `PKTUSB` at `440.8485 MHz`).

**Pass criteria (3a):**
- **FT8 / FT4:** 100% decode of `CQ AG7EW CN87` at bench SNR and with simulated AWGN down to `-18 dB` SNR; worst symbol frequency error `< 0.2 Hz`; out-of-band stepping spurs `< -40 dBc`; zero residual carrier outside occupied bandwidth.
- **WSPR (K6):** Clean decode of `AG7EW CN87 10`; measure crystal thermal drift over 110.6 s in `mHz/min` (verifying whether linear `REG_40` drift pre-compensation is needed).

#### Sub-stage 3b — Shaped 4FSK (`F1` 2400 Bd & YSF / DMR / M17 4800 Bd)
*Runs if Stage 1b / 2b confirms `±2.7–2.9 kHz` clean span via `exp = 8` or `exp = 7` + `REG_51 = 0xA07F`, and Stage 1d confirms multi-kHz `REG_40` modulation bandwidth.*

1. **2400 Bd RRC-shaped 4FSK (`F1`, ±2.7 kHz outer / ±0.9 kHz inner, 3–4× oversampled = 7.2–9.6 kS/s):** Pre-shift PLL down to the center of the `REG_40` range (`m = 128` -> `0 Hz` deviation), drive a precomputed root-raised-cosine (`alpha = 0.2` or `0.5`) 4FSK test frame (known PN9 + `AG7EW` ID) over `REG_40`. Fits K6 at `<= 117 us/write` (3× oversampled = `138 us/step`) and Mini once Stage 2b bus timing is `<= 60 us/write`.
2. **4800 Bd shaped 4FSK (YSF ±2.7 kHz / M17 ±2.4 kHz / DMR ±1.944 kHz):** On Mini (Stage 2b fast bus, 2–3× oversampled = 9.6–14.4 kS/s) or RT-950/UV-21, send a YSF header/data/terminator frame (`"AG7EW"`) or M17 frame and analyze with `python3 -m modem.k6c4fm analyze` on the Pluto capture.

**Pass criteria (3b):**
- Open 4-level eye on Pluto discriminator capture (`0` symbol errors), outer/inner deviation within `±5%` of target (`±2.7 / ±0.9 kHz` for `F1`/YSF; `±1.944 / ±0.648 kHz` for DMR), 99% occupied bandwidth inside a 12.5 kHz channel, and clean frame decode by `modem.k6c4fm` / `modem.ysf` / `modem.m17` with zero FIFO-latency drift.

---

### Stage 4 — UV-5R Mini `PACTL` (`REG_36[15:8]`) Envelope Bandwidth & Linearity Probe

**Goal:** Measure whether the UV-5R Mini's external PA bias path driven by BK4829 `REG_36[15:8]` (`PACTL`) is fast and linear enough for Polar EER voice SSB, or only for slower envelope modes (Polar BPSK31, raised-cosine CW).

**Prerequisites:** Stage 2b flashed on Mini.

**Deliverable:** `radios/uv5rmini/mod/pa_env_probe.c` (runs on `440.850 MHz`, `tx_pa = rf_tx_pa_max()`, `<= 9 s` over with `AG7EW` ID).

**Procedure (Pluto IQ capture at `500 kS/s` so envelope rise times are resolved to `2 us`):**
1. **Sub-test 4a — Static AM-AM and AM-PM curve (1.5 s):**
   - Key with unmodulated carrier, ramp `tx_pa_step(p)` from `p = 0` to `rf_tx_pa_max()` (`~180`) in steps of 4 (`30 ms`/step).
   - Host extracts RF amplitude `|z|` (dB and linear) and carrier phase `arg(z)` vs `p`:
     - Exact turn-on knee `pa_knee` (expected between 32 and 104 per [uv5rmini-characteristics.md](uv5rmini-characteristics.md#L75-L79)),
     - On/off carrier isolation `P(max) - P(0)` (dB),
     - Inverse-linearization LUT `pa_lut[0..255]`,
     - Total AM-to-PM phase shift across `pa_knee..max` (degrees).
2. **Sub-test 4b — Dynamic envelope frequency response & path-delay alignment (4.0 s):**
   - Modulate `tx_pa_step` with a sine wave (or square wave) between `pa_knee` and `rf_tx_pa_max()` at **100 Hz, 500 Hz, 1 kHz, 2 kHz, 3 kHz, 4 kHz, 6 kHz** (`0.5 s` each), while simultaneously toggling `REG_40` (`exp = 6`, `m = 40 <-> 216`) at a 500 Hz sync edge for the last `0.5 s`.
   - Host extracts envelope `-3 dB` corner frequency, 10–90% rise/fall times (us), and **differential group delay `D_pa - D_freq` (us)** between `REG_36` envelope edges and `REG_40` frequency edges!
3. **Sub-test 4c — SPI timing & CPU budget:**
   - Module logs exact `us` per `(REG_40 + REG_36)` pair write at default and boosted CPU clock (`cpu_clk.h` + `rf_bus_retime()`).

**Go / No-Go decision criteria:**
- **GO for Voice Polar EER SSB (proceed to Stage 5):**
  - Envelope `-3 dB` bandwidth `>= 2.5 kHz` (rise/fall `< 140 us`),
  - `>= 32` monotonic linearizable PA steps above `pa_knee`,
  - Carrier on/off suppression `>= 25 dB` (`pa = 0` vs `pa = max`),
  - Back-to-back `(REG_40 + REG_36)` write time `<= 120 us` (fits `>= 6 kHz` tick),
  - Consistent differential delay `|D_pa - D_freq|` measurable to `< 20 us`.
- **PARTIAL GO (Polar BPSK31 & raised-cosine CW only):** Envelope `-3 dB` BW is `200 Hz – 2.5 kHz` (board RC filter on `PACTL` is too slow for 3 kHz speech, but plenty fast for 31.25 baud BPSK31 and click-free CW shaping).
- **NO-GO for `REG_36` EER:** Envelope BW `< 200 Hz` or non-monotonic / hysteretic PA turn-on. Record in [uv5rmini-characteristics.md](uv5rmini-characteristics.md); keep constant-envelope digital SSB modes (Stage 3) on Mini and reserve Voice Polar EER for the RT-950 Pro's `DAC2` (Stage 6).

---

### Stage 5 — UV-5R Mini Polar EER SSB Voice Transmit (if Stage 4 is GO)

**Goal:** Demonstrate true voice SSB transmit on a single-BK4829 handheld using our own MIT [c/common/ssb_polar.c](c/common/ssb_polar.c) (fixed-point `int32` port for pi32v2 — no 64-bit arithmetic, same constraint as `radios/uv5rmini/mod/ssb_core.h`), linearized `pa_lut[]` from Stage 4, and AM-PM pre-compensation if Stage 4a showed `> 15 deg` AM-PM skew.

#### Stage 5a — Synthetic two-tone & stored speech (cable in, hands-free)
- **Deliverable:** `radios/uv5rmini/mod/polar_ssb_tx.c` (`440.850 MHz`, `<= 9 s` over, `AG7EW` ID).
- **Procedure:**
  1. Transmit 700 + 1900 Hz equal-amplitude two-tone USB (`2 s`) and LSB (`2 s`), sweeping differential delay trim `D` around Stage 4b's measured `D_pa - D_freq` in `±20 us` steps.
  2. Compare clamped instantaneous frequency (`[-450, +2450] Hz`, Hiram style) vs wider/unclamped excursions (`[-3000, +6000] Hz` if `exp = 7` / `8` allows, per [rt950-polar-sim.md](rt950-polar-sim.md#L129-L137)).
  3. Transmit 3 s of stored 8 kHz speech (`hts1a` clip) in USB with silence gaps.
- **Host measurement (Pluto IQ):** Measure opposite-sideband suppression (300–2700 Hz wanted vs mirror band, dB), carrier suppression in pauses (dB), two-tone IMD3, and out-of-band power (`±3..15 kHz`); save demodulated USB WAV for ear check.
- **Pass criteria:**
  - Opposite-sideband suppression `>= 18 dB` on two-tone and speech (matching Hiram's ~19 dB RT-950 benchmark; stretch `>= 25 dB` if 8 kHz updates fit),
  - Carrier suppression in silence `>= 25 dB`,
  - Clean, intelligible USB speech on Pluto demodulator and IC-7100 `PKTUSB`.

#### Stage 5b — Live voice SSB (armed test per [armed-tests.md](armed-tests.md))
- **Path A (cable in, BT HFP headset):** Feed 8 kHz voice from the Mini's Bluetooth HFP path (`mod/hsenc.c` / `mod/hsduplex.c`) into the Stage 5a Polar EER modulator.
- **Path B (cable out, internal mic on `PC6`):** Arm with `arm_mini.h` (`PULL CABLE / THEN UP`), sample 8 kHz 16-bit PCM from the AC695N audio codec (`mod/miccodec.c`) into the Polar EER modulator on `440.850 MHz` while Pluto records USB.
- **Optional full-transceiver milestone (requires Jeff's explicit 2 m TX approval):** Pair `polar_ssb_tx` with the Mini's existing Weaver complex-I/Q SSB receiver (`radios/uv5rmini/mod/ssb_core.h`) for a standalone 2 m SSB transceiver on an unmodified UV-5R Mini.

---

### Stage 6 — RT-950 Pro Linear RX Benchmark & Fleet Rollout (RT-950 Pro, UV-21 Pro, UV-32)

1. **RT-950 Pro — Dual-BK4829 linear RX benchmark (RX-only external PA off; can run independent of Stages 4–5 once RT-950 is on bench):**
   - **Goal:** Test whether Dual-BK4829 AM+BFO receive (`PA2`) works as a **phase-preserving IF-tap replacement** on the RT-950, and settle the two metrics Hiram does not report:
     1. **MDS sensitivity vs normal FM receive:** Drive a stepped Pluto CW / single-tone USB ladder on `440.850 MHz` (matching the level ladder in `pluto_bench.py steps` / `cw`), comparing FM receive SINAD/SNR against Dual-BK4829 AM (`REG_2B = 0x0500`, `rx_freq = dial + 1500 Hz`) with the idle chip keyed at `dial` (`DAC2 = 0 V`, zero TX switches) across `REG_36` BFO injection steps. Check where PCB BFO leakage starts desensitizing the RX front end vs where product detection goes non-linear on strong signals.
     2. **Audio passband ceiling:** Sweep Pluto carrier offset from `dial + 100 Hz` to `dial + 6000 Hz` on `PA2` with `REG_2B = 0x0500` (expected 3.1 kHz fixed filter wall, ruling out `F1` 2400 Bd ±2.7 kHz) and again with **Route 9 (`REG_47[11:8] = 9`) + `REG_2B = 0x0700`** ([rt950-characteristics.md](rt950-characteristics.md#L60)) to measure the exact `-3 dB` and `-10 dB` coherent bandwidth limit.
     3. **Phase preservation check:** Verify coherent phase tracking across a Pluto BPSK / CW / FT8 burst sampled on `PA2`.
   - *Record measured MDS delta vs FM and passband corners in [rt950-characteristics.md](rt950-characteristics.md).*
2. **RT-950 Pro TX (`radios/rt950/`):**
   - Replace 10 Hz PLL dithering in `radios/rt950/src/digi_tx.c` with all-ones CDCSS + `REG_40` (`exp = 2` for FT8/WSPR/FT4; `exp = 8` or `REG_51 = 0xA07F` for shaped 4FSK `F1`/YSF/M17/DMR), closing open questions 1–3 and 6 in [rt950-polar-sim.md](rt950-polar-sim.md#L296-L320).
   - Wire our MIT [c/common/ssb_polar.c](c/common/ssb_polar.c) (float on AT32F403A FPU) to `REG_40` (`exp = 7`, 8 kHz) + `DAC2` (`PA5`) for Polar EER voice SSB — measuring whether 8 kHz unclamped updates beat Hiram's claimed ~19 dB toward our simulated ~30 dB.
3. **UV-21 Pro (`radios/uv21/`):** Once a gated TX path exists, reuse Stage 3 (BK4829 CDCSS + `REG_40` FT8/FT4 & shaped 4FSK) directly and run Stage 4's `PACTL` probe on its board.
4. **UV-32 (`radios/uv32/`):** Once on bench, check `REG_00` (`0x4819` vs `0x4829`) and apply Stage 1/3 results directly.

---

## 4. Recommended execution order for Claude

| Run | Radio | Flash needed? | Module / Job | Key question answered | Update doc after run |
|---|---|---|---|---|---|
| **1** | K6 | No (RAM, `mod.run`) | `c/k6/mod/cdcss_probe.c` + Pluto `rx` | Does BK4819/FD6818 support DC-coupled all-ones CDCSS + `REG_40` (`exp = 2..9`, `0xA07F`, post-LPF BW)? | [k6-characteristics.md](k6-characteristics.md) |
| **2** | UV-5R Mini | No (RAM, `mini.system`) | `radios/uv5rmini/mod/cdcss_smoke.c` + Pluto `rx` | Confirms all-ones CDCSS (`REG_51` gain sweep & polarity) on our Mini's BK4829. | [uv5rmini-characteristics.md](uv5rmini-characteristics.md) |
| **3** | K6 *(if Run 1 passes)* | No (RAM, `mod.run`) | `c/k6/mod/cdcss_ft8.c` + `cdcss_4fsk.c` + Pluto `rx` | First true SSB-carrier FT8 and shaped 2400 Bd 4FSK (`F1`) from a BK4819 HT. | [k6-ft8-wspr.md](k6-ft8-wspr.md), [k6-c4fm.md](k6-c4fm.md) |
| **4** | UV-5R Mini | **Yes** (Stage 2b PR + Jeff OK) | Simulator tests -> trial flash -> `pa_env_probe.c` + Pluto `rx` | `REG_40` full sweep (`exp = 2..9`) + `PACTL` (`REG_36`) knee, AM-AM/AM-PM, and `-3 dB` envelope BW. | [uv5rmini-characteristics.md](uv5rmini-characteristics.md) |
| **5** | UV-5R Mini | No (RAM, `mini.system`) | `cdcss_ft8.c` (FT4) + `cdcss_4fsk.c` (4800 Bd) + `polar_ssb_tx.c` *(if Run 4 GO)* | Shaped 4FSK eye/OBW; measured opposite-sideband & carrier suppression on single-BK4829 Polar EER SSB. | [uv5rmini-characteristics.md](uv5rmini-characteristics.md) |
| **6** | UV-5R Mini | No (RAM, armed) | `polar_ssb_tx.c` with BT HFP / `PC6` mic (`arm_mini.h`) | Live-voice Polar EER SSB over the air on 440.850 MHz. | [uv5rmini-characteristics.md](uv5rmini-characteristics.md) |
| **7** | RT-950 Pro *(when on bench)* | RX-only test image | Dual-BK AM+BFO ladder + passband sweep on `PA2` | True MDS sensitivity vs FM receive and coherent audio passband (`0x0500` vs Route 9). | [rt950-characteristics.md](rt950-characteristics.md) |
