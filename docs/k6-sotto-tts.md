# On-radio neural TTS driving Sotto (`SottoTTS`, Path B)

*2026-12-24. Design and Phase 1 oracle ceiling for a tiny, MIT-licensed neural TTS acoustic
predictor tailored to Sotto's existing fixed-point synthesizer (`sotto/c/fixed/sotto_fx_dec.c`),
optimized first for the Baofeng UV-K6 (KD32F328 Cortex-M0, 96 MHz, 128 KB flash, 24 KB RAM,
2 MB external SPI flash).*

## Idea

SanoTTS (`Ampixa/sanoTTS`) shrinks neural TTS to 9k–26k parameters by pairing a small
ConvNeXt-1D acoustic predictor with a fixed harmonic-plus-noise minimum-phase DSP synthesizer.
Sotto's decoder already implements almost the exact same synthesizer in fixed point on the
radio—so instead of carrying a second 24 kHz synthesizer (which would need ~19 KB of extra RAM
and float FFTs), a Sotto-native tiny neural network can predict Sotto's exact native frame
parameters directly (`f0`, `en`, 3-way voicing, and `rk[20]` over 200–3700 Hz), bypassing
Sotto's 48-bit codebook, inverse DCT, and mel resampling entirely.

## Phase 1: Oracle ceiling (Kokoro `af_heart`, 45 Round-2 sentences)

Before training any model, `tools/sotto_tts/oracle_bench.py` extracted unquantized 10 ms
analysis frames from **Kokoro `af_heart`** (Apache-2.0, deterministic; top pick in
[uv380-tts.md](uv380-tts.md)) via `sotto_analyze_dump` and synthesized them directly through
the UV-K6 fixed-point path (`sotto_fx_dec.c` compiled with `-DFX_NARROW_MUL -DFX_CHECK`) at
100 fps (10 ms `synth`) vs. 50 fps (20 ms `synth_pair`).

Scored on all 45 Round-2 sentences (`MORE` in `tools/tts_compare.py`, 344 words) with the
same Parakeet TDT 0.6B v2 (`wer_pk`), Whisper base.en (`wer_wh`), DNSMOS P.835 (`ovrl`,
`sig`), and narrowband PESQ harness:

| System | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ | `pesq` ↑ |
|---|---:|---:|---:|---:|---:|
| Kokoro `af_heart` clean (8 kHz) | 0.040 | 0.047 | 3.24 | 3.53 | 4.55 |
| Sotto 2400 codec (v3.7 fx) | 0.052 | 0.075 | 2.86 | 3.21 | 2.83 |
| Sotto 1200 codec (v3.7 fx) | 0.046 | 0.105 | 2.67 | 3.03 | 2.42 |
| Oracle 100 fps (`uv=50, pf=0`) | 0.057 | 0.076 | 3.08 | 3.38 | 2.88 |
| Oracle 100 fps (`uv=100, pf=0`) | 0.057 | 0.075 | 3.08 | 3.36 | 2.92 |
| Oracle 100 fps (`uv=50, pf=1`) | 0.059 | 0.072 | 3.01 | 3.32 | 3.04 |
| Oracle 50 fps (K6 `synth_pair`) | 0.051 | 0.072 | 2.98 | 3.29 | 2.70 |
| Oracle 50 fps (`uv=50, pf=0`) | 0.051 | 0.067 | 2.99 | 3.31 | 2.72 |
| **Oracle 50 fps (`avg-pair, pf=0`)** | **0.048** | **0.065** | **2.99** | **3.30** | **2.68** |
| Oracle 50 fps (`uv=50, pf=1`) | 0.051 | 0.074 | 2.96 | 3.28 | 2.86 |

### Phase 1 takeaways

1. **50 fps (`synth_pair`) beats 100 fps on WER while halving neural CPU:** Averaging `rk[20]`
   and `en` over matched-voicing 20 ms pairs (`avg-pair`) hits **0.048 Parakeet WER / 0.065
   Whisper WER / 2.99 DNSMOS**—within 0.008 of clean 8 kHz Kokoro on Parakeet, 4.0 points
   better than Sotto 1200 on Whisper, and **+0.32 DNSMOS** above Sotto 1200. It also halves
   frame-network compute on the K6 Cortex-M0 and doubles the temporal receptive field per
   `kern=5` ConvNeXt-1D block.
2. **Leave `postfilter_rk()` off:** Unquantized envelopes don't suffer VQ smoothing; enabling
   the postfilter slightly hurt Whisper WER (0.067 → 0.074) and DNSMOS (2.99 → 2.96).
