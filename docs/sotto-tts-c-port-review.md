# Review of SottoTTS Integer C Port (`sotto@196b538`, `blowfang@f6159b1`)

*2026-12-25. Post-merge audit of `sotto/c/tts/stts_net.{c,h}`, `sotto/c/fixed/sotto_fx_dec.c`
(`sotto_dec_synth_raw`), and `blowfang/radios/uv21/sotto/uv21_tts.c` + `uv21_sotto.c`,
benchmarked on `sotto`'s Cortex-M0 emulator (`c/fixed/cm0/run.py`, KD32F328 @ 96 MHz, WS=2)
and scored against K6/UV-21's `FX_FAST_SYNTH` decoder.*

---

## What Is Already Solid

All of the early Phase 3 structural risks are cleanly handled in `sotto@196b538` and `blowfang@f6159b1`:

- **Unaligned STTS reads:** `rd16`/`rdu16`/`rd32` read bytewise everywhere, avoiding ARMv6-M HardFaults on `pos_w`, `head_w`, and the CRC-32 trailer (all at `offset % 4 == 2` after 2-byte `dur_b`).
- **Zero-float scale unpacking:** `f32`/`fmul`/`mkmul` unpack IEEE-754 `<f` scales purely in integer arithmetic (no soft-float libcalls).
- **Parameterized header & streaming stack:** Supports both `micro.stts` and `sweet.stts`, iterative non-recursive `pump()` (740 B stack peak on Cortex-M0), `stts_init_parts()` for SPI-resident part A, and clean `sotto_dec_synth_raw()` entry point in `sotto_fx_dec.c`.
- **UV-21 integration:** Bit-exact host vs. emulated board parity, pool cleanup in `uv21_tts_end()` (PR #625), and clean abort restoration in `uv21_say()`.

---

## Findings & Concrete Recommendations

### 1. [P0] `stages_flush()` causes a 3×–4× CPU spike mid-DMA (guaranteed M0 underrun on Sweet)

In `sotto/c/tts/stts_net.c` (`stts_frame()` → `stages_flush()`), when `s->ti >= s->n` at the end of an utterance, `stages_flush()` sets `done = 1` on every `frm` stage and drains **all** `n_frm * (kern / 2)` remaining frames (`4` for Micro, `6` for Sweet) inside a **single** `stts_frame()` call while audio DMA is actively running.

Measured on `sotto/c/fixed/cm0/run.py` (KD32F328 @ 96 MHz, WS=2, `"four four zero point eight five megahertz."`, 49 tokens → 155/157 frames, `-O2`, neural network alone before `sotto_dec_synth_raw`):

| Voice | `stts_init` | `stts_start` | Frame 0 (prefill) | Steady median / max | **Flush frame (idx 151)** | Stack |
|---|---:|---:|---:|---:|---:|---:|
| `micro.stts` (7,974 B) | 20.0 ms | 107.0 ms | 22.43 MHz | 12.57 / 13.41 MHz | **35.45 MHz** (2.8×) | 740 B |
| `sweet.stts` (17,326 B) | 36.1 ms | 216.9 ms | 62.52 MHz | 24.30 / 25.67 MHz | **94.80 MHz** (3.9×) | 740 B |

- Even on UV-21 (120 MHz Cortex-M4), this flush spike is why worst-frame load hits 35% (80% no-prefetch) despite low steady-state cost.
- On UV-K6 (96 MHz Cortex-M0), `sweet.stts` hits **94.8 MHz** on frame 151 *before* adding Sotto `FX_FAST_SYNTH` (~37 MHz worst → ~132 MHz, guaranteed DMA underrun), and `micro.stts` hits `35.5 + 37 = 72.5 MHz`.

**Fix (lazy 1-frame-per-call flush):**
In `stts_frame()` / `pump()` when `s->sink == 1`, stop `pump()` as soon as `s->qn > 0`, and advance `st[i].done = 1` lazily only when `i == 0` (at `ti >= n`) or `st[i - 1].done && st[i - 1].out == st[i - 1].in`.
- Keeps **every** flush frame at normal 1× cost (`~13 MHz` Micro / `~25 MHz` Sweet before item #2 below).
- Also allows shrinking `STTS_QLEN` from `8`/`16` down to **`1`**, saving **392–840 B** of RAM in `stts_t`!
- Produces bit-identical output frames in the exact same order.

---

### 2. [P0 for UV-K6 Cortex-M0] 57% of `stts_frame()` cycles are 64-bit software divides & multiplies

Per-function Cortex-M0 profile (`stts_frame + stts_params`, KD32F328 @ 96 MHz, WS=2):

| Function | Micro MHz (% of 12.54) | Sweet MHz (% of 24.22) | Root cause in `stts_net.c` |
|---|---:|---:|---|
| `pump` (actual conv/matvec) | 4.04 (32.2%) | 8.91 (36.8%) | `block_row` inner loops |
| `__aeabi_uidivmod` + `udivmod64` + `__clzsi2` + `__aeabi_uldivmod` | **5.20 (41.5%)** | **10.23 (42.2%)** | `HardSwish` `rdiv(u*tt, 6<<32)`, `RMSNorm` 64-bit divides, `stts_frame` `aq` & `iln_qi(D)/3` |
| `__aeabi_lmul` + `__aeabi_lasr` + `__aeabi_llsl` | **1.93 (15.4%)** | **3.47 (14.3%)** | `mulr(int64_t, m)` + `iln_qi()` 24× 64-bit squaring |
| `sink_row` + `stts_frame` | 1.02 (8.2%) | 1.24 (5.1%) | `head` matvec + loop overhead |

Four targeted M0 cleanups (keeping `-Os` `stts_net.o` at ~5.9 KB and bit-identical or ±1 LSB parity):

1. **HardSwish constant `/ 6` without 64-bit divide (`block_row`, biggest single win):**
   `rdiv(u * tt, (int64_t)6 << (2 * QI - 8))` runs **48× per frame (Micro) / 96× per frame (Sweet)** through `udivmod64` to divide by a compile-time constant `6 * 2^32`.
   Replace with multiplication by reciprocal of 6 (`1/6 ≈ 0x2AAAAAAB / 2^32`, or in Q8/Q12: `u_q12 = rsh(u, QI - 12)`, `t_q12 = clamp(u_q12 + 3*4096, 0, 6*4096)` → `|u_q12 * t_q12|` fits easily in 32 bits for Micro/Sweet or splits cleanly into two 32-bit `MULS` × `21845` (`≈ 65536/3`) with **zero divides**).
2. **Cache `iln_qi(D) / 3` and `inv_2D` once per token (`stts_frame`):**
   Currently `stts_frame()` calls `iln_qi((uint32_t)D)` (24 iterations of 64-bit squaring) + `rdiv(..., 3)` + a 64-bit divide for `aq` on **every single frame**, even though `D` is constant across all `D` frames of token `ti` (and `2*D <= 192`, so `((uint32_t)(2*p + 1) << 20)` fits in 32-bit `uint32_t` for `p < 1024`, or a 32-entry ROM table for `D = 1..32` removes both `iln_qi` and the divide completely).
3. **32-bit `FX_HI`/`FX_LO` split for `mulr()` under `FX_NARROW_MUL` (or `#ifdef __ARM_ARCH_6M__`):**
   Every `acc` in `dw`/`p1`/`p2`/`head` is `int32_t` (`|acc| <= 1.2e7 < 2^24`). Splitting `acc` into 15-bit halves (`(acc >> 15) * m` + `((acc & 0x7FFF) * m)`) eliminates `__aeabi_lmul` on Cortex-M0 while staying exact.
4. **Optional `-DSTTS_DURMAX=32` on small radios:**
   Across all 55 Round-1 + Round-2 sentences, max predicted `D` is `20` (400 ms). `STTS_DURMAX = 96` costs 384 B of `dthr[]` in `stts_t` and runs 96× `iln_qi()` inside `stts_init` (~18 ms on M0). Setting `-DSTTS_DURMAX=32` saves 256 B of state RAM and speeds up `stts_init` ~3×.

**Projected Cortex-M0 impact (with #1 + #2):**
- `micro.stts`: `12.5 MHz mean / 35.5 MHz worst` → **`~5–6 MHz mean / ~7 MHz worst`**
- `sweet.stts`: `24.2 MHz mean / 94.8 MHz worst` → **`~11–12 MHz mean / ~13 MHz worst`** — leaving >40 MHz of headroom alongside Sotto `FX_FAST_SYNTH` (~28 MHz mean / 37 MHz worst) on a 96 MHz UV-K6!

---

### 3. [P1] `FX_FAST_SYNTH` hurts `Sotto-Micro` WER (+3.2 / +3.8 pts), but NOT `Sotto-Sweet`

Both UV-21 (`radios/uv21/sotto/build.sh`) and K6 (`c/k6/Makefile`) now build with `-DFX_FAST_SYNTH`. Scoring both trained blobs through `FX_FAST_SYNTH` (without glottal dispersion, matching `sotto@main`) on all 45 Round-2 sentences:

| Voice + Synthesizer | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ |
|---|---:|---:|---:|---:|
| `micro.stts` + classic OLA | 0.104 | 0.227 | 3.16 | 3.44 |
| `micro.stts` + `FX_FFT_MP` only | 0.109 | 0.231 | — | — |
| `micro.stts` + `FX_WAVETABLE` only | 0.126 | 0.250 | — | — |
| **`micro.stts` + `FX_FAST_SYNTH`** | **0.136** (+0.032) | **0.265** (+0.038) | 3.14 | 3.42 |
| `micro.stts` (Q8-every-linear) + `FX_FAST_SYNTH` | 0.126 | 0.257 | 3.14 | 3.41 |
| `sweet.stts` + classic OLA | 0.064 | 0.104 | 3.16 | 3.43 |
| **`sweet.stts` + `FX_FAST_SYNTH`** | **0.061** (−0.003) | **0.106** (+0.002) | 3.11 | 3.39 |

- For fixed short UV-21 frequency readouts (`"440.85 MHz"`), Micro + `FX_FAST_SYNTH` still transcribes cleanly (as `test_uv21_tts.py` verified).
- For general/open-vocabulary speech on **UV-K6** (16,688 B `hal::arena`, 30 KB freed MCU flash from SPI codebook), **prefer `sweet.stts`** once items #1 and #2 land: `Sweet` has less than half Micro's WER on `FX_FAST_SYNTH` (`0.061 / 0.106`) with zero degradation from the fast synthesizer.

---

### 4. [P2] Minor items & UX polish

1. **~440 ms of dead `-60 dB` Kokoro BOS/EOS silence per utterance:**
   Kokoro's token 0 (`^`) trained `BOS` to `18–19` frames (`360–380 ms`), of which the first `12–13` frames (`~250 ms`) are `-60 dB` silence, plus `9–10` trailing `-60 dB` frames (`~190 ms`) on `EOS`. On UV-21/K6 UI readouts (`"440.85 MHz"`, `"Channel seven."`), skipping leading frames with `p.en < 0` (before the first active frame, after the streaming frame decoder so conv context stays intact) and stopping after 2 trailing silent frames in the radio player (`uv21_tts` / K6 wrapper, keeping `stts_cli` bit-exact) eliminates ~250 ms of button-to-speech lag and ~440 ms of dead air.
2. **PyTorch QAT vs. `infer_stts_np()` (`QI=20`) mismatch:**
   `tools/sotto_tts/model.py`'s `QLinear` applies Q8 fake-quantization to every linear layer's input and output during QAT, whereas `infer_stts_np()` left `p1` (pre-HardSwish), `p2` (pre-gamma), `dur`, and `pos` unrounded (`stts_net.c` faithfully mirrors `infer_stts_np()` via `QI=20`). On `micro.stts + FX_FAST_SYNTH`, rounding every linear to Q8 actually improves WER by −1.0 / −0.8 pts (`0.126 / 0.257` vs. `0.136 / 0.265`) and removes the need for `QI=20` 64-bit intermediates — worth considering if re-simplifying `stts_net.c` for Cortex-M0.
3. **Overflow hygiene in `stts_init_parts()`:**
   Line 154 checks `32 + a_len + b_len != 32 + rd32(hdr + 28)`; checking `a_len + b_len != rd32(hdr + 28)` (plus `b_len <= rd32(hdr + 28)`) avoids uint32 wrap on malformed headers.
4. **Dead symbol ID 40 (`"g"`) in `phonemes.py`:**
   `ALIASES` maps ASCII `"g"` to IPA `"ɡ"` (ID 18), so ID 40 was never trained. `sotto/tts/stts_frontend.py` already emits `"ɡ"` (ID 18) — verified in `uv21_tts_words.h` (`megahertz` uses `18`) — just keep that invariant for any future radio G2P tables.
