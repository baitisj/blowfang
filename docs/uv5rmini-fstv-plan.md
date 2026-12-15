# UV-5R Mini: 13 cm (2.4 GHz) FSTV Receive & Display Prototype Plan

*2026-12-13. Branch `dev/mini-vid`. Prototype implementation plan for receiving and rendering monochrome analog Fast-Scan Amateur Television (FSTV / ATV) on the Baofeng UV-5R Mini's AC695N (BR23) Bluetooth transceiver and 128×128 ST7735S LCD. Builds on the 6.000 MS/s 13 cm I/Q tap ([uv5rmini-bluetooth.md](uv5rmini-bluetooth.md), [uv5rmini-bt-sdr-plan.md](uv5rmini-bt-sdr-plan.md), `radios/uv5rmini/mod/btrx.c`) and the AC695N hardware FFT block (`radios/uv5rmini/mod/hw_fft.h`).*

> **Prerequisite from active 13 cm thread:** Jeff noted (2026-12-13) that the 13 cm low-SNR / sensitivity issue is being solved by **stopping the FM receiver while on 13 cm**. Before running bench jobs on this branch, rebase/merge that fix from `main` and ensure all `fstv` module builds keep the FM receiver / BK4829 quiet while receiving on 13 cm.

---

## 1. Feasibility Summary & Hardware Budgets

| Stage | Measured / Spec Hardware Fact | FSTV Implication |
| --- | --- | --- |
| **13 cm RF & ADC DMA** | `0x1CFCB4` (`words << 16 \| mode`) / `0x1CFCB8` (RAM addr): **6.000 MS/s complex I/Q** (`I` in `[15:0]`, `Q` in `[31:16]`), **~5.5 MHz usable passband** (`-2.75` to `+2.75 MHz`), VCO2 spans 13 cm (`2390–2450 MHz`). | Fits **AM-DSB / AM-VSB NTSC-M** (128-px horizontal Nyquist only needs **1.22 MHz** luma BW!) and **NB-FM-ATV** (`±1.0–1.5 MHz` dev). Standard wideband FM-ATV (`±4 MHz` dev, 12–18 MHz BW) aliases across `±3 MHz`. |
| **Hardware FFT (`JL_FFT`)** | Single general multi-bin HW FFT at `0x102000` (`mod/hw_fft.h`, verified in `mini-surfiq-b`): **0.34 ms** per 512-pt complex FFT at 48 MHz (**~0.14 ms** at 120 MHz); supports forward & inverse, complex & real, `N >= 64`. (`0x1CFDC0–E0` `BR_EST` is only a single-frequency trim correlator, not a second multi-bin FFT.) | Enables **512→256 frequency-domain shift + VSB Nyquist filter + 2× decimation** in **~0.21 ms/line** at 120 MHz → clean **3.0 MS/s** baseband (`158` samples per 52.6 µs active NTSC line). |
| **CPU & Clock** | pi32v2, default 48 MHz, rampable to **96–120 MHz** via `mod/hs_clk.h` (`clk_set("sys", 120000000)`). | At 120 MHz, 20 cycles/sample @ 6 MS/s (or 40 cycles/sample @ 3 MS/s) — easily supports fast AM envelope, H/V sync, and `JL_FFT` strip processing. |
| **RAM** | **192 KB** total SRAM; **88 KB** module arena (`MM_ARENA = 0x10000`). 1 NTSC line (`63.555 µs`) = **381.3 words ≈ 1.53 KB**; 1 full field (`262.5 lines`, `16.68 ms`) = **400.4 KB** (> 2× total SRAM). | **Full-field capture does not fit in RAM.** Use **rolling-strip capture** (`8K–12K` words = 32–48 KB = 21–32 NTSC lines/burst, assembled across 4–6 fields → **10–15 fps**), or **line-skipping capture** (1 line burst every 2–4 lines → **15–30 fps** in 2 KB). |
| **Display (`ST7735S`)** | `128×128` RGB565 (32 KB/frame; or 24 KB in 12-bit RGB444 `0x3A=0x03`) on `SPI1` (`0x1E1D00`), which supports hardware DMA (`spi_dma_send` in `fw/src/mini_app.c`). | **Not the bottleneck.** Even at safe `6 MHz` SPI1 DMA: **~22 fps**; at ST7735S rated `15 MHz`: **~57 fps**. Using `128×120` video + 8 px status bar matches NTSC's **240 active lines/field** at an exact **2:1** vertical ratio. |

---

## 2. Part 97 Legal & Bench Constraints

- **Standing 13 cm authorization is already in place** in `tools/bench_jeff_ok.py`:
  - `PREFIX_OK["mini-13cm-"] = BAND13`: any bench job whose ID starts with `mini-13cm-` (e.g., `mini-13cm-vid-*`) may transmit with the Pluto anywhere in **`2400–2450 MHz`** at gain **`<= -10.0 dB`**, any test signal, `AG7EW` ID first and last, 150 s cap per send, valid through `2027-01-31`.
- **Recommended test frequency:** **`2410.000 MHz`** (center of test signal; ±2 MHz occupies `2408–2412 MHz`, staying inside US 13 cm Primary Amateur `2390–2417 MHz` and `BAND13` `2400–2450 MHz`, and clear of BLE advertising channels `2402`, `2426`, `2480 MHz`). `2405.000 MHz` is an acceptable alternative.
- **Station identification:** Every Pluto FSTV transmission must send `AG7EW` MCW ID first and last via `pluto_bench.py`'s `id_track()`, **and** render `AG7EW` visually inside the transmitted test card.
- **Mini modules are strictly receive-only:** Never enable the BT TX PA or TX DAC. Always save/restore `WLA_CON8` (11/11 crystal caps), `SPI1_CON`/`SPI1_BAUD`, and CPU clock (or exit cleanly via watchdog reset if analog clocks cannot be restored). Never hold `LCD_CS` (`PB5`) low across `api->poll()` (which may service `BFSG` screen grabs or SPI NOR flash).

---

## 3. Phased Prototype Path

### Phase 0: Standalone 2.4 GHz RX, Long-Burst DMA, & I/Q Quality (`mod/fstv.c`, `-D VID_MODE=0`)

**Goal:** Capture long (`8K–12K`-word), repeatable `6.000 MS/s` complex I/Q bursts **without** `btctrler.a` running (reclaiming ~45 KB of code/RAM and avoiding the BLE scan stall seen in `mini-btcw-b`), verify high SNR with the FM receiver stopped on 13 cm, and characterize I/Q image rejection and burst re-arm timing.

- **Step 0a — Live-RX register diff:**
  1. Merge/rebase the incoming 13 cm SNR fix ("FM receiver stopped while on 13 cm") from `main`.
  2. In `btrx.c` (or a one-shot diagnostic build), dump `0x1E1900..0x1E19FC` (`WLA_CON0..63`) and `0x1CFC00..0x1CFDFC` (`MDM`) *during* an active 6 MS/s capture where the Pluto CW marker is clearly visible.
  3. Diff that snapshot against `btsdrprobe.c`'s standalone `bt_hw_init()` (`WLA20 = 0`) to identify the exact LNA / mixer / RX-enable / AGC register bits that `btsdrprobe.c` missed.
- **Step 0b — Standalone RX bring-up (`VID_MODE=0`, no `--jl-lib btctrler.a`):**
  1. Stop the FM receiver (per the 13 cm SNR fix), initialize the BT RF front end directly using the Step 0a register set, and tune `2410.000 MHz` via VCO2 fractional-N (`WLA_CON11/12/13` + `WLA_CON30[2:1]` bank lock check from `btsdrprobe.c`).
  2. Run against a Pluto CW marker on `2410.000 MHz` (`mini-13cm-vid-p0a`, gain `-10` down to `-30 dB`). Confirm the tone tracks `-500 / 0 / +500 kHz` LO steps and matches or beats `btrx`'s SNR.
- **Step 0c — Long-burst DMA & re-arm characterization:**
  1. Test `0x1CFCB4` burst lengths: `512, 2048, 4096, 8192, 12288, 16384` words (`85 µs` to `2.73 ms`, i.e., `1.3` to `43` NTSC lines).
  2. Time 20 back-to-back `4096`-word and `420`-word (1-line) bursts at `120 MHz` (`mod/hs_clk.h`) using a hardware timer to measure:
     - Exact sample rate (confirm `6.000 MS/s` continuously across long bursts);
     - Minimum inter-burst re-arm gap in µs (determines whether single-line-skip mode is viable in Phase 3);
     - Whether any bit in `0x1CFCB4[15:0]` or `0x1CFC7C` enables circular/continuous DMA or alternate decimation rates.
- **Step 0d — Image rejection & carrier IF selection:**
  1. Measure tone vs. mirror (`-f_IF`) across `-2.5..+2.5 MHz` in `250 kHz` steps with default low-IF vs. `close_zeroif()` (`0x1CFC24` bit 31, `0x1CFC50` bit 6) and tap modes `0` and `1`.
  2. Check whether manual LNA/IF gain (`WLA` / `0x1CFD80..9C`) gives usable headroom without clipping a strong carrier.
- **Pass criteria:**
  - Standalone receive-only RAM module (no `btctrler.a`) reliably captures `>= 8,192`-word (`>= 21` NTSC lines) contiguous `6.000 MS/s` I/Q bursts with zero timeouts or watchdog resets;
  - Clean CW marker `>= 30 dB` above noise floor (at Pluto `-10` to `-20 dB`) tracking LO steps 1:1;
  - Documented max burst size, re-arm latency, best tap mode, and image-rejection profile (deciding `0 Hz` zero-IF vs. `+1.5 MHz` low-IF + `JL_FFT` shift).

---

### Phase 1: Bench Pluto Part 97 FSTV Test-Card Generator (`tools/pluto_bench.py fstv`)

**Goal:** Transmit a clean, self-verified 13 cm analog FSTV test card from the bench Pluto so we prove the on-air waveform before debugging the Mini's demodulator.

- **Video timing spec (262-line progressive NTSC-compatible field):**
  - Horizontal rate: `15,734.26 Hz` (`63.555 µs/line`); field rate: `60.05 Hz` (`16.651 ms/field`).
  - Line structure: `1.5 µs` front porch (blanking), `4.7 µs` H-sync (`0%` IRE), `4.7 µs` back porch (blanking = `28.6%` IRE), `52.6 µs` active video (`33%` black to `100%` peak white).
  - Vertical sync (lines 1–9): standard pre-equalizing, broad V-sync (`27.1 µs` low per half-line on lines 4–6), and post-equalizing pulses so a real NTSC sync separator locks cleanly; active image on lines `20..259` (`240` active lines = exact `2:1` mapping to `120` display rows).
- **Test card graphic (`128×120` monochrome):**
  - Rows `0..29`: 8 vertical grayscale bars (`0..255` step ramp) for black-level clamp and contrast verification.
  - Rows `30..79`: bold high-contrast **`AG7EW`** + `13CM FSTV` block letters beside 1/2/4-pixel vertical resolution bars (verifies horizontal bandwidth and H-sync jitter).
  - Rows `80..119`: checkerboard + 45° diagonal wedge (immediately exposes H-sync drift or line tearing) + optional moving bright square across 16 precomputed fields (`--motion`, for Phase 3 live-FPS confirmation).