3. **50 Hz unvoiced harmonics (`uv=50`)** edged out 100 Hz on Whisper WER (0.067 vs. 0.072) and
   DNSMOS (2.99 vs. 2.98).

## Target K6 model tiers (`50 fps`, 64-symbol English vocab)

Compact 6-bit English phoneme set (`tools/sotto_tts/phonemes.py`, `vocab = 64`), `kern = 5`,
`mult = 1`, `RMSNorm` (reusing `fx_log2`/`fx_exp2` from `sotto/c/fixed/fx_math.c`), `HardSwish`
(4 integer ops, no `libm`), 28 head outputs per 20 ms pair (`log_f0`, `en_db`, `v_even[3]`,
`v_odd[3]`, `rk[20]`):

| Tier | `d` / `e` | Blocks (`tok`/`frm`) | Params | Int8 Flash | Fixed + 64-ph RAM | 50 fps MACs/s | Est. K6 M0 MHz |
|---|---:|---:|---:|---:|---:|---:|---:|
| `Sotto-Micro` | 24 / 12 | 2 / 2 | 7,469 | ~7.8 KB | ~2.8 KB | 0.16M | ~2.0–2.5 MHz |
| **`Sotto-Sweet`** | **32 / 12** | **3 / 3** | **16,477** | **~16.8 KB** | **~4.0 KB** | **0.38M** | **~4.5–5.5 MHz** |
| `Sotto-Rich` (UV-380) | 40 / 16 | 3 / 3 | 24,530 | ~25.0 KB | ~5.0 KB | 0.56M | ~7–8 MHz |

`Sotto-Sweet` (~16.8 KB int8 weights + ~2.5 KB Thumb code) fits inside the 30 KB of K6 MCU
flash freed by [k6-spi-codebook.md](k6-spi-codebook.md), uses ~4 KB of the shared 11.8 KB
`hal::arena` ([36-share-one-ram-block-between-the-voice-path.md](k6-insights/36-share-one-ram-block-between-the-voice-path.md)),
and leaves ~30+ MHz headroom alongside Sotto's decoder. The on-radio G2P exception lexicon
(~15–20 KB) lives in the K6's 2 MB SPI NOR flash (read once per word), backed by ~7 KB of
public-domain NRL/Elovitz letter-to-sound rules.

## Tools on this branch (`tools/sotto_tts/`)

- `sfrm.h` — 92-byte unquantized 10 ms frame record (`f0_hz, en_db, v, rk[20]`).
- `sotto_analyze_dump.c` — wraps `sotto/c/sotto.c` (zero submodule changes) to dump `.sfrm`
  from any 8 kHz 16-bit PCM/WAV file.
- `sotto_synth_oracle.c` — wraps `sotto/c/fixed/sotto_fx_dec.c` (`-DFX_NARROW_MUL -DFX_CHECK`)
  to synthesize `.sfrm` at 100 fps or 50 fps.
- `oracle_bench.py` — reproduces the Phase 1 ceiling table above.
- `phonemes.py` — 64-symbol (6-bit) English IPA vocabulary.
- `extract_kokoro_dataset.py` — multiprocessing Phase 2 dataset extractor that exposes Kokoro
  ONNX's internal `/encoder/Gather_output_0` duration node (exact 25.0 ms/unit, zero forced
  aligner) and writes compact `.npz` archives (~26 MB/hr) ready for plain-CPU training on
  hamlet.

## Quick start (on hamlet or host)

```sh
make -C sotto/c VARIANT=v3.7 fixed PYTHON=false
make -C tools/sotto_tts

# Reproduce Phase 1 oracle ceiling (45 Round-2 sentences)
python3 tools/sotto_tts/oracle_bench.py --models ~/blowfang-work/tts/models --set long

# Extract Phase 2 training dataset from a sentence list (one sentence per line)
python3 tools/sotto_tts/extract_kokoro_dataset.py \
    --models ~/blowfang-work/tts/models \
    --texts sentences.txt \
    --out af_heart_sotto.npz \
    --workers 4
```

## Phase 2 results (hamlet CPU run, 2026-12-24)

Run per [k6-sotto-tts-hamlet-plan.md](k6-sotto-tts-hamlet-plan.md), Steps 0–6 and 8, unmodified
hyperparameters, plain CPU (4 cores, `--threads 4`, run at `nice 19` beside live radio apps).
Dataset: 4,800 train utterances (6.75 h) + 150 val (0.21 h) of Kokoro `af_heart`, 3,960 English
+ 990 radio sentences (`make_corpus.py --seed 2026`), 0 overlap with `tools/tts_compare.py`;
`dur_10ms.sum() == fr_off[-1]` on both sets.

