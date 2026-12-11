# UV-5R Mini: AC695N FM receiver I/Q and envelope test plan

*2026-12-10. Paper only: proposed follow-up bench trials to [uv5rmini-fm-receiver.md](uv5rmini-fm-receiver.md) (PR #464), based on `mod/fmprobe.c`, the `mini-fmtap-a` / `mini-fmbits-*` / `mini-fmadc-*` bench logs (`claude/bench-jobs`), and inspection of JieLi's `fw-AC63_BT_SDK` `cpu.a` (`br23`) FM bitcode (`fm_init.c.o`, `fm_digital_set.c.o`, `fm_rf.c.o`, `fm_emitter.c.o`).*

## Context from `cpu.a` (`br23`) and prior runs

Two findings from JieLi's `cpu.a` bitcode reframe what failed in PR #464:

1. **`HF_CON0`, `LF_CON`, and `FMRX_CON5` reading 0 are legacy dead paths, not proof that no tap exists.** In `fm_digital_set.c.o`, `fmrx_state_debug()`, `if_agc()`, and `fm_set_cs_coeff()` target an older JieLi FM block (`HF_CON0`, 64-word `HF_CRAM`/`HF_CRAM2`, `HF_DRAM`). On BR23, `fm_init.c.o:fm_hw_init()` drives **`HF_CON1`** (`0x1F1714`) and 16-word `HF_CRAM` instead.
2. **`ADC_CON[3:2]` is the digital IF / sample-rate selector, not packed I/Q.** In `fm_rf.c.o:fm_set_freq(freq, fs, pll_mode)`:
   - `fs = 1`: `CLK_CON1[23:22] = 0b01`, `ADC_CON[3:2] = 0b01` -> IF = 2143 kHz (601.6 kS/s)
   - `fs = 2`: `CLK_CON1[23:22] = 0b01`, `ADC_CON[3:2] = 0b11` -> IF = 1875 kHz
   - `fs = 0`: `CLK_CON1[23:22] = 0b00`, `ADC_CON[3:2] = 0b10` -> IF = 1500 kHz
   - `ADC_CON[3:2] = 0b00` (`adc.2` cleared in `mini-fmadc-b`): ~752 kS/s (5/4x rate)

   Setting `ADC_CON` bit 3 in `mini-fmadc-b` (`0b01 -> 0b11`) shifted the digital IF down by 268 kHz while the LO remained tuned for 2143 kHz, pushing the test carrier off-channel into noise. Likewise, `fm_emitter.c.o:fmtx_init()` clears `FM_CON` bit 14 (`0x4000`), confirming bit 14 is RX/TX mode select (which is why clearing `con.14` in `mini-fmbits-b` shut down `HF_CON1`).

## Proposed trials

All trials are receive-only RAM modules (`mod/fmprobe.c`, e.g., `FP_MODE 17` and `FP_MODE 18`) against a Pluto carrier on the bench's standing 2 m channel (`145.750 MHz`, tuner offset `+-10 kHz` so an I/Q or low-IF stream shows a spectral line at `+-10 kHz` whose sign flips across sides, while a discriminator shifts DC mean by `~+-3370` counts).

### Trial 1: `FM_HF_CON1` (`0x1F1714`) hold-mask and bit/field sweep

`HF_CON1` is the active BR23 DMA/DSP control register and was never bit-swept (`FP_MODE 11` swept dead `HF_CON0`; `FP_MODE 12` swept `{CON, ADC_CON1, FMRX_CON4, FMRX_CON5}`; `FP_MODE 14` only cleared `HF_CON1` bit 0 briefly). We already observed bit 8 (`0x100`) assert in silicon (`0x00000101` on `con.3` in `mini-fmbits-a`), and `fm_hw_init` writes `0x0001` then `0x2000`.

- **Procedure:**
  1. Run `fp_holds` on `FM_HF_CON1` in three states: running, with `HF_CON1[0] = 0`, and with `ADC_CON[0] = 0` (to catch write-protected configuration bits).
  2. Toggle every writable bit (excluding bits 0, 5, 6, 7) individually, and sweep every adjacent 2-bit field among writable bits.
  3. After each write, re-canary the 4096-word `tap[]` buffer, wait 20 ms, and log `FM_HF_CON1`, `sw200ms`, `fp_extent()`, `pw`, `fp_stats`, and dump a raw half whenever `extent != 1024`, `sw200ms` changes by >10%, or `mean`/`sd`/`r1` diverge from baseline.
- **Pass / signal criteria:**
  - `fp_extent()` grows from `1024` to `2048` words (matching `fmrx_state_debug`'s `2 x 1024` buffer) or `sw200ms` doubles;
  - Raw dump analyzed as s32 real, interleaved s32 I/Q, and packed s16 `(hi16, lo16)` I/Q shows a carrier tone at `+-10 kHz` that flips side when the tuner moves from `-10 kHz` to `+10 kHz`.

### Trial 2: Exhaustive `FMRX_CON4` (`0x1F172C`) combinations

`FMRX_CON4` is the only register JieLi's `cpu.a` never writes that actually holds bits in BR23 silicon (`fp holds rx4 -> 0x00000013`: bits 0, 1, and 4). `mini-fmbits-c` only tested single-bit values (`0x01`, `0x02`, `0x10`). A `0b10011` layout (a 1-bit field at bit 4 plus a 2-bit field at `[1:0]`, with bits `[3:2]` unimplemented) matches a classic enable + 2-bit mux-select register where single-bit writes are no-ops.

- **Procedure:**
  1. Test all 7 non-zero combinations: `0x01, 0x02, 0x03, 0x10, 0x11, 0x12, 0x13`.
  2. Run the set twice: once while the receiver is running, and once written **before** `FM_CON |= 9` / `HF_CON1 |= 0x2001` (in case it is latched on enable/reset).
  3. For each value, check `fp_extent()`, `sw200ms`, `fp_stats`, and re-run `fp_holds` on `HF_CON0`, `FMRX_CON5`, `LF_CON`, and read `HF_DRAM` (in case `FMRX_CON4` unlocks a debug register).
- **Pass / signal criteria:** Any change in DMA extent/rate/word format, or previously zero-read registers becoming writable/readable.

### Trial 3: Remaining unprobed register corners (`0x1F1700–0x1F17FC`)

Close out every remaining register gap in the `JL_FM` block in the same module run as Trials 1–2:

- **`FM_CON[2:1] = 0b11` and hold-masks:** In `mini-fmbits-b`, setting `CON` bit 1 or bit 2 individually zeroed all 512 DMA words (`mean=0, sd=0, pw=-96`) while DMA kept running at 234 halves/200 ms (either a digital core reset or a source mux selecting unconnected inputs). Test `CON[2:1] = 0b11`, and record `fp_holds` for `FM_CON`, `FM_ADC_CON1`, `FM_HF_CRAM2`, and `FM_LF_RES` (both running and with `ADC_CON[0] = 0`).
- **`FM_ADC_CON1` (`0x1F170C`) extremes:** `fm_hw_init` writes `0x8007F9FE` = bit 31 (CRAM write gate) + two identical 10-bit fields `(0x1FE << 10) | 0x1FE` (likely I/Q DC-cancel, limiter, or AGC limits). Single-bit toggles in `mini-fmbits-c` barely perturb a 10-bit parameter on a strong carrier; test `0x00000000`, `0x80000000`, and `0xFFFFFFFF` (written both running and with `ADC_CON[0] = 0`).
- **`FM_HF_CRAM2` (`0x1F171C`):** With `ADC_CON1` bit 31 set and `ADC_CON[0] = 0`, write 16 words (all zeros, then `noise_coeff` from `fm_init.c.o`) to `HF_CRAM2` and check whether `pw`, `nz`, or the DMA output changes (testing whether a second Q-branch or noise-estimator FIR lives at `HF_CRAM2`).
- **Unlisted SFR tail (`0x1F1758–0x1F17FC`):** Read and run `fp_holds` on every word past `TX_BASE_ADR` (`0x1F1754`) inside the `0x1F1700` page to catch any undocumented debug or DMA-mux register omitted from `br23.h` (relying on the watchdog if any offset faults).

### Trial 4: Unused slots of the `WLA_CON25[23:21]` analog FM test mux

In JieLi's `adc_api.c`, `WLA_CON25` bit 19 enables an 8-way analog FM test mux (`bits 23:21`) onto SARADC channel 15. `fm_ldo_trim` only reads 4 of the 8 slots.

- **Procedure:** With `WLA_CON25` bit 19 set, read raw `ADC_RES` bursts (ignoring the broken `adc_vbg` calibration) across all 8 mux indices `0..7` with a strong Pluto CW carrier on vs. off, and with AM modulation on.
- **Pass / signal criteria:** Any unused slot whose mean or AC variance tracks carrier presence or AM modulation. (Even if found, SARADC bandwidth/resolution limits this to narrowband/envelope use rather than wideband I/Q.)

### Trial 5: Envelope and polar reconstruction fallback (if silicon has no raw I/Q tap)

If Trials 1–3 find no DMA mux ahead of the hardware CORDIC discriminator, the BR23 FM block is almost certainly hard-wired `ADC -> DDC -> 64-tap FIR -> discriminator -> DMA`. Even then, the receiver already exposes a fast envelope path:

- `ADC_CON[31:24]` (`pw`) updates freely every 40–65 us (15–25 kS/s) at ~1 dB/step.
- In `mini-fmadc-a`, clearing `ADC_CON` bit 4 dropped `ADC_CON` from `0xDBC04477` to `0xA0A00007`: **`ADC_CON[15:5]` is also a live output of the estimator** (`[15:8]` moved `0x3E..0x44` between noise and signal, with `[6:5]` cycling `0..3`).

#### Trial 5a: Characterize `ADC_CON[15:5]` and AM demodulation without I/Q
- **Procedure:** Load the `n5` filter, tune `145.750 MHz`, and drive a Pluto AM signal (1 kHz tone at 50% and 80% modulation depth, plus a stepped CW level ladder from Pluto gain `-60` to `-20`). Sample full 32-bit `ADC_CON` at ~16–20 kS/s for 1–2 s into RAM (`tap[]`), then dump and inspect:
  1. Transfer curve of `ADC_CON[31:24]`, `[23:16]`, `[15:8]`, and `[7:5]` vs. carrier level;
  2. 1 kHz tone SNR and THD in decimated audio (`300–3400 Hz`) from `[31:24]` alone and from `[15:5]`.
- **Pass / signal criteria:** Clean 1 kHz tone recovery (>15–20 dB tone/noise) from `ADC_CON` envelope reads.

#### Trial 5b: Polar-to-I/Q reconstruction
- **Procedure:** Simultaneously capture `ADC_CON` envelope samples $A(t)$ (interleaved with or timestamped against `HF_CON1` half-buffer switches) and the 601.6 kS/s discriminator stream $\omega(t)$ on Pluto AM, CW, and single-sideband (two-tone / USB) test signals. Reconstruct complex baseband on the host as $z(t) = A(t)\,e^{j\int \omega(t)\,dt}$ (after removing carrier DC offset from $\omega(t)$) and compare against a Pluto reference capture.
- **Expected limits:** Expected to work cleanly for AM, CW, and near-constant-envelope modes; suppressed-carrier SSB is the stress test because envelope nulls cause phase-unwrapping discontinuities and the 15–25 kS/s envelope update rate caps complex bandwidth to ~7–10 kHz.

## Recommended execution order

1. **Run 1 (`FP_MODE 17`, ~30 s):** Trials 1, 2, and 3 together (all pure register probes on a Pluto CW carrier at `145.750 MHz`, tuner at `-10 kHz`). This decisively answers whether any raw I/Q or pre-discriminator DMA tap exists in BR23 silicon.
2. **Run 2 (`FP_MODE 18`, ~30 s):** If Run 1 finds no I/Q tap, run Trial 5a (full 32-bit `ADC_CON` capture on Pluto CW ladder + AM 1 kHz tone) and Trial 4 (`WLA_CON25[23:21]` 8-slot sweep).
3. **Run 3 (host-side + synchronized capture):** If Trial 5a shows clean envelope tracking, run Trial 5b to test polar reconstruction on AM, CW, and SSB.