- **Modulation modes (`--mode`):**
  1. `am` *(default — Phase 2 first target)*: Negative-modulated **AM-DSB** (`sync tip = 1.00`, `blanking = 0.75`, `black = 0.70`, `white = 0.15`), baseband luminance LPF at `1.5 MHz` → **3.0 MHz** RF bandwidth at `4.000 MS/s` Pluto TX rate (`tx_bw = 4_000_000`, proven streaming rate from `cmd_adv`).
  2. `vsb` *(Phase 4)*: Standard NTSC-M **AM-VSB** (`-0.75 MHz` vestigial LSB, `+2.2 MHz` USB, carrier at `-0.75 MHz` inside Pluto's 4 MS/s span).
  3. `nbfm` *(Phase 4)*: **Narrowband FM-ATV** (`±1.25 MHz` peak deviation, baseband LPF `1.2 MHz`: `sync tip = -1.25 MHz`, `blanking = -0.50 MHz`, `white = +1.25 MHz`).
- **Pluto TX & bench integration:**
  - Precompute 1 full field (`66,606` samples at `4.000 MS/s` ≈ 266 KB; or 4–8 fields so line phase wraps with `< 0.1 µs` error), wrap with `id_track()` MCW `AG7EW` ID first and last, stream via `stream()` under `mini-13cm-*` standing OK (gain `<= -10 dB`, `<= 150 s` cap).
  - Add `--check S` (same pattern as `AdvCheck` in `pluto_bench.py`) + a Python reference demodulator (`tools/fstv_rx.py`) that captures `S` seconds on the Pluto's own RX, verifies H-sync period (`63.555 µs ± 0.2 µs`), V-sync lock, and grayscale bar monotonicity, and writes `fstv_ref.png` into the run folder.
  - Wire `pluto.fstv` into `tools/bench_runner.py` (with the same `mini-13cm-*` / gain / duration guards as `pluto.adv`) and add unit tests in `tests/test_pluto_fstv.py`.
- **Pass criteria:**
  - `pytest tests/test_pluto_fstv.py` passes (waveform timing, spectrum containment, ID framing, round-trip Python demod);
  - Bench rehearsal `mini-13cm-vid-txcheck-a` (`pluto.fstv --mode am --hz 2410000000 --gain -10 --seconds 15 --check 0.2`) produces a crisp, readable `fstv_ref.png` with locked H/V sync and monotonic bars.

---

### Phase 2: Demodulator Core & Single-Strip Reception (`mod/fstv_core.h`, `mod/host/fstv_host.c`, `VID_MODE=1`)

**Goal:** Demodulate real over-the-air 13 cm FSTV strips on the Mini and verify them bit-exact against host simulation before adding live LCD streaming.

- **Portable demodulator (`radios/uv5rmini/mod/fstv_core.h`, pure `int32` / `pi32_lint`-clean):**
  - **Front-end Path A (Fast zero-IF AM envelope):**
    - Remove DC offset (slow IIR or burst mean) + optional 2-parameter I/Q imbalance fix (`Q' = (a*Q + b*I) >> 10`).
    - Alpha-max-beta-min magnitude: `mag = max(|I|,|Q|) + (3 * min(|I|,|Q|) >> 3)` (~1% accuracy, zero multiplies).
    - Decimate `6.000 MS/s` by 2× (boxcar pair → `3.000 MS/s`, `190.67` samples/line, `158` samples/active line).
  - **Front-end Path B (`JL_FFT` 512→256 hardware-accelerated filter + shift + 2× decimate):**
    - Uses `mod/hw_fft.h` (`0x102000`) at `120 MHz`:
      1. 512-pt forward complex HW FFT on 512 raw 6 MS/s samples (~0.14 ms, overlap-save hop = `384` samples ≈ 1 full NTSC line).
      2. Extract `256` frequency bins centered on the visual carrier (shifting any low-IF carrier, e.g. `+1.5 MHz`, cleanly to DC; optionally applying VSB Nyquist taper on the vestige and zeroing out-of-band noise).
      3. 256-pt inverse complex HW FFT (~0.07 ms) → `192` valid **3.000 MS/s** complex baseband samples per block (~0.21 ms/line).
    - Output feeds either AM envelope (`mag`) or NB-FM discriminator (`(I_prev * Q - Q_prev * I) / (I² + Q²)`).
  - **Sync separator & automatic black-level clamp:**
    - Estimate `sync_tip` (98th percentile / peak envelope in burst) and `blank_lvl` (back-porch average `6–9 µs` after falling sync edge); set sync slicer halfway between `sync_tip` and `blank_lvl`.
    - Flywheel H-sync locked to `190.67` samples/line (`@ 3.0 MS/s`), searching a narrow `±6`-sample window around the predicted next sync edge for noise immunity.
    - Broad-pulse V-sync detector (`sync_width > 15 µs` vs. `4.7 µs` H-sync) resets `line_idx = 0`.
    - Resample the `52.6 µs` (`158` samples @ `3.0 MS/s`) active window to **128 pixels** (`0..255` grayscale, inverted for negative-modulated AM, clamped to `[blank_lvl .. white_lvl]`).
- **Host test (`radios/uv5rmini/mod/host/fstv_host.c`):**
  - Feeds synthetic noisy AM-DSB, AM-VSB, and NB-FM-ATV I/Q (and Pluto `--check` captures) through `fstv_core.h` and checks H/V sync accuracy, bar monotonicity, and `hwfft_config` words (run in CI alongside `iqpan_host.c`).
- **Bench run (`mini-13cm-vid-strip-a`):**
  - Pluto sends 30 s of `am` test card on `2410.000 MHz` (`-10 dB`).
  - Mini (`VID_MODE=1`, 120 MHz) captures 2–3 bursts of `12,288` words (`~32` lines each), demodulates on-radio with Path A (and Path B `JL_FFT` if carrier is at low-IF), prints sync metrics (`vid sync lines= h_ok= v_pos= tip= blk= ms=`), and dumps 16 demodulated 128-pixel rows in hex over the cable (plus 1 raw burst optional) to reconstruct a PNG on the host.
- **Pass criteria:**
  - `> 95%` H-sync lock across the burst, horizontal jitter `< ±2 px`, V-sync detected cleanly;
  - Host-reconstructed strip from the Mini's demodulated output clearly displays the grayscale bars and `AG7EW` lettering.

---

### Phase 3: Live Rolling-Strip Video on the Mini's 128×128 ST7735S Screen (`VID_MODE=2`)

**Goal:** Render live **~10–15 fps** monochrome FSTV directly to the Mini's ST7735S screen with SPI1 DMA, verified by remote `BFSG` screen grab and Jeff's eye.

- **SPI1 DMA LCD blitter (`radios/uv5rmini/mod/lcd_dma.h`):**
  - Implement fast row/strip blitting using `JL_SPI1` DMA registers (`0x1E1D00` + `ADR`/`CNT` from `br23.h` / `cpu/br23/spi.c`, referencing `spi_dma_send(SPI1, ...)` in `fw/src/mini_app.c`).
  - Precompute a 256-entry big-endian RGB565 grayscale LUT (`gray565[256]`) so packing 128 luma bytes into 256 SPI bytes is a single LUT loop (~2 µs/row at 120 MHz).
  - Start with safe `SPI1_BAUD` (`6–8 MHz`), then test `12–15 MHz` (within ST7735S's 66 ns write spec).
  - Always save/restore `SPI1_CON` and `SPI1_BAUD` and deassert `LCD_CS` (`PB5 = 1`) before any `api->poll()` call.
- **Field-locked rolling-strip scheduler (128×120 video + 8 px status bar):**
  - **Arena RAM layout (~60 KB of 88 KB used):**
    - `48 KB` (`12,288` complex words = `32.2` NTSC lines) DMA capture buffer;
    - `4 KB` `JL_FFT` scratch (`512` complex `int32` pairs);
    - `4 KB` RGB565 strip staging buffer (`16 rows × 128 px × 2 B` — zero full framebuffer needed since ST7735S GRAM holds the image!).
  - **Loop:**
    1. Acquire V-sync timestamp `t_vsync` using a `1 µs` hardware timer (or `100 µs` `api->ticks()` with software flywheel); re-sync whenever a burst includes V-sync.
    2. Across 8 consecutive fields (`k = 0..7`), wait until `t_vsync + (20 + 30*k) * 63.555 µs`, grab a `~32`-line (`2.05 ms`) burst covering 30 source lines, demodulate every 2nd line into **15 display rows** (or 16 rows across 7.5 strips = `120` rows), and fire SPI1 DMA to `(0, 15*k, 128, 15)`.
    3. Total time per complete `128×120` frame = `8 fields × 16.65 ms = 133 ms` (**7.5 fps**) — or with `16K`-word bursts (43 lines → 20 display rows/field, 6 fields/frame): **10.0 fps**!
    4. *(Stretch — Phase 3b, if Phase 0 shows `< 10 µs` re-arm latency):* Single-line skip mode — capture 1 line (`420` words = `70 µs`), skip 1–3 lines while demodulating & DMA-pushing that row → **15–30 fps** in a 2 KB capture buffer.
  - **Bottom 8-pixel status bar (`y = 120..127`, `surf_fonts.h` 4×6 stripe font):**
    - Displays frequency (`2410.0`), mode (`AM`/`VSB`/`FM`), sync state (`LOCK`/`SCAN`), FPS, and SNR.
- **Keypad controls:**
  - `UP` / `DOWN`: tune LO ±100 kHz (`*` toggles ±25 kHz fine step).
  - `1` / `3`: step preset 13 cm ATV channels (`2405.0`, `2410.0`, `2411.5`, `2417.0`, `2427.5`, `2441.5 MHz`).
  - `2`: cycle demod mode (`AM-ENV` → `AM-FFT` → `VSB-FFT` → `NB-FM`).
  - `4` / `6`: adjust contrast / gain offset (`0` = auto clamp).
  - `5`: freeze/unfreeze frame (ideal for `BFSG` inspection).
  - `EXIT` (or `BFMX` on cable): cleanly tear down, restore `SPI1` / clock / `WLA_CON8`, and return `0`.
- **Bench verification (`mini-13cm-vid-live-a`):**
  - Pluto runs `pluto.fstv --mode am --hz 2410000000 --gain -10 --seconds 45` (with `--motion` optional).
  - Mini (`VID_MODE=2`, `-D VID_FREEZE_S=20 -D VID_RUN_S=40`) locks, renders live frames, freezes at `t = 20 s` so the runner can take a `BFSG` screen grab (`screen.png`), and logs `vid fps= lock= tip= blk=`.
- **Pass criteria:**
  - `BFSG` screen grab (`screen.png`) directly from the Mini's ST7735S GRAM shows recognizable grayscale bars, `AG7EW` test card text, straight vertical edges (low jitter), and intact bottom status bar;
  - Sustained `>= 7.5 fps` with zero watchdog resets and clean return to the base image.

---

### Phase 4: AM-VSB (`JL_FFT`) & Narrowband FM-ATV (`±1.25 MHz`)

**Goal:** Extend the verified Phase 3 display pipeline to standard vestigial-sideband AM-ATV and narrowband FM-ATV.

1. **AM-VSB (`--mode vsb`, `mini-13cm-vid-vsb-a`):**
   - Tune carrier to `+1.5 MHz` (or `-0.75 MHz` depending on Phase 0 image rejection).
   - Enable `JL_FFT` 512→256 VSB Nyquist filter (linear rolloff from `0.0` at `-0.75 MHz` through `0.5` at `0 Hz` to `1.0` at `+0.75..+2.0 MHz`).
   - Verify crisp edges without VSB low-frequency smear in `BFSG` grab.
2. **Narrowband FM-ATV (`--mode nbfm`, `mini-13cm-vid-fm-a`):**
   - Use `JL_FFT` 512→256 (`±1.5 MHz` passband) followed by fixed-point FM discriminator (`(I_prev * Q - Q_prev * I) / (I² + Q²)`).
   - Verify grayscale linearity and sync lock at `±1.25 MHz` deviation, then test how much wider deviation (`±1.5`, `±2.0 MHz`) stays watchable before Nyquist folding degrades the image.

---

## 4. Planned File Map

| File | Role |
| --- | --- |
| `radios/uv5rmini/mod/fstv_core.h` | Pure `int32` demodulator (AM envelope, `JL_FFT` 512→256 shift/VSB/decimate, NB-FM discriminator, H/V sync separator, black-level clamp). |
| `radios/uv5rmini/mod/host/fstv_host.c` | Host unit & synthetic-waveform tests for `fstv_core.h` (run in CI). |
| `radios/uv5rmini/mod/lcd_dma.h` | Self-contained `SPI1` DMA blitter for ST7735S with full register save/restore. |
| `radios/uv5rmini/mod/fstv.c` | Standalone receive-only RAM module (`VID_MODE=0` probe, `1` strip dump, `2` live display). |
| `tools/fstv_rx.py` | Reference Python FSTV demodulator for Pluto `--check` and Mini raw/strip verification. |
| `tools/pluto_bench.py` | Add `cmd_fstv` (`am` / `vsb` / `nbfm` test card, `AG7EW` MCW ID first & last, `--check`). |
| `tools/bench_runner.py` | Allow `pluto.fstv` step under `mini-13cm-*` standing OK with standard TX caps. |
| `tests/test_pluto_fstv.py` | Unit tests for Pluto test-card generation, timing, ID framing, and round-trip demod. |
| `.github/workflows/uv5rmini.yml` | CI build of `fstv` variants, `pi32_lint.py`, `fstv_host`, and `test_pluto_fstv.py`. |

---

## 5. Risks & Concrete Fallbacks

| Risk | Fallback |
| --- | --- |
| Standalone `WLA20=0` RX takes multiple iterations to match `btctrler.a`'s RX state. | **Fallback:** Let `btctrler.a` initialize RX once, then mask BT baseband IRQs during DMA bursts. Costs ~30 KB of arena RAM (limits bursts to ~4K–6K words = 10–16 lines → ~5–7 fps), still enough to prove Phases 2–3 end to end while standalone init is refined. |
| `0x1CFCB4` max contiguous burst is `< 8K` words (e.g., 2K or 4K words). | **Fallback:** Use `4K`-word bursts (`10.7` lines = 5 display rows/field → ~4–6 fps) or switch directly to Phase 3b single-line `420`-word bursts with line-skipping. |
| Image rejection stays `0–3 dB` within `±1.5 MHz` even after `close_zeroif()`. | **Fallback:** Place visual carrier at `+1.5` to `+2.0 MHz` (where rejection is already `10–20 dB`) and shift to DC with `JL_FFT`, or apply a 2-parameter software I/Q balance calibration measured on a CW tone. |
| `SPI1` DMA has quirks at 120 MHz CPU clock. | **Fallback:** Polled `SPI1_BUF` at `SPI1_BAUD = 3` (~12–15 MHz) between strips still transfers a 16-row strip (4 KB) in ~3 ms with zero DMA risk. |

## 6. Status (2026-12-14, bench runs `mini-13cm-vid-*`)

- **The tap writes each burst backwards in time.** That is why the picture looked mirrored in runs h-l, which first read as an AGC ramp. Run n (a card black on the left, white on the right) proved it. `fv_reverse` puts a burst in time order. `FV_AMFR`/`FV_AMFX` read it backwards directly, with no extra pass.
- **Live picture works:** Pluto card at 2410 MHz, AM, gain -10. On the Mini, the card correlates 0.94-0.95 with what was sent (coherent AM front end, runs q, cc, ee, gg). Moving the Mini changes the picture, so integration matters at this level.
- **Speed at 48 MHz: about 4.1 frames/s** (was 1; a frame = the 8 picture strips, run mini-13cm-vid-ll). Changes:
  - Lean coherent front end: 50 → 13.6 ms a burst. `FV_AMFX` (`VID_DET 5`, the default) does projection plus a 7-tap half-band in one pass and turns the phase by rotation.
  - Pixels: no end checks inside the burst.
  - Levels: in 32 bits.
  - The strip goes to the panel by SPI1 DMA at 12 MHz (`VID_LCD`), about 3× faster than `px_put`. The draw happens while the module waits for the next strip.
  - Clock: raising the CPU (`VID_CLK`, JieLi's `clk_early_init`) makes the 13 cm receiver deaf until a reset, and divider-only writes (`VID_CLKD`) change nothing. So the module stays at 48 MHz.
- Then (runs ii-ll): the V-sync strip only when the last anchor is 40 fields old, strips not repeated within 4 bursts, the module built `--opt 2` with its once-a-burst code kept small (`minsize`), and a flywheel sync that folds the profile only near where the field's timing puts the box (about 7% of bursts fall back to the whole line).
- **What limits it now:** the front end, about 13 ms of a ~30 ms burst (it barely changed at -O2, so it is load-bound), then pixels at 4.5 ms and the draw at 4 ms. Next idea: project only the active part of each line.
- **Steamboat Willie** (public domain, 12 fps clip) plays live with `VID_INTEG 2`: shapes and motion show, but it is noisy at this signal level.
- **NBFM** at this level stays below the FM threshold (run g), so AM remains the mode.

---

## 7. Speed Round 4 Prototype & Bench Test Plan (branch `dev/mini-vid-speed`)

*2026-12-14. Targets the 48 MHz memory-access ceiling found after PR #498 (4.1 fps: `dsp` ~13 ms + `pix` ~4.5 ms + `draw` ~4 ms ≈ 22 ms CPU/burst across ~69,540 RAM accesses/burst).*

### What changed on `dev/mini-vid-speed`

1. **Direct active-only coherent AM (`-D VID_DIRECT=1`, default on for `VID_MODE=2`, `VID_DET=5`):**
   - Replaces the 3-pass `FV_AMFX` + `fv_sync_at` + `fv_raw_acc` pipeline (~69,540 RAM ops/burst) on locked AM picture strips (`have_phi && strip != 0 && !vid_fm && sync_hint >= 0`) with `fv_direct_sync()` + `fv_direct_line()` / `fv_direct_line_acc()` in `radios/uv5rmini/mod/fstv_core.h` (**~17,000 RAM ops/burst**, ~4× less RAM traffic, zero SNR loss).
   - Uses a 5-tap `[1, 2, 2, 2, 1] / 8` coherent kernel whose DC cancels identically (no `mi`/`mq` pass needed), with an exact zero at `fs/4` (LO leak) and a double zero at `fs/2` (`-1.5 MHz` mirror).
   - Estimates carrier phase/frequency `(ph0, dph)` from 64-sample H-sync/back-porch windows (`±93.75 kHz` unambiguous, refined across the burst to ~15 Hz), folds only the flywheel sync window directly into `prof[]` without writing `env[]`, and demodulates only the 128 active pixels per line straight from raw backwards tap words (fusing each 2-line row pair directly into 32-bit-packed `acc[r]`).
   - Falls back cleanly to `fv_front_fuse()` + `fv_sync()` if `fv_direct_sync()` misses; `dir=` in the 2 s `vid` log counts bursts handled by the direct path.
   - **Host verification (`fstv_host`, ASan + UBSan clean):** `+23 kHz` correlation vs `FV_AMFX` is **`0.9944`** (edge within `0.32` sample of ground truth), `-60 kHz` locks cleanly beyond `FV_AMFX`'s `±47 kHz` limit, and weak-signal `sim(22, 20, 600, 4)` achieves **`589/600` (98.2%)** sync (vs `499/600` = 83.2% for `FV_AMFX`).
2. **Overlapped ping-pong SPI1 DMA (`-D VID_LCD_OVERLAP=1`, default `VID_LCD`):**
   - Uses a 512 B `lcd_row[2][128]` ping-pong buffer + 512 B `gray565_be[256]` LUT (`1 KB` total RAM, plus `256 B` `dir_r0[128]` = `+1.25 KB` static RAM) to stream the *previous* strip to the ST7735S one 256-byte row at a time during `demod()`/`pix`, hiding the ~3–4 ms draw behind pixel work.
   - Starts only *after* `b13_grab()` finishes (never competes with the 6 MS/s tap DMA) and always calls `lcd_async_finish()` (`px_end()` + `LS_BAUD` restore) before `A->poll()`.
3. **8-bit frame strip mask (`-D VID_STRIDE=1`, default `1`) & subsampled `fv_levels32_fast()`:**
   - Visits all 8 picture strips once per frame in soonest-arrival order (dropping `draw` from `lead` when overlapped), and subsamples per-frame histogram levels 4×4 (8× fewer RAM loads; full `fv_levels32()` is kept for `VID_FREEZE_S` dumps).
4. **Optional half-line motion mode (`-D VID_HALF_LINES=1`, default `0`):**
   - Demodulates 1 of the 2 field lines per display row (~13k RAM ops/burst, `-3 dB` SNR) for higher FPS on motion clips like *Steamboat Willie*.
5. **Upgraded `VID_CLKD=1/2/3` clock probe (no `clk_early_init`):**
   - Logs hex `c0`, `dv`, `c2`, `p0`, `p1` before/after (`vid clkd pre` / `now`).
   - `VID_CLKD=1`: halves `SYS_DIV[7:0]` (`hsb_div`) if even, else halves `CLK_CON2[5:2]` `pdiv`, keeping `lsb`/`sfc` constant.
   - `VID_CLKD=2`: selects `PLL_192M / 2 = 96 MHz` (`CLK_CON2[5:0] = 4<<2|0`, `CLK_CON0[8:6]=7`) without touching `PLL_CON0` or `WLA8/9`.
   - `VID_CLKD=3`: selects `PLL_480M / 4 = 120 MHz` (`CLK_CON2[5:0] = 8<<2|3`, `lsb=sfc=2`).

### Bench test sequence for Claude

All runs use the standing `mini-13cm-*` `BAND13` OK (`2410.000 MHz`, AM, Pluto gain `-10 dB`, `AG7EW` MCW ID first & last).

1. **Run 1 — Default Speed Round 4 live card (`VID_DIRECT=1`, `VID_LCD_OVERLAP=1`, `VID_STRIDE=1`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=2 -D VID_FREEZE_S=25 -D VID_RUN_S=45 --opt 2 -o fstv2_r4.m5u
   ```
   - **Check `vid ready words=`:** confirm `cap_words` is still `>= 11,430` words (~30 lines) after the `+1.25 KB` static buffers (if tighter than 30 lines, check code size of `fv_direct_sync` / `fv_direct_line`).
   - **Check 2 s `vid` telemetry:** `dir=` should cover `>= 90%` of locked picture bursts (`fb=` low), `dsp + pix` should drop from ~18 ms/burst to ~5–8 ms/burst, and `draw` should drop from ~4 ms/burst to `< 1 ms/burst`.
   - **Pass bar:** card correlation `>= 0.94`, clean `BFSG` screen grab (no SPI1 DMA tearing or dropped rows), and sustained **~7.5–11+ fps** at 48 MHz (up from 4.1 fps).

2. **Run 2 — A/B isolation (only if Run 1 shows surprises):**
   - Add `-D VID_LCD_OVERLAP=0` to measure `VID_DIRECT=1` alone (and see whether concurrent SPI1 DMA causes any SRAM bus wait states during `pix`).
   - Add `-D VID_DIRECT=0` to measure `VID_LCD_OVERLAP=1` + `VID_STRIDE=1` alone against PR #498.
   - Optional panel speed test: `-D VID_LCD_BAUD=2` (`16 MHz` SPI1, slightly above ST7735S's 15 MHz spec; verify clean `BFSG` / visual).

3. **Run 3 — Motion mode (*Steamboat Willie*):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=2 -D VID_HALF_LINES=1 -D VID_INTEG=2 --opt 2 -o fstv2_half.m5u
   ```
   - Compare live FPS (target **~10–14 fps** at 48 MHz) and visual motion clarity vs `VID_HALF_LINES=0`.

4. **Run 4 — Clock unlock probe without `clk_early_init`:**
   - Start with a quick probe on CW or card:
     ```bash
     python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
       -D VID_MODE=0 -D VID_CLKD=1 -D VID_SPEED=1 -o fstv0_clk1.m5u
     ```
   - Read `vid clkd pre` / `vid clkd now` (`c0 dv c2 p0 p1`) and `vid speed` (`t2` count for the fixed loop). If `VID_CLKD=1` leaves speed unchanged (or confirms `PLL` is already running), test `-D VID_CLKD=2` (96 MHz) and `-D VID_CLKD=3` (120 MHz) in `VID_MODE=0` first to verify 13 cm stays awake and `slow_clk()` restores cleanly on exit.
   - If 96 or 120 MHz keeps 13 cm awake, combine `-D VID_CLKD=2` (or `3`) with Run 1 (`VID_MODE=2 --opt 2`) for **~15–20+ fps**.

### Round 4 bench results (PR #499) & Round 4b follow-up

**What PR #499 proved on the radio (`r4ad`, `r4e`, `r4d1c`/`r4d2`/`r4d3`):**
- **Overlapped SPI1 DMA worked immediately:** `draw` dropped from `~4 ms/burst` to `0.22 ms/burst` (`draw=22 ms` / 2 s in `r4e`).
- **Live card (`r4e`, 10 strips of 24 lines):** **`5.0 fps`**, card correlation **`0.952`**, no gaps (vs `4.0 fps` / `0.955` control `ll5`).
- **Two bottlenecks exposed by `r4e` (`wait=168 grab=166 dsp=487 pix=947 draw=22`, `dir=755 fb=211`):**
  1. The 5-tap sliding window in `fv_direct_line`/`fv_direct_line_acc` held ~25–28 live values on the 16-register `pi32v2`, causing heavy stack spilling (`pix=947 ms` / 2 s = `9.5 ms/burst`) and ~8 KB of code bloat (shrinking `cap_words` to `9,728` words → 10 strips instead of 8).
  2. Wrapping the sync window across `k = 0/189` in a single loop caused ~20% fallbacks even at `z = 530`, and re-estimating `dph` from scratch with 32-sample halves caused ~80% fallbacks on weak signals (`z = 60–90`).
- **Clock breakthrough (`r4d1c`/`r4d2`/`r4d3`):**
  - Pre-change registers (`c0=000001c3 dv=00000000 c2=00000ce0 p0=3440002b p1=1fa030ee`) confirm the PLL is **already locked at 480 MHz** with all outputs enabled (`c2=0x0ce0` = `192M / 4 = 48 MHz`).
  - `VID_CLKD=1/2` switched `PLL_SYS` to **`96 MHz`** (`c2=0x0cd0`) with `dv=0x1100` (`/2` in both `lsb` and `sfc`) → CPU ran at **`96 / 2 = 48.0 MHz`** (`loop200k=58`).
  - `VID_CLKD=3` switched `PLL_SYS` to **`120 MHz`** (`c2=0x0ce3`) with `dv=0x2200` (`/3` in both `lsb` and `sfc`) → CPU ran at **`120 / 3 = 40.0 MHz`** (`loop200k=70 = 58 × 48/40`, exact!).
  - **All three left 13 cm working!** That proves `CLK_CON2` *did* raise `PLL_SYS` to 96/120 MHz safely without `clk_early_init`, and one of the two `SYS_DIV` nibbles (`0x0100` `lsb` vs `0x1000` `sfc`) divided the CPU clock back down.

**What changed in Round 4b:**
1. **Zero-spill 4-tap `[1, 1, 1, 1]/4` direct kernel (`fv_tap4`):** Still cancels DC, `fs/4` LO leak, and `-1.5 MHz` mirror identically with **+1.4 dB narrower noise BW**; uses ~9 live registers (zero spills), zero `switch`, and zero per-pixel phase-rotation multiplies (`fv_phasor` refreshed every 4 pixels). Host `fstv_host`: `+23 kHz` edge within `0.016` sample of ground truth, `corr 0.9952`, weak-signal stripes improved `188 vs 70 → 196 vs 62`.
2. **Persisted `carr.dph` + seam-free sync wrap:** Carries locked `dph` across bursts (+32 dB coherent gain on weak signals) and splits wrapped sync windows `[a, L)` + `[0, b-L)` identically to `fv_sync_at`.
3. **Code/BSS slimming (`~4.8 KB` reclaimed) + auto `VID_STRIPS=0`:** Fallback `fv_front_fuse`/`fv_fold`/`fv_raw_acc` marked `FV_FB_SMALL` (`minsize`), `gray565_be` shrunk to 64 entries (`128 B`, bit-exact for RGB565), `VID_STRIPS=0` auto-picks `8` strips (`>= 11,850` words) or `10` strips (and caps picture-strip `bw` so 10-strip mode doesn't grab unused lines).
4. **Targeted clock probes (`VID_CLKD=4/5/6`):**
   - `VID_CLKD=4`: `96 MHz` (`c2=0x0cd0`), `dv=0x0100` (`lsb=/2` = 48 MHz, `sfc=/1`).
   - `VID_CLKD=5`: `96 MHz` (`c2=0x0cd0`), `dv=0x1000` (`lsb=/1`, `sfc=/2` = 48 MHz).
   - `VID_CLKD=6`: `120 MHz` (`c2=0x0ce3`), `dv=0x0200` (`lsb=/3` = 40 MHz, `sfc=/1`).

**Round 4b bench sequence for Claude:**
1. **48 MHz direct kernel check (`VID_MODE=2 --opt 2`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=2 -D VID_FREEZE_S=25 -D VID_RUN_S=45 --opt 2 -o fstv2_r4b.m5u
   ```
   - Check `vid ready words= ... strips=` (8 or 10 auto-selected, zero black-row gaps), `fb=` drops from ~20% to `< 2%`, `dsp` + `pix` drops sharply from `487 + 947 = 1,434 ms` / 2 s, card correlation `>= 0.95`, and new 48 MHz FPS (target **~8–12+ fps**).
   - Optional weak-signal check (lower Pluto gain or move Mini) to confirm persisted `dph` eliminates the 80% fallback rate and row smearing.
2. **Isolate the 96/120 MHz `SYS_DIV` nibble (`VID_MODE=0 -D VID_SPEED=1`):**
   - Run `-D VID_MODE=0 -D VID_CLKD=4 -D VID_SPEED=1` (`dv=0x0100, c2=0x0cd0`) and `-D VID_MODE=0 -D VID_CLKD=5 -D VID_SPEED=1` (`dv=0x1000, c2=0x0cd0`).
   - Whichever prints `loop200k≈29` (2.0× faster than `58`) with 13 cm still awake unlocks **96 MHz** cleanly! If `VID_CLKD=4` wins, also probe `-D VID_CLKD=6` (**120 MHz**, `loop200k≈23`, 2.5× faster!).
3. **Combine winner (`VID_CLKD=4` or `5` or `6`) with `VID_MODE=2 --opt 2`** (note: if `VID_CLKD=5` wins, pass `-D VID_LCD_BAUD=7` so SPI1 stays at 12 MHz on a 96 MHz `lsb`) for **15–22+ fps** live FSTV!

---

## 8. Mini 13 cm Analog Front-End Gain & Noise-Floor Test Plan

*2026-12-14. Systematic receive-only plan to check whether extra usable SNR is still hiding in the UV-5R Mini's AC695N 2.4 GHz analog RX chain (`WLA0..WLA21`, `MDM_24`, IF sign, and local noise floor) before relying solely on TX power or DSP gains.*

### Measurement rules & safety invariants
- **Measure SNR, not raw amplitude:** Log `pk_db` (carrier FFT bin), `flr_db` (median noise bin), **`snr_db = pk_db - flr_db`**, `img_db` (image rejection at `-f_IF`), raw ADC RMS (`ri`/`rq`), and FSTV `z` / `snr10`. Extra PGA gain only improves SNR if we are currently ADC-quantization-limited (`ri/rq` tiny) or if an earlier LNA/mixer stage is under-biased.
- **Hold physical geometry fixed:** Do not move the Mini or Pluto between paired variants (internal PCB BT antenna nulls easily swing 6–10 dB).
- **Strictly receive-only:** Never write TX PA / TX DAC bits (`WLA4..WLA7` TX fields, `bt_rf_tx_*`). Always save and restore every swept register between variants and on exit, plus `WLA8` crystal caps. All Pluto runs stay under the standing `mini-13cm-*` `BAND13` OK (`2410.000 MHz`, `-10 dB`, `AG7EW` MCW ID first & last).

### Step 8.1 — Run the sweeps already built into `fstv.c` (`VID_MODE=4`)

1. **Test 8.1a — `WLA2`/`WLA3` PGA & RX preset sweep (`VID_SWEEP=1`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=4 -D VID_SWEEP=1 -D VID_SWEEP_N=40 -o fstv4_wla.m5u
   ```
   - `bt13_rx.h` currently maxes `WLA2[14:12] = 7`, but leaves **`WLA3[11:8] = 0xA`** (10 of 15, copied from `btrx_dctrim`).
   - Variant 5 tests `WLA3[11:8] = 0xF`, alongside `0x0`, `0x5`, `WLA2[14:12] = 0/3/5/7`, and toggles on `WLA2[7]` and `WLA3[0]`.
   - **Check:** Compare `z=` and `vid prof` step height across variants (confirming variants 0 and 10 match as drift controls). If `0xF` beats `0xA`, sweep all `0x8..0xF` to find the exact SNR peak before ADC clipping or NF rise.

2. **Test 8.1b — IF sign & frequency sweep (`VID_SWEEP=2`, `+1.5 MHz` vs `-1.5 MHz`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=4 -D VID_SWEEP=2 -D VID_SWEEP_N=40 -o fstv4_if.m5u
   ```
   - `docs/uv5rmini-bluetooth.md` (`mini-btcw-c`) measured the quiet noise floor rising **~5 dB from `-0.75` to `+1.5 MHz`** — right where FSTV currently parks the carrier (`ifk = +6`).
   - Variant 4 tests **`ifk = -6` (`-1.5 MHz`, high-side LO)**; variants 1–3 and 5 test `+0.5`, `+0.75`, `+1.0`, `+2.25 MHz`; variants 6–8 test `WLA20` hardware AGC-sequencer values (`0xFF4FFFFE`, `0xFFFFFFFE`, `0x00B00000`).
   - **Pass bar:** If `-1.5 MHz` (`ifk = -6`) yields `>= +2 dB` higher `z`/SNR than `+1.5 MHz`, add a high-side LO mode (`LO = khz + 1500` + conjugate sign in `fv_tap4`/`fv_front_fuse`) for instant free sensitivity.

3. **Test 8.1c — `MDM_24` complex low-IF vs `close_zeroif()` (`VID_SWEEP=0`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     -D VID_MODE=4 -D VID_SWEEP=0 -D VID_SWEEP_N=40 -o fstv4_m24.m5u
   ```
   - `bt13_rx.h` sets `MDM_24 |= 0x80000000` (zero-IF), where image rejection at `-1.5 MHz` is only `0–3 dB` (so image-band noise folds in). Variant 2 clears bit 31 to test whether analog complex low-IF rejects image-band noise (`+2–3 dB` potential) without distorting the line profile.

### Step 8.2 — Paired `btctrler.a` vs `bt13_rx.h` Live RX Register Diff

- **Why:** `btrx.c` (`btctrler.a`, `mini-btcw-b/c`) saw **20–26 dB** CW SNR over floor, whereas early standalone `bt13_rx.h` (`mini-13cm-man-b`) saw **15–18 dB**. We need to know whether that gap was just antenna position or missing analog RX bias bits in `bt13_rx.h`.
- **Procedure (without touching or moving the Mini between runs):**
  1. Transmit CW on `2405.000 MHz` (or `2410.000 MHz`) at `-10 dB`.
  2. Run `btrx.c` (`btctrler.a`) with 512-pt FFT spectrum enabled (`-D BR_SPEC=1`) and dump `WLA0..WLA21` (`0x1E1900..0x1E1954`) and `MDM_00..MDM_A0` (`0x1CFC00..0x1CFCA0`) while actively receiving.
  3. Immediately run standalone `bt13_rx.h` (`btsdrprobe` mode 5 or `fstv` mode 0) on the exact same frequency, logging the same 512-pt FFT `pk_db`/`flr_db`/`snr_db`/`img_db`/`ri`/`rq` and full `WLA0..WLA21` + `MDM` dump.
- **High-priority fields to diff:**
  - `WLA0` (`0x1E1900`): LNA bias / current bits (`bt13_rx.h` uses `0x00448725 | (1<<18)`).
  - `WLA1` (`0x1E1904`): bits `[25:22]` (IF/LNA trim written by `bt_rxtrim_init` in `btsdrprobe.c`) and `[19:18]`.
  - `WLA2` (`0x1E1908`) & `WLA3` (`0x1E190C`): LNA/mixer/PGA gain and IF bandwidth fields (BLE 1M vs 2M).
  - `WLA5` (`0x1E1914`) & `WLA6` (`0x1E1918`): `bt_rxtrim_init` writes `WLA5 |= 0x847` and `WLA6[24:13]`, which `bt13_rx.h` currently leaves at `bt_analog_part_init` defaults.
- Apply any differing RX bits from `btctrler.a` to `bt13_rx.h` one at a time (restoring after each) and keep only those that raise `snr_db` cleanly.

### Step 8.3 — Fine-Grained Analog RX Field Sweep (only if Step 8.2 shows headroom)

If Step 8.1 or 8.2 finds `>= +1 dB` gain or shows `btctrler.a` beating `bt13_rx.h`, add a small CW sweep (512-pt FFT, 8 grabs per step, Pluto CW `2410 MHz` `-10 dB`, restore after each step):
1. **`WLA3[11:8]` (`0..15`):** Full 16-step curve of `pk_db`, `flr_db`, `snr_db`, and `ri/rq` to see whether `ri/rq` scales linearly (gain stage) and where noise figure / compression bends.
2. **`WLA1[25:22]` (`0..15`)** and **`WLA2[11:8]` (`0..15`):** Check LNA/mixer/IF-filter steps (never touching TX-only bits in `WLA4..7`).
3. **Hardware AGC (`WLA20` live value from Step 8.2 + `0x1CFD98/9C`):** Verify whether hardware AGC locked at its max table entry (`[19:16]=0xB, [11:8]=0xF`, proven top gain in `mini-13cm-gain-a`) beats manual `WLA20=0` + `WLA2/WLA3`.
4. **Card sharpness check:** Any winning analog filter/gain setting must be re-tested on the AM test card (`VID_MODE=2`) to verify `1/2/4-px` vertical bars don't blur (too-narrow IF) and sync tips don't clip.

### Step 8.4 — Local Noise-Floor Hygiene & Polarization Map

1. **Cable-out vs cable-in (`VID_ARM=1`):** Run the exact same `VID_MODE=2` test with the USB serial cable plugged in vs unplugged (`-D VID_ARM=1 --level 3`) and compare `z=` and card correlation to measure conducted USB/PC noise on 13 cm.
2. **Peripheral noise check:** Compare CW `flr_db` with the LCD backlight (PB7) off vs on and confirm whether BK4829 idle/sleep affects the 2.4 GHz floor.
3. **Orientation / polarization baseline:** Rotate the Mini through 4 orientations (upright, horizontal, face-to-Pluto, back-to-Pluto) while watching live `z=` every 2 s to map the internal BT PCB antenna's main lobe before doing weak-signal range tests.

### Decision Gate
- **Gain found (`>= +2 dB` SNR in Steps 8.1–8.4):** Bake the winning `WLA`/`MDM`/IF-sign setting directly into `radios/uv5rmini/mod/bt13_rx.h` (and `fstv.c`/`fstv_core.h` if high-side `-1.5 MHz` IF wins) and verify on `mini-13cm-vid-*`.
- **Mini RX already at its thermal/NF floor (`< 1 dB` left in analog RX):** Close out RX hardware tuning and take the guaranteed **+13 dB TX/DSP wins** (Pluto `AMP 0.5→0.9` `+5.1 dB`, bipolar coherent video `+8.1 dB`, motion-adaptive IIR `+6 dB` on clips, and/or raising `BAND13` cap above `-10 dB`).

---

## 9. Color FSTV Prototype (`dev/mini-vid-color`, I/Q Line-Sequential Color)

*2026-12-14. Following the 120 MHz `cpu_clk.h` unlock (PR #501) and `0 dB` 13 cm Pluto TX cap (PR #502) that pushed B&W FSTV to 10 fps, this branch prototypes full-color live FSTV on the UV-5R Mini's 16-bit RGB565 ST7735S LCD with zero RF bandwidth expansion and full B&W backward compatibility.*

### Signal design (I/Q Line-Sequential Color, `--mode color`)
- **In-phase (`I`, `±1.25 MHz`):** Identical negative AM luminance `Y` (`SYNC=1.00`, `BLANK=0.75`, `BLACK=0.70`, `WHITE=0.15`). Existing B&W coherent AM builds (`VID_COLOR=0`) decode the monochrome picture cleanly with zero crosstalk.
- **Quadrature (`Q`, `±600 kHz`):** Strictly `0.0` during H-sync, V-sync, equalizing/broad pulses, and back/front porch so carrier phase lock `(ph0, dph)` is unaffected. During active video:
  - Even active lines (`20, 22, …, 258`, first line of each display row): `Q = +0.70 * Cb` (`Cb ∈ [-0.5, +0.5]`)
  - Odd active lines (`21, 23, …, 259`, second line of each display row): `Q = +0.70 * Cr` (`Cr ∈ [-0.5, +0.5]`)
- **Peak power:** Sync tip remains `1.00` peak (`|z| <= 0.78` on saturated active colors) → **0 dB peak RF power penalty**.
- **Mini RX (`-D VID_COLOR=1 -D VID_CPU_MHZ=120`):**
  - `fv_direct_color_ph()` refines `carr->ph0` strictly over the `Q=0` `0.7..7.3 µs` sync+back-porch window so saturated left-edge colors never skew hue.
  - `fv_tap4_iq()` extracts both `Y` and `C` from the same 4 tap loads (cancelling DC and the `-1.5 MHz` mirror on both axes), calibrating chroma directly against sync height (`s->tip - s->blank`).
  - `4:2:0` chroma buffers `acc_u[60][64]` + `acc_v[60][64]` cost only **7.5 KB** (`int8_t`), leaving `cap_words` sized for **10 or 12 strips** (`vid_nstrips()` auto-selects `8 / 10 / 12` cleanly with zero black-row gaps).
  - Integer BT.601 `YUV → RGB565` runs inside `lcd_pack_row()` while SPI1 DMA clocks out the previous row (`~13 µs` at 120 MHz vs `170 µs` SPI row time → **0 ms added draw time**).
  - At `VID_FREEZE_S`, the module dumps standard `vid pic R H HEX` (Y) plus `vid u CR HEX` and `vid v CR HEX` (60 rows × 64 signed bytes) for host RGB reconstruction.

### Bench test sequence

1. **Test 9.1 — Pluto self-check on the SMPTE color test card (`--mode color --check`):**
   ```bash
   python3 tools/pluto_bench.py fstv --hz 2410000000 --mode color --seconds 8 --gain -10 --check 0.2 --out /tmp/fstv_color_chk
   ```
   - Verify `lock > 95%` and inspect `/tmp/fstv_color_chk.png` (8 SMPTE bars: White, Yellow, Cyan, Green, Magenta, Red, Blue, Black; yellow `AG7EW`, cyan `13CM COLOR`, RGBY checkerboard, grey ramp + hue wheel).

2. **Test 9.2 — Mini live color test card at 120 MHz (`VID_COLOR=1 -D VID_CPU_MHZ=120`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/fstv.c \
     --level 6 --opt 2 -D VID_MODE=2 -D VID_COLOR=1 -D VID_CPU_MHZ=120 \
     -D VID_INTEG=2 -D VID_FREEZE_S=20 -D VID_RUN_S=35 -o fstv2_color.m5u
   ```
   - Transmit `--mode color --gain 0` (or `-10`) on `2410.000 MHz`.
   - **Check:**
     - `vid ready` prints `mhz=120 mode=color`, `strips=10` (or `12`), and zero black rows.
     - Target **8–10 fps** with `dir > 90%`, `draw ≈ 0`, and crisp SMPTE bar colors on the Mini glass (and verify `vid u`/`vid v` freeze dump).
     - Confirm clean `cpu_clk_restore(A)` on exit (back to 48 MHz, cable and 13 cm healthy on next run).

3. **Test 9.3 — Live Color Cartoon Clip (`make_clip --color` + `--mode color`):**
   ```bash
   python3 tools/pluto_fstv.py clip cartoon.mp4 cartoon_color.npz --start 30 --seconds 120 --fps 12 --color
   python3 tools/pluto_bench.py fstv --hz 2410000000 --mode color --video cartoon_color.npz --seconds 120 --gain 0
   ```
   - Run the Mini with `-D VID_MODE=2 -D VID_COLOR=1 -D VID_CPU_MHZ=120 -D VID_INTEG=1 --level 6 --opt 2` (or `-D VID_ARM=1` for cable-out viewing!).
   - Recommended public-domain Technicolor test clips (bold primaries for `128×120`): Fleischer *Popeye* two-reel specials (1936–1939), Fleischer *Superman* (1941–1943), or Warner Bros. *Merrie Melodies* (1939–1943, e.g., *The Wacky Wabbit*).

### Bench results (2026-12-14, Pluto gain 0, Mini at 120 MHz)

- **First color picture (run `mini-13cm-vid-c1a`, amp 0.5):** 11 fps, 12 strips. The Mini's RGB correlates 0.92 / 0.93 / 0.89 with the card, and all 8 bars have the right hue.
- ***The Wacky Wabbit* (1942, public domain)** played twice end to end (runs `w3a`-`w6a`, amp 0.9) at about 9 fps, z 600-1600. The clips are 4 × 110.5 s at 12 fps, quantized to RGB565 so each fits the bench inbox (16 MiB a file, 32 MiB a job), so 2 parts go in each job. The sound is not sent, because Part 97.113(a)(4) bars music.
- **The color card now carries the Blowfang fish** (`tools/pluto_fstv_fish.png`, cut from `docs/img/blowfang-logo.jpg`). Run `x1a` at amp 0.9 ran at 9.5-10 fps. The card correlates 0.97 / 0.97 / 0.96 overall, and the fish alone 0.92 / 0.86 / 0.90.
- `radios/uv5rmini/tools/fstv_lines.py` turns the freeze dump's `vid u|v` lines into `PREFIX-color.png`.

---

> Lessons, hardware facts and ideas from this round: [uv5rmini-fstv-notes.md](uv5rmini-fstv-notes.md).

## 10. Hardware `JL_FFT` Digital FSTV (`dev/mini-vid-ofdm`, DATV-OFDM + Golay + DXT1)

*2026-12-14. First digital fast-scan TV mode for the UV-5R Mini, leveraging the AC695N's dedicated 512-point hardware FFT accelerator (`JL_FFT` at `0x102000`, `mod/hw_fft.h`, verified `0.34 ms` at 48 MHz / `~0.14 ms` at 120 MHz) for snow-free, zero-tint-drift, 16-bit full-color digital video over 13 cm.*

### Waveform & codec design (exact 2:1 Pluto↔Mini FFT match)
- **Pluto TX (`tools/pluto_datv.py`, `pluto_bench.py datv`):** `3.000 MS/s`, `N=256` IFFT, `CP=32` → `288` samples/symbol (`96.000 µs`), subcarrier spacing **`11,718.75 Hz`**, occupied BW **`±1.125 MHz`** (192 active subcarriers `-96..-1, +1..+96`, DC nulled, soft PAPR clip `3.2× RMS` for `+3.5 dB` average TX power).
- **Mini RX (`mod/datv.c`, `mod/datv_core.h`):** `6.000 MS/s` tap with LO `1.500 MHz` below carrier → **`N=512` hardware `JL_FFT`** has identical **`11,718.75 Hz`** bin spacing with the OFDM center landing at **exact bin `+128`** (`CP=64`, `576` tap words/symbol). Zero software mixer needed; LO DC (bin `0`) and the `-1.5 MHz` mirror (bin `384`) are 100% orthogonally separated!
- **Sync, CFO & Equalization:**
  - Decimated-by-4 Schmidl-Cox STF preamble (`bb4` cancels DC and `-1.5 MHz` mirror) finds symbol timing within the `±32`-sample CP margin and estimates fractional CFO (`±11.7 kHz`).
  - LTF preamble locks integer CFO over `±6` bins (**`±70 kHz`** total crystal pull-in!) and builds a de-ramped 5-bin smoothed channel estimate `H[192]` (`+2.2 dB` SNR over 1-bin LTF).
  - 16 comb pilots track per-symbol Common Phase Error across 12 QPSK data symbols (`176` data subcarriers × `2` bits = `352` raw bits/symbol = **`3.67 Mbps`** air rate).
- **FEC & 4-Color Video Codec:**
  - **Rate-1/2 Extended Golay `(24, 12)`** (`d_min = 8`, corrects up to 3 bit errors per 24-bit codeword) interleaved across all 12 time symbols and frequency stride `19`, plus **CRC-16/CCITT** per strip.
  - Each 14-symbol packet (`8,064` tap words = `1.344 ms`) delivers **262 net bytes** = header + **32 × 8-byte 4-color DXT1 `4×4` RGB565 blocks** (`128 × 4` full-color strip) + CRC-16.
  - 30 strips = one complete `128×120` 16-bit color frame (`40.32 ms` on air = **`24.8 fps`**). Because DXT1 strips blast straight to the ST7735S LCD GRAM via SPI1 DMA (no `30 KB` analog accumulator), `datv.c` has `~70 KB` free arena RAM and grabs `16,384`-word bursts (`2.73 ms`) catching **1–2 complete packets per grab** asynchronously!

### Bench test sequence

1. **Test 10.1 — Pluto self-check (`pluto_bench.py datv --check`):**
   ```bash
   python3 tools/pluto_bench.py datv --hz 2410000000 --seconds 6 --gain -10 --check 0.2 --out /tmp/datv_chk
   ```
   - Verify `datv check` reports `30/30 strips`, high `CRC ok`, and crisp RGB SMPTE card in `/tmp/datv_chk.png`.

2. **Test 10.2 — Mini live `JL_FFT` DATV receiver at 120 MHz (`mod/datv.c`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
     --level 6 --opt 2 -o datv.m5u
   ```
   - Transmit `pluto_bench.py datv --hz 2410000000 --seconds 30 --gain 0` (or `--gain -10`).
   - **Check:**
     - `datv fft hw=1 bin=37 us=...` confirms `JL_FFT` passed startup self-test (~140 µs at 120 MHz).
     - `datv ready` prints `words=16384 hwfft=1 mhz=120`.
     - `datv fps=... stf=... crc=... cov=30 cfo=...` shows CRC-clean strips snapping crisp SMPTE color bars onto the LCD with zero snow, and clean `cpu_clk_restore(A)` on exit.

3. **Test 10.3 — Live Digital Color Cartoon Clip (`pluto_bench.py datv --video`):**
   ```bash
   python3 tools/pluto_bench.py datv --hz 2410000000 --video cartoon_color.npz --seconds 120 --gain 0
   ```
   - Uses the exact same `--color` `.npz` clip built for Section 9 — compare analog I/Q color (`fstv.c -D VID_COLOR=1`) directly against `JL_FFT` digital DXT1 color (`datv.c`) side by side!

### Bench results (2026-12-14) and where DATV stands

- **Clip level.** The first live run (`mini-13cm-vid-d1a`, gain 0, amp 0.5, clip 3.2 × RMS) found the preamble in about 80% of bursts but passed no CRC: about 45 of 175 Golay words were bad a packet. A raw tap capture (`d2a`, `fstv.c VID_MODE 3`) decoded on the host with `pluto_datv.receive` failed the same way (79 of 175 bad). That puts the fault in the link, not the Mini code: only about 8 dB a subcarrier got through. OFDM clipped at 3.2 × RMS carries about 6 dB less average power than the analog card at the same DAC peak.
- **Fix (PR #506).** `CLIP_RMS` went from 3.2 to 2.0, which is +3.9 dB of average power at the same peak; at a 16 dB peak SNR the reference receiver goes from 0 to 25-27 of 32 strips. `pluto_bench.py datv --amp` (up to 0.9 under the full-power OK) adds +5 dB.
- **Run `d3a` (gain 0, amp 0.9): DATV decodes.** About 2 of every 3 detected packets pass CRC (3,247 in 100 s, about 33 a second), with about 2 bad Golay words a packet. Each 2-second window covers about 24 of the 30 strips, which is roughly **1.1 full frames a second**. Analog color runs at 9-11 fps.
- **Rendering bottleneck.** The Pluto sends 744 packets a second (a full frame every 40.32 ms), but the Mini catches only 1-2 packets a grab, at about 49 grabs a second. In each 2 s, the module spends about 1,540 ms demodulating (about 15 ms a burst), 265 ms grabbing and 65 ms drawing. Demod time, not the air, limits the frame rate. Ways forward:
  1. A cheaper demodulator: skip the STF search once locked, fold the LTF into the pilots, and decode Golay with a table lookup.
  2. Demodulate only packets whose strip is older than the others (read the 4-byte header first).
  3. Have the Pluto repeat each strip so a slow receiver still fills the frame evenly.
  4. Interpolate between frames on the Mini (keep the last good strip and fade).
- **Picture dump (`-D DATV_DUMP=1`).** Each strip's last clean DXT1 payload is said at the end as `datv dx S Q HEX`. `DATV_DUMP_FRESH_S` limits the dump to the strips of the last N seconds. `fstv_lines.py` makes `PREFIX-datv.png` from them. The default build is byte-identical.
- **First DATV picture (run `r1a`, 2026-12-14 17:41Z, gain 0, amp 0.9, `DATV_DUMP`).** All 30 strips matched the sent DXT1 bit for bit. 94% of detected packets passed CRC, and each 2 s covered all 30 strips: about 49 strips a second, or 1.6 frames a second. What remained soft came from the DXT1 encoding, not the link.
- **Better DXT1 encoder (Pluto side, the Mini unchanged).** Each block tries the luminance ends and the ends of its principal colour axis, refits them twice by least squares on the RGB565 colours the Mini draws, and keeps the best. On the card that is 24.6 -> 28.8 dB PSNR, and Wacky Wabbit frames go from about 30.2 to 32.7 dB, at about 25 ms a frame. The card's fish now sits on the 4×4 block grid (x 64, row 32), which brings the card to 32.4 dB.
- **Faster demodulator (runs `p1a` -> `p2a`, 2026-12-14, gain 0, amp 0.9, `-D DATV_PROF=1`).** A Timer 2 profile (`datv prof stf= fft= eq= fec=`, ms per 2 s) put each packet at about 15 ms: preamble search 5.4, symbol FFTs with CFO de-rotation 5.0, channel and equalizer 3.1, de-interleave + Golay + CRC 1.8. Changes in `datv_core.h`:
  - the STF search computes the exact Schmidl-Cox metric (with its divide) only where |P| >= 0.4375 R, stops 40 samples past a strong plateau, and refines the plateau with sliding sums;
  - one de-rotation table per packet replaces a sine lookup per sample per symbol (each symbol's start phase is common and the pilots' CPE removes it);
  - the integer CFO search tries the last good bin +-1 first;
  - hard bits go straight to their coded-bit place (k steps 2,700 mod 4,224), so Golay reads 24 consecutive bits; Golay parity and CRC-16 use small tables.

  Per packet: STF 5.4 -> 0.9 ms, FFT 5.0 -> 3.7 (the JL_FFT alone is 147 us x 13 = 1.9 ms), eq 3.1 -> 2.3, FEC 1.8 -> 0.2. **Frame rate 1.5-1.6 -> 2.6-2.7 fps** (about 82 clean strips a second), with 96% of detected packets passing CRC. On the host, a sweep of random packets, CFOs, timings and noise levels decodes the same as before. What's left in each 2 s: demod about 1,190 ms, grab 455 ms (real time: 16,384 words are 2.7 ms), draw 157 ms. Next levers: retune the Mini's LO to cancel the CFO so de-rotation can be skipped, and overlap the JL_FFT with equalization.
- **Range** has not been measured yet (DATV has only run at gain 0). Analog color holds lock down to gain -20 at amp 0.9.

---

### 10b. Speed & Soft-FEC Upgrade (`dev/mini-vid-ofdm-speed`, zero Pluto TX change)

*2026-12-14. Targets the `run d3a` demod bottleneck (`dsp=1,540 ms`, `grab=265 ms`, `draw=65 ms` per 2 s → ~1.1 fps, 2/3 CRC-clean, ~2 bad Golay words/pkt) while remaining **100% wire-compatible** with `tools/pluto_datv.py` on `main`.*

#### What changed (`mod/datv_core.h`, `mod/datv.c`)
1. **T2 packet + 30-strip flywheel (`DATV_FLYWHEEL=1`, default `1`):** Exploits the exact `6.000 MS/s / 46,875 Hz = 128` tap words/tick ratio (`8,064 / 128 = 63.000` T2 ticks/packet, `1,890` ticks/frame). Once locked onto any CRC-clean strip, grabs shrink from `16,384 → 8,576` words (`1.429 ms`, half the grab time), STF search narrows from `2,000 → 112` `bb4` steps (`DV_FW_SEARCH=448`), integer CFO narrows to `kc ± 1` (`4.3×` fewer LTF correlations), and a 30-bit `todo` mask prioritizes unvisited strips arriving within 6 packets (`~8 ms`) without idling when a lone strip is far away. Auto-falls back to full `16,384`-word scan after 3 consecutive misses.
2. **Single-pass zero-recompute STF (`dv_find_stf`):** A 64-entry history ring `(rq, rpr, rpi)` computes the plateau midpoint and fractional CFO in one pass, eliminating the `33 × 64 × 2 = 4,224`-call `dv_bb4()` recomputation loop.
3. **Zero-divide de-interleaver + LUT Golay + 4-sample block phasor:** Exploits `DV_IL_MUL = 97 = 8 × 12 + 1` (`sym++; pos += 8; ...`) to remove **4,200 software integer divisions/packet** on `pi32v2`; replaces 12-iteration Golay parity & popcount loops with 6-bit split LUTs (`320 B`, early-exit when syndrome is 0); steps the CFO phasor once per 4 samples in `dv_sym_fft` (`4×` fewer trig lookups, `< 1°` max error); removes inner divisions in the 5-bin LTF smoother (`* 6554 >> 15`), DXT1 `/ 3` (`* 10923 >> 15`), and CRC-16 (nibble LUT).
4. **Full Soft-Decision Chase-2 Golay `(24, 12)` (`DV_CHASE=1`, default `1`):** Stores 8-bit matched-filter bit reliabilities (`dv_sym_rel[12][352]`, `4.2 KB`) during QPSK slicing. Whenever hard Golay fails (`dec < 0`, 4-bit errors) **or** flips 3 bits (catching silent 5-bit miscorrections), `dv_golay_chase2()` tests all 16 flip patterns of the 4 least-reliable bits and picks the minimum-penalty codeword (`~0.15 ms/pkt` at threshold). Verified in `mod/host/datv_host.c` at the `run d3a` noise cliff (`noise=34`, `~1.35` hard failures/pkt): **`DV_CHASE=0`: `4/20` (20%) → `DV_CHASE=1`: `20/20` (100% bit-exact CRC-ok, 32 codewords rescued)**.
5. **Overlapped SPI1 DMA LCD draw (`DATV_LCD_OVERLAP=1`, default `DATV_LCD`):** Overlaps each `1,024`-byte strip DMA transfer with the next burst's demod (strictly finished before `A->poll()`, `status()`, and `b13_grab()`), dropping `draw` from `65 ms` toward `~0 ms`.
6. **3-band `|H|` tilt diagnostic (`hb=lo/mid/hi`):** Logs mean LTF magnitude across lower (`-96..-33`), middle (`-32..+32`), and upper (`+33..+96`) subcarriers to expose any Mini analog IF rolloff at `+2.2..+2.6 MHz`.

#### Results on the Mini (2026-12-14, gain 0, amp 0.9, `-D DATV_PROF=1`)

Merged with `main` after PR #513, which had made its own demodulator speedups (1.6 -> 2.7 fps: STF metric prefilter, per-packet de-rotation table, linear coded-bit placement, small Golay/CRC tables).

| Run | Build | fps | per packet: STF / FFT / eq / FEC (ms) | wait / grab / dsp per 2 s (ms) |
|---|---|---|---|---|
| `p2a` | `main` after #513 | 2.6-2.7 | 0.9 / 3.7 / 2.3 / 0.2 | 0 / 455 / 1,190 |
| `g1a` | this branch as written | 2.7 | 0.3 / 3.3 / 2.5 / 1.9 | 166 / 237 / 1,331 |
| `g2a` | combined (below) | **3.4-3.5** | 0.3 / 2.6 / 2.5 / 0.26 | 220 / 300 / 1,220 |
| `e3a` | + subcarrier tables, `say_q` | **3.9-4.0** | 0.3 / 2.6 / 2.3 / 0.23 | 280 / 340 / 1,330 |
| `e4a` | + 4x copy loop, one kc guess | 4.2-4.3 | 0.3 / 2.2 / 2.2 / 0.2 | 305 / 371 / 1,271 |
| `e5a` | + STF prefilter (max + 3/8 min) | 4.1-4.2 | 0.3 / 2.2 / 2.2 / 0.26 | 332 / 361 / 1,260 |
| `e6a` | + `DATV_STREAM` (demod while the tap fills) | **4.7-4.8** | 0.5 / 2.2 / 2.1 / 0.18 | 245 / 55 / 1,395 |
| `e8a` | + LCD DMA kicked once the tap ends | **4.8-4.9** | 0.5 / 2.3 / 2.1 / 0.18 | 461 / 56 / 1,444 |
| `e9a` | + `DV_DEC2` (half-band, 3 MS/s, 256-point FFT) | **6.1** | 0.5 / 1.9 / 2.2 / 0.18 | 204 / 70 / 1,683 |

- The flywheel works as designed: after lock, every grab is a flywheel grab (`fb=0`), grab time halves and the STF search nearly vanishes. Nearly 100% of found packets pass CRC.
- Chase-2 is worth about 2 dB. A host sweep (random packets, CFOs and timings, 40 bursts a level) decodes 42/42 where hard Golay gets 19/42, and 20/41 where hard gets 1/41. But reading 24 reliabilities through the de-interleaver cost 1.9 ms a packet.
- **Combined build:**
  - the equalizer writes each hard bit and its reliability straight to its coded-bit place (k steps 2,700 mod 4,224), so Golay and Chase-2 read 24 consecutive bits (FEC 1.9 -> 0.26 ms; the host sweep decodes identically);
  - `DATV_AFC=1` steers the LO onto the carrier with Hz-resolution retunes (`datv_tune`, `afc=` in the log, about -3.4 kHz here), and `DV_DEROT_MIN` 2,048 copies rather than de-rotates symbols with under 366 Hz of residual CFO (FFT 3.3 -> 2.6 ms);
  - the 0.54 ms key scan runs every 4th burst.
- Tried and dropped: running the JL_FFT beside the CPU (equalizing one symbol while the next transforms). It gave no gain; the FFT block appears to stall the CPU's memory access.
- What's left per 2 s: demod about 1,220 ms (FFT 2.6 + eq 2.5 ms a packet), grab 300, flywheel wait 220.
- **Run `e3a`:**
  - The equalizer reads per-packet tables of the data subcarriers' and pilots' H and FFT offsets. Before, it ran over all 192 subcarriers twice a symbol, testing for pilots and doing bin arithmetic each time. The LTF and channel part is only 0.65 ms of the 2.3 ms.
  - The bigger find: `A->say` holds the caller about 1 ms a character at 9,600 baud, so the 2-second log lines stalled the loop 235 ms in every 2 s. `ln_end` now uses `say_q` (DMA), and that stall is 2 ms.
  - With the flywheel, each loop takes a whole number of packet periods (1.344 ms). The loop went from 7 periods to about 6, which is 744 / 6 / 30 = 4.1 fps at best. The next step, 5 periods (5 fps), needs about 1.4 ms less work a packet.
- **Runs `e4a`-`e8a`:**
  - The tap is a DMA that fills the burst in real time from the moment it starts (forward-time sample t lands about t / 6 us after the kick). `DATV_STREAM=1` (default) starts it and demodulates behind it: `dv_find_stf` and `dv_sym_fft` call `DV_NEED(t)`, which waits by Timer 2 (a floor, plus 32 words to spare) until samples 0..t-1 are in. The 1.43 ms grab now overlaps the demod; what is left of it (`grab=`) is the wait for the STF window's first ~960 words, also counted in `stf`.
  - Writing the LCD during the tap ruins the tap: kicking the strip's DMA beside the tap (`e7a`) dropped CRC to 81% of found packets and fps to 2.1. `dv_need` now kicks the strip as soon as the tap says done, so the strip still draws beside the demod (`draw=0`). Run `z1a` (below) showed the cause is the SPI traffic itself, not two DMAs at once.
  - The `fps` field counts CRC-clean strips / 30, so a grab of an already-seen strip also counts. The todo wait threshold (6 packets) stays: lowering it would raise `fps` without refreshing the picture any faster.
  - A flywheel loop of L packet periods gives about 4.0 fps at L = 6, 4.8 at L = 5 and 6.1 at L = 4 (a host model of the todo mask). `e8a` is busy about 5.15 ms a burst, just short of the 5.3 ms that 4 periods allow, so per-burst jitter keeps it at 5.
- **Run `e9a`:** `DV_DEC2=1` (default in `datv.c`) mixes each symbol down 1.5 MHz, half-band filters it ([-1 0 9 16 9 0 -1] / 32), keeps every second sample and mixes it up fs/2, all as `w[m] = (16 x[2m] + j (9 (x[2m-1] - x[2m+1]) + x[2m-3] - x[2m+3])) / 4`. A 256-point FFT then puts subcarrier sc in the same bin 128 + sc as before. The JL_FFT takes 42 us instead of about 126. The host sweep decodes the same as the 512-point path (42/42 at noise 40, 21 vs 20 of 41 at 50); a plain [1 2 1] filter lost about 1 dB there, from the simulated -3 dB I/Q image folding in. The loop is now 4 packet periods (5.4 ms), 6.1 fps, 98.6% of found packets clean. Note the per-2-s columns now cover 369 bursts, not about 250.
- **Run `v1a` (live, Jeff watching, 2026-12-14 21:00-21:07Z):** the e9a build with `DATV_ARM=1`; Jeff's UP at 20:59:47Z. The Pluto sent The Wacky Wabbit (6 fps source, 3 sends of 120 s, `--gain 0 --amp 0.9`) and kept up on all three. The Mini held 6.1 fps with all 30 strips whenever it had signal (23 of 33 two-second windows at 6.1, the rest the IDs between sends and Jeff out of range).
  - SITE-SPECIFIC: the Pluto's own short antenna sends 2.4 GHz far better than the 2 m / 70 cm HT antenna that had been on it. With it, frames kept updating out to about 17 ft from the Pluto.
  - Jeff: "the image is very heavily interleaved so there's some significant tearing". Why: the Pluto sends a new picture every 40 ms (30 strips), while at 6 fps the Mini takes a strip every 5.4 ms, so the 30 strips on screen come from about 4 different pictures. The packet already carries `frame_id` (`pkt[3]`).
  - **Proposed fix (not started):** the Pluto holds each picture for N sends (N = 5 gives 5 pictures/s, about what the Mini takes in at 4 periods a loop), and the Mini keeps the strips of the picture being filled (30 x 256 B = 7.7 KB, as `DATV_DUMP` does) and draws them only once all 30 strips of one `frame_id` are in. Strips of a newer `frame_id` start a new set. Clean frames, at a picture rate the link can carry. RAM: 7.7 KB of the ~4 KB spare, so the 16,384-word acquisition cap shrinks by about 1 K words.
- **Run `z1a` (`DATV_SPITEST=1`, 21:08-21:10Z, card, gain 0, amp 0.9):** bursts take turns with the LCD idle, a strip (1,024 bytes at 12 MHz) by SPI1 DMA, and the same bytes by the CPU through `SPI1_BUF`, all during the tap:

  | Mode during the tap | bursts | STF found | CRC clean | mean STF metric | tap length |
  |---|---|---|---|---|---|
  | 0: LCD idle | 420 | 420 (100%) | 416 | 0.95 | 1,429 us |
  | 1: SPI1 DMA | 419 | 88 (21%) | 0 | 0.33 | 1,429 us |
  | 2: CPU, no DMA | 419 | 76 (18%) | 0 | 0.35 | 1,429 us |

  The CPU-driven writes ruin the tap as badly as the DMA, and the tap's length never changes, so nothing stalls or drops on the bus. **The panel's SPI traffic couples into the 2.4 GHz receive path** and swamps the signal: the STF metric falls from 0.95 to about 0.33, and no packet decodes. Rule for every 13 cm module: never touch the LCD while the tap runs. The analog FSTV module already keeps its LCD idle during `b13_grab`. Next questions, not tested: does a slower SPI clock (`DATV_LCD_BAUD`) or only the panel's chip select do it, and does the backlight's PWM matter?
- `DATV_ARM=1` arms the receiver with the shared helper (docs/armed-tests.md): DATV / ARMED / PRESS UP / OR DTMF 1, and the go starts it.
- `DATV_PROF=1` also says `ltf=` (the LTF and channel part of `eq`), `poll=` (`A->poll` and key scans) and `say=` (the last window's lines and status), in ms per 2 s.

#### Bench test sequence (zero Pluto TX change — same `pluto_bench.py datv --amp 0.9 --gain 0`)

1. **Test 10b.1 — Default fast + Chase-2 build (compare directly against `run d3a`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
     --level 6 --opt 2 -o datv_fast.m5u
   ```
   - **Check new `datv` log fields:** `fps` (tenths), `stf`, `crc`, `cov` (target `30/30`), `gbad`, `ch` (Chase-2 rescues), `fw`/`fb` (flywheel hits/misses), `hb=lo/mid/hi`, `wait`/`grab`/`dsp`/`draw` (ms per 2 s).
   - **Targets at gain 0, amp 0.9:** `dsp` down from `~15 ms/burst` to **`~3–4 ms/burst`**, CRC pass rate **`>90%`** (up from `~67%`), `cov = 30/30` every 2 s window, and **`~5–7+ fps`** (up from `1.1 fps`), with `draw ≈ 0 ms`.

2. **Test 10b.2 — Soft-FEC & range A/B (`gain -5 / -10 / -15`):**
   - Compare `datv_fast.m5u` (`DV_CHASE=1`) against `-D DV_CHASE=0` (`datv_hard.m5u`) at `gain -5` and `gain -10` (amp `0.9`) to measure real on-air Chase-2 dB gain (`ch=` vs `gbad=` and `crc/stf`).
   - Check `hb=lo/mid/hi`: if `hi` is >3 dB below `lo`/`mid`, shifting `DV_IF_HZ` slightly lower (e.g., `1.25 MHz`) in a follow-up will recover additional edge-subcarrier SNR.

3. **Test 10b.3 — Picture dump & live cartoon verification (`-D DATV_DUMP=1`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
     --level 6 --opt 2 -D DATV_DUMP=1 -D DATV_DUMP_FRESH_S=4 -o datv_fast_dump.m5u
   ```
   - Verify `fstv_lines.py` produces a complete 30/30-strip `PREFIX-datv.png` with zero missing strips, and test `--video` playback to compare smooth digital motion against 9–11 fps analog color.

---

### 10c. Tear-Free `frame_id` Staging + `L = 3` (`8.3 fps`) Demod Trim (`dev/mini-vid-ofdm-8fps`)

*2026-12-14. Builds directly on PR #516 (`6.1 fps`, `4.78 ms/pkt` busy vs `4.032 ms` for `L = 3`) and PR #517 (`run z1a` rule: never touch LCD SPI while `B13_TAP` runs). Fixes the live `v1a` cartoon tearing while trimming `~1 ms/pkt` from the Mini demodulator.*

#### What changed
1. **Mini demod hot-path trims (`mod/datv_core.h`, `mod/datv.c`) — targeting `L = 3` (`8.3 fps`):**
   - **Adaptive Chase-2 (`DATV_CHASE_ADAPT=1`, default `1`):** After 8 consecutive clean high-SNR packets (`gbad == 0`, `ch == 0`, `m >= 75`), sets `cfo_hint.skip_rel = 1` to skip the `4,224` scattered `dv_crel[k]` byte writes (`~0.5 ms/pkt`). Auto-clears immediately on any CRC miss, `gbad > 0`, or `m < 72` so weak/range links still get full `+2.5 dB` Chase-2 rescue.
   - **4× unrolled register-rotating `DV_DEC2` half-band loop:** Eliminates all 6 register moves per output sample (`19,968` moves/packet) in `dv_sym_fft()`, 100% bit-exact.
   - **Fused `dv_ltf_corr()` + precomputed offsets + packed `H` + 3-mul Gauss CPE:** Caches shifted/de-signed LTF bins on the `hint->kc` fast path (no second FFT read), precomputes `dv_data_off`/`dv_pil_off` once in `dv_init_tables()`, packs `(hr, hi)` into 1 `uint32_t` load per subcarrier, and uses bit-exact 3-multiply Gauss CPE rotation (`2,112` fewer multiplies/packet).
2. **PR #517-safe tear-free `frame_id` staging (`DATV_FRAME_BUF=1`, default `1`):**
   - Buffers incoming DXT1 strips in `frame_dx[30][256]` (`7.7 KB`, shared with `DATV_DUMP=1` at zero extra RAM).
   - Waits for `B13_TAP <= 0xFFFFu` (tap 100% idle, obeying `run z1a`) before calling `draw_frame_atomic()`, which ping-pongs `strip_px`/`strip_px2` (`+1 KB`) to overlap CPU DXT1 decode with SPI1 DMA top-to-bottom (`0..29`) and finishes `lcd_async_finish()` before the next tap starts.
   - Flushes on `30/30` strips of one `frame_id`, or on `frame_id` rollover when `>= DATV_FRAME_MIN` (`24`) strips arrived; automatically falls back to accumulating across `frame_id`s if Pluto is running legacy `--hold 0`. Logs `frm=` (complete frames drawn per 2 s).
3. **Pluto TX `--hold N` (`tools/pluto_datv.py`, `tools/pluto_bench.py`):**
   - `pluto_bench.py datv --video CLIP.npz --hold 5` (or `--hold 4` once `L = 3` holds) keeps each source picture and its 8-bit `frame_id` constant for `N` consecutive `40.32 ms` passes (`N = 5` → `5.0 fps`, `N = 4` → `6.2 fps`), caching the modulated pass across all `N` repeats. Default `--hold 0` preserves existing behavior.

#### Bench test sequence

1. **Test 10c.1 — Raw demod speed check (`-D DATV_FRAME_BUF=0 -D DATV_PROF=1`, compare directly to `e9a`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
     --level 6 --opt 2 -D DATV_FRAME_BUF=0 -D DATV_PROF=1 -o datv_l3_prof.m5u
   ```
   - Same card TX (`pluto_bench.py datv --hz 2410000000 --seconds 30 --gain 0 --amp 0.9`).
   - **Check:** `datv prof` `fft=` / `eq=` / `ltf=` vs `e9a` (`1.9 / 2.2 / 0.65 ms/pkt`) and whether `fps` steps from `61` (`L = 4`) to **`81–83`** (`L = 3`, `~8.3 fps`) with `fb=0` and `>98%` CRC.

2. **Test 10c.2 — Tear-free live video (`DATV_FRAME_BUF=1` default + Pluto `--hold 5` / `--hold 4`):**
   ```bash
   python3 radios/uv5rmini/tools/mini_mod.py build radios/uv5rmini/mod/datv.c \
     --level 6 --opt 2 -D DATV_ARM=1 -o datv_clean.m5u
   python3 tools/pluto_bench.py datv --hz 2410000000 --video cartoon_color.npz \
     --hold 5 --seconds 120 --gain 0 --amp 0.9
   ```
   - **Check:** `datv` reports `frm=9..10` per 2 s (`5.0` tear-free fps at `--hold 5`; try `--hold 4` for `6.2` tear-free fps if `L = 3` locks!), zero visual tearing on motion, and `crc/stf > 98%` confirming zero SPI-to-tap coupling (`run z1a`).


#### Results on the Mini (2026-12-14, card, gain 0, amp 0.9, `-D DATV_PROF=1`)

| Run | Build | fps (strips / 30) | per 2 s: wait / grab / dsp (ms) | bursts / 2 s |
|---|---|---|---|---|
| `e9a` | `main` after #516 | 6.1 | 204 / 70 / 1,683 | 369 |
| `h1a` | this branch, `DATV_FRAME_BUF=0` | 6.1 | 489 / 70 / 1,401 | 367 |
| `h3a` | + STF search that waits for its samples as it goes and stops at a strong plateau | 6.5-6.6 | 430 / 50 / 1,475 | 399 |
| `h6a` | + cable poll inside the tap's first wait, lead 2 ticks | 6.6 | 410 / 51 / 1,493 | 399 |
| `h7a` | + key scan in the flywheel's idle wait before the kick (deferred when under 32 ticks are left) | **7.9** | 130 / 61 / 1,775 | 476 |
| `h2a` | `DATV_FRAME_BUF=1` (default), still card, `--hold 0` | 5.2-5.3 (`frm=10-11`: 5.0-5.5 whole frames a second) | 437 / 60 / 1,177, draw 274-301 | 320 |
| `s1c` | + `DATV_FRAME_SPREAD` (default): the finished frame is drawn a strip at a time in the gaps between taps | 6.1 (`frm=12-13`: 6.0-6.5 whole frames a second, `shw=360` strips) | 470 / 47 / 1,375, draw 60 | 367 |
| `s2a` | + one strip a burst, the sweep goes on from where it is (a new frame no longer restarts it at the top) | 7.8 (`frm=14`: **7.0 whole frames a second**, `shw=420`) | 155 / 60 / 1,740, draw 12 | 470 |

- The trims cut demod from 4.56 to about 3.8 ms a burst, but 3 periods (4.03 ms, less the 2-tick lead) still needs about 0.15 ms more on average, plus room for jitter. The loop now mixes 3 and 4 periods. **`h7a` locks 3 periods** (8.3 fps ceiling): the key scan (every 4th burst) was what pushed bursts over; it now runs in the wait the flywheel spends anyway before kicking the tap, so it costs no loop time and never overlaps the tap. CRC 98.5% of found packets, found 96% of bursts.
- **`A->keys()` during the tap ruins it**, like the panel's SPI (run `z1a`): with the key scan moved into the tap's first wait (`h4a`), CRC fell to 82% of found packets, about the share of bursts that scanned (1 in 4). The cable poll (`A->poll`) there is clean (`h6a`), so only the poll moved.
- The frame buffer's atomic draw costs about 27 ms a frame (30 strips), so about 150 ms of every second at 5.5 frames a second.
- **`DATV_FRAME_SPREAD`** (on by default with the frame buffer, the stream and LCD DMA) takes that block away. A finished frame is copied to a second 7.7 KB buffer (`show_dx`), and `dv_tap_done` sends it to the panel one strip per SPI1 DMA, from `dv_need` once each tap is done. Before the next tap starts, it waits for any strip still going out (`draw`: about 0.17 ms a strip), so there's still never panel traffic during a tap. Card: 7.0 whole frames a second (`s2a`; `h2a` 5.0-5.5), CRC 98% of found packets, the loop locked at 3 periods again. The first cut (`s1c`, 6.0-6.5) kicked as many strips as the burst's demod left room for and restarted the sweep at each new frame: the late kicks held the next tap (`draw` 60 ms per 2 s) and the loop slid to 4 periods, which scatters the strips a frame still needs (`wait` 470 ms per 2 s). One strip a burst is out long before the next tap, and 30 bursts draw a frame at about the rate whole frames come in; a frame that comes in mid-sweep shows from the sweep's place down, like a panel without vsync.
- `--hold` is on this branch's Pluto side only: the bench runner sends from `main`, so the live tear-free test (10c.2) runs after this merges. Until then, `main`'s Pluto already stamps a clip frame's index as its `frame_id`, so a 6 fps clip holds each id for about 4 passes (161 ms) without `--hold`.
- **Analog FSTV (`fstv.c`):** its log lines now go by `say_q` too (lines up to 206 characters; longer ones and older images still use `say`). Color card at 120 MHz: 10.0 fps (`k1a`, `main`) -> 10.5-11.0 fps (`k2a`). Decoding while the tap fills does not fit analog: its direct sync takes each line's sync phasor across the whole burst before any line is placed. Its LCD DMA already runs only between grabs.