### Round-2 (45 held-out sentences, 344 words)

| System | Weights | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ | s/w |
|---|---:|---:|---:|---:|---:|---:|
| Phase 1 oracle ceiling (50 fps `avg-pair`) | — | 0.048 | 0.065 | 2.99 | 3.30 | — |
| `Sotto-Sweet` FP32 (`best_fp32.pt`) | 16,477 p | 0.070 | 0.107 | 3.17 | 3.44 | 0.374 |
| **`Sotto-Sweet` int8 `sweet.stts`** | **17,326 B** | **0.061** | **0.105** | **3.15** | **3.42** | 0.379 |
| `Sotto-Micro` FP32 (`best_fp32.pt`) | 7,469 p | 0.119 | 0.212 | 3.17 | 3.44 | 0.374 |
| **`Sotto-Micro` int8 `micro.stts`** | **7,974 B** | **0.128** | **0.239** | **3.13** | **3.40** | 0.373 |
| Gate: `Sotto-Sweet` | 16.9 KB | ≤ 0.080 | ≤ 0.145 | ≥ 2.85 | ≥ 3.15 | |
| Gate: `Sotto-Micro` | 7.8 KB | ≤ 0.120 | ≤ 0.220 | ≥ 2.70 | ≥ 3.00 | |

- **`Sotto-Sweet` passes every gate** with margin, and its quality (`ovrl`, `sig`) is above the
  Phase 1 oracle; WER stays 0.013 (`pk`) / 0.040 (`wh`) behind it. No QAT gap: the int8 blob
  scores at or slightly better than FP32 (within noise).
- **`Sotto-Micro` misses both WER gates narrowly** (`wer_pk` +0.008, `wer_wh` +0.019) and passes
  `ovrl`/`sig`. Its QAT gap is small (`pk` +0.009, `wh` +0.027). See
  [`Sotto-Micro` tuning](#sotto-micro-tuning-2026-12-25) below: MIXED-voicing class weights bring
  `wer_pk` under its gate.
- **Speaking rate** is ~0.37–0.38 s/word for both, slower than the playbook's 0.26–0.34 band.
  It does not hurt the scores; `eval_model.py --length-scale 0.9` is the first thing to try if it
  sounds slow.

### Round-1 (10 sentences, int8 `.stts`)

| System | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ | s/w |
|---|---:|---:|---:|---:|---:|
| `Sotto-Sweet` `sweet.stts` | 0.068 | 0.106 | 3.12 | 3.40 | 0.383 |
| `Sotto-Micro` `micro.stts` | 0.170 | 0.125 | 3.12 | 3.39 | 0.381 |

Sentence 09 scores `pk=wh=0.56` for both models, mostly from transcript form rather than audio:
both ASRs return "a G7EW … Sato … 440.85" for "A G seven E W … Sotto … four four zero point
eight five". Sentence 08 ("Received range…") is exact for Sweet.

### Wall times (hamlet, 4 cores)

| Step | Plan estimate | Measured |
|---|---:|---:|
| 2: Kokoro extraction (train, 4 workers) | 45–60 min | 3 h 43 min |
| 3: `Sotto-Sweet` 200 FP32 + 40 QAT epochs | 2.5–3.5 h | 7 h 27 min + 1 h 33 min (≈ 131 s/epoch FP32) |
| 4: `Sotto-Sweet` evals | ~5 min | 15 min |
| 5: `Sotto-Micro` 220 FP32 + 40 QAT epochs | 1.5–2.0 h | 7 h 14 min + 1 h 31 min |
| 6: `Sotto-Micro` evals | ~5 min | 16 min |

Total ≈ 22 h; the plan's estimates are about 2.5–4× optimistic for this CPU. Per-epoch time was
about the same for both models (≈ 115–140 s), so model size is not what sets the training time.

### `Sotto-Micro` tuning (2026-12-25)

Diagnosis, in the Step 7 order:

- **Speaking rate:** `--length-scale` 0.90 / 0.95 / 1.05 on `micro.stts` gave `wer_pk`/`wer_wh`
  0.109/0.279, 0.122/0.289, 0.121/0.225 (vs. 0.128/0.239 at 1.0): no setting improves both, and
  the moves are within ±3–5 words of 344. Kept 1.0.
- **Stress-token clamp:** not a factor. In `train.npz` the stress/length marks (`ˈ` `ˌ` `ː`, ids
  10–12) average 39–57 ms and are never 0 frames, so `infer()`'s `min=1` clamp stretches nothing.
- **Voicing:** confirmed. Teacher-forced on `val.npz`, `Sotto-Micro` predicted MIXED on 12.5% of
  frames against 16.4% in the targets, with MIXED recall 0.47 (`Sotto-Sweet` 0.54; UV/V ≈ 0.93).

Fix: new opt-in `train.py --v-weights UV V MIXED` (class weights on the voicing cross-entropy;
default unchanged). Fine-tuned from `micro_50fps/best_fp32.pt` with `--v-weights 1.0 1.0 1.5`,
60 FP32 epochs at `--lr 1e-3` + 40 QAT at `--qat-lr 5e-4` (2 h 14 min + 1 h 21 min), output
`runs/micro_vw/`. MIXED recall rose to 0.58 and its predicted share to 16.8% (UV/V recall
0.91/0.89).

| `Sotto-Micro` (Round-2, 45) | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ | s/w |
|---|---:|---:|---:|---:|---:|
| Original FP32 | 0.119 | 0.212 | 3.17 | 3.44 | 0.374 |
| Original int8 `.stts` | 0.128 | 0.239 | 3.13 | 3.40 | 0.373 |
| `--v-weights` FP32 | 0.109 | 0.214 | 3.15 | 3.43 | 0.377 |
| **`--v-weights` int8 `.stts` (7,974 B)** | **0.107** | **0.230** | **3.16** | **3.43** | 0.372 |
| Gate | ≤ 0.120 | ≤ 0.220 | ≥ 2.70 | ≥ 3.00 | |

Round-1 (10, int8): `wer_pk` 0.170 → 0.106, `wer_wh` 0.125 → 0.215 (Round-1 is 10 sentences, so
±1 word moves `wer_wh` by ~0.01–0.02). `wer_pk` now passes; `wer_wh` misses by 0.010, and the FP32
checkpoint would pass (0.214), so the remaining gap is quantization.

A QAT-only rerun (Step 7 item 1: `--resume runs/micro_vw/best_fp32.pt --epochs 0 --qat-epochs 80
--qat-lr 2e-4`, 2 h 44 min, `runs/micro_vw_qat80/`) did **not** close it: int8 Round-2 0.125 /
0.255 (Round-1 0.127 / 0.227), with the same best val loss as `micro_vw` (2.2771 vs. 2.2774).
Two checkpoints of equal loss differing by ~0.02 WER (6–9 of 344 words) means Round-2 WER has
roughly ±0.02 spread between equivalent models, about the size of the gate margins, so single
runs near a gate are not decisive. `runs/micro_vw/micro.stts` stays the best Micro blob.

Preflight note: `eval_model.py` imports `pesq`, which the plan's Step 0 does not install;
`pip install -r tools/tts_requirements.txt` into the venv covers it.

Voice blobs in git (int8, CRC-32 checked; for Phase 3 C parity work):
`tools/sotto_tts/voices/sweet.stts` (17,326 B, from `runs/sweet_50fps/`, sha256 `515ad634…`) and
`tools/sotto_tts/voices/micro.stts` (7,974 B, the `--v-weights` tuned Micro from `runs/micro_vw/`,
sha256 `60c2c785…`).

Other artifacts (not in git): `~/blowfang-work/sotto-tts/runs/{sweet,micro}_50fps/` (checkpoints,
`.stts`, eval WAVs) and `~/blowfang-work/sotto-tts/listen/` (Round-1 samples 00/05/08/09 for
both models).

## Next phases

1. **Phase 2 (Hamlet CPU):** Generate a 3–5 hr Kokoro `af_heart` corpus (~80% balanced English
   + ~20% amateur radio callsigns, frequencies, telemetry), train `Sotto-Micro` (7.5k) and
   `Sotto-Sweet` (16.5k) at 50 fps (`avg-pair`) with Sotto's `WPICK` perceptual envelope loss
   and int8 QAT, and score on the 45 Round-2 sentences.
2. **Phase 3:** Write pure-integer fixed-point `sotto_tts.c` (MIT, zero float, zero `malloc`),
   verify bit-exact parity with QAT PyTorch, and benchmark exact cycles on `sotto`'s Cortex-M0
   emulator (`sotto/c/fixed/cm0/run.py`).
3. **Phase 4:** Build the compact on-radio G2P (radio normalizer + SPI exception lexicon + NRL
   rules) and wire `sotto_fx_synth_pair` into K6 Aura.
