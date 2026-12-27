# Overnight Training Plan for Claude on Hamlet (`SottoTTS` Phase 2)

*Target host: `hamlet` (plain CPU, 4 cores). Branch: `sotto-tts`. Goal: produce trained,
int8-quantized, CRC-checked `.stts` voice blobs (`Sotto-Sweet` 16.9 KB and `Sotto-Micro`
7.8 KB) distilled from Kokoro `af_heart`, scored end-to-end through the UV-K6 fixed-point
Sotto synthesizer (`sotto_synth_oracle --mode 50fps-uv50`) on blowfang's 45 held-out
Round-2 sentences.*

## Overview & Time Budget (4 CPU cores, ~6–8 hours total)

| Step | Task | Est. Wall Time | Disk |
|---|---|---:|---:|
| 0 | Check environment, build C tools, verify scoring models | ~2 min | — |
| 1 | Generate 4,800 train + 150 val sentences (80% English / 20% radio) | ~10 s | 2 MB |
| 2 | Extract Kokoro `af_heart` exact durations + Sotto 10 ms `.npz` dataset | ~45–60 min | ~180 MB |
| 3 | Train **`Sotto-Sweet`** (`16,477` params → **16.92 KB** int8 `.stts`), 200 FP32 + 40 QAT epochs | ~2.5–3.5 hr | ~10 MB |
| 4 | Evaluate `Sotto-Sweet` (FP32 vs. QAT int8 `.stts`) on Round-1 (10) & Round-2 (45) | ~5 min | ~5 MB |
| 5 | Train **`Sotto-Micro`** (`7,469` params → **7.79 KB** int8 `.stts`), 220 FP32 + 40 QAT epochs | ~1.5–2.0 hr | ~5 MB |
| 6 | Evaluate `Sotto-Micro` (FP32 vs. QAT int8 `.stts`) on Round-1 & Round-2 | ~5 min | ~5 MB |
| 7 | Optional diagnostic / tuning pass (only if `Sotto-Sweet` misses gate) | ~1–2 hr | — |
| 8 | Write morning report + update `docs/k6-sotto-tts.md`, save sample WAVs | ~2 min | — |

Everything outside the repository lives under `~/blowfang-work/sotto-tts/` (never commit
`.npz` datasets, `.pt` checkpoints, or `.wav` files into git).

---

## Step 0: Environment & Preflight Check

Run from the `blowfang` repo root on branch `sotto-tts`:

```sh
git status -sb
git submodule update --init sotto
make -C sotto/c VARIANT=v3.7 fixed PYTHON=false
make -C tools/sotto_tts

# Reuse hamlet's existing TTS venv (see docs/uv380-tts.md) and add CPU PyTorch + onnx
VENV=~/blowfang-work/tts
MODELS=~/blowfang-work/tts/models
WORK=~/blowfang-work/sotto-tts
mkdir -p "$WORK"

"$VENV/bin/python" -c "import torch" 2>/dev/null || \
  "$VENV/bin/pip" install --index-url https://download.pytorch.org/whl/cpu torch
"$VENV/bin/python" -c "import onnx" 2>/dev/null || \
  "$VENV/bin/pip" install onnx

# Verify Kokoro + scoring models exist (fetch if missing)
test -s "$MODELS/kokoro-v1.0.int8.onnx" || sh tools/tts_models.sh "$MODELS" --score
test -d "$MODELS/sherpa-onnx-nemo-parakeet-tdt-0.6b-v2-int8" || sh tools/tts_models.sh "$MODELS" --score

# Quick sanity check that all three presets load and export cleanly
"$VENV/bin/python" -c "
import sys; sys.path.insert(0, 'tools/sotto_tts')
import model as M
for n, c in M.PRESETS.items():
    b = M.export_stts(M.SottoTTS(c))
    M.load_stts(b)
    print(f'{n:6s}: {M.SottoTTS(c).count_params():6,d} params -> {len(b):6,d} B')
"
```

Expected sizes:
- `micro`: `7,469` params → `7,974 B` (`7.79 KB`)
- `sweet`: `16,477` params → `17,326 B` (`16.92 KB`)
- `rich`: `24,653` params → `25,662 B` (`25.06 KB`)

---

## Step 1: Build Training & Validation Corpus (~10 seconds)

Creates 4,800 training + 150 validation sentences (80% clean conversational public-domain
English from Project Gutenberg + 20% amateur-radio callsigns, NATO phonetics, frequencies,
signal reports, telemetry, and numbers), guaranteed disjoint from all 55 held-out sentences
in `tools/tts_compare.py`:

```sh
"$VENV/bin/python" tools/sotto_tts/make_corpus.py \
    --out-dir "$WORK/corpus" \
    --n-train 4800 --n-val 150 --radio-frac 0.20 --seed 2026
```

*(If Gutenberg is unreachable on hamlet, pass `--no-download --extra-txt /path/to/local/text.txt`.)*

---

## Step 2: Extract Kokoro `af_heart` Teacher Dataset (~45–60 min)

Extracts exact per-phoneme durations from Kokoro ONNX’s `/encoder/Gather_output_0` tensor
(25.000 ms/unit, zero forced aligner) paired with unquantized 10 ms Sotto analysis frames
from `sotto_analyze_dump`. Cache once and reuse for all architecture sweeps:

```sh
# Validate first on val.txt (~1.5 min) before launching the 4,800-sentence train set
"$VENV/bin/python" -u tools/sotto_tts/extract_kokoro_dataset.py \
    --models "$MODELS" \
    --texts "$WORK/corpus/val.txt" \
    --out "$WORK/val.npz" \
    --workers 4 | tee "$WORK/extract_val.log"

"$VENV/bin/python" -u tools/sotto_tts/extract_kokoro_dataset.py \
    --models "$MODELS" \
    --texts "$WORK/corpus/train.txt" \
    --out "$WORK/train.npz" \
    --workers 4 | tee "$WORK/extract_train.log"
```

**Checkpoint check before proceeding to Step 3:**
Verify `train.npz` has `>= 4,500` utterances (`~5–7 hours` of speech) and `val.npz` has
`>= 140` utterances, with `dur_10ms.sum() == fr_off[-1]`.

---

## Step 3 & 4: Train and Score `Sotto-Sweet` (16,477 params / 16.92 KB int8)

```sh
"$VENV/bin/python" -u tools/sotto_tts/train.py \
    --train "$WORK/train.npz" \
    --val   "$WORK/val.npz" \
    --preset sweet \
    --out   "$WORK/runs/sweet_50fps" \
    --epochs 200 --qat-epochs 40 \
    --batch-size 32 --lr 3e-3 --qat-lr 5e-4 \
    --threads 4 | tee "$WORK/runs_sweet.log"

# Evaluate FP32 checkpoint vs. exported int8 STTS blob on held-out Round-2 (45 sentences)
"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/sweet_50fps/best_fp32.pt" \
    --models "$MODELS" --set long | tee "$WORK/eval_sweet_fp32.log"

"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/sweet_50fps/sweet.stts" \
    --models "$MODELS" --set long \
    --out "$WORK/runs/sweet_50fps/eval_wavs_r2" \
    --verbose | tee "$WORK/eval_sweet_stts.log"

# Also save Round-1 (10 sentences, includes "Received range" and "AG7EW") WAVs for Jeff's ears
"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/sweet_50fps/sweet.stts" \
    --models "$MODELS" --set short \
    --out "$WORK/runs/sweet_50fps/eval_wavs_r1" \
    --verbose | tee "$WORK/eval_sweet_stts_r1.log"
```

---

## Step 5 & 6: Train and Score `Sotto-Micro` (7,469 params / 7.79 KB int8)

```sh
"$VENV/bin/python" -u tools/sotto_tts/train.py \
    --train "$WORK/train.npz" \
    --val   "$WORK/val.npz" \
    --preset micro \
    --out   "$WORK/runs/micro_50fps" \
    --epochs 220 --qat-epochs 40 \
    --batch-size 32 --lr 3.5e-3 --qat-lr 5e-4 \
    --threads 4 | tee "$WORK/runs_micro.log"

"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/micro_50fps/best_fp32.pt" \
    --models "$MODELS" --set long | tee "$WORK/eval_micro_fp32.log"

"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/micro_50fps/micro.stts" \
    --models "$MODELS" --set long \
    --out "$WORK/runs/micro_50fps/eval_wavs_r2" \
    --verbose | tee "$WORK/eval_micro_stts.log"

"$VENV/bin/python" -u tools/sotto_tts/eval_model.py \
    --model "$WORK/runs/micro_50fps/micro.stts" \
    --models "$MODELS" --set short \
    --out "$WORK/runs/micro_50fps/eval_wavs_r1" \
    --verbose | tee "$WORK/eval_micro_stts_r1.log"
```

---

## Success Gates & Reference Anchors (45 Round-2 Sentences)

| Reference / Target | Weights | `wer_pk` ↓ | `wer_wh` ↓ | `ovrl` ↑ | `sig` ↑ |
|---|---:|---:|---:|---:|---:|
| Phase 1 Oracle ceiling (`af_heart` 50 fps `avg-pair`) | — | 0.048 | 0.065 | 2.99 | 3.30 |
| `uv380-tts.md` baseline: Kokoro `af_heart` → Sotto 1200 | 121 MB | 0.053 | 0.110 | 2.69 | 3.05 |
| Path A baseline: `en-hfc-26k` → Sotto direct (GPL-3.0) | 53 KB | 0.064 | 0.179 | 3.04 | 3.29 |
| **Target gate: `Sotto-Sweet` int8 `.stts` (MIT)** | **16.9 KB** | **≤ 0.080** | **≤ 0.145** | **≥ 2.85** | **≥ 3.15** |
| **Target gate: `Sotto-Micro` int8 `.stts` (MIT)** | **7.8 KB** | **≤ 0.120** | **≤ 0.220** | **≥ 2.70** | **≥ 3.00** |

---

## Step 7: Autonomous Troubleshooting Playbook (for Claude)

If `Sotto-Sweet` misses the gate above, diagnose in this exact order before changing code:

1. **QAT gap (`sweet.stts` WER > `best_fp32.pt` WER + 0.015):**
   - Inspect per-layer `rk` / `en` quantization error; re-run QAT from `best_fp32.pt` with
     `--resume "$WORK/runs/sweet_50fps/best_fp32.pt" --epochs 0 --qat-epochs 80 --qat-lr 2e-4`.
   - If Q8 activation clipping occurs (`max |act| > 127`), check activation ranges in `RMSNorm` /
     `head`; per-channel weight scales on `head_w` (`28` floats = +112 B) eliminate head scale
     mismatch between `log2_f0`, `en_norm`, `v_logits`, and `rk[20]`.
2. **Duration / speaking-rate drift (`s/w` outside `0.26..0.34`, or clipped word endings):**
   - Test `--length-scale 1.05` and `0.95` in `eval_model.py`.
   - Check if `dur_20ms` collapsed zero-duration stress marks (`ˈ`, `ˌ`) awkwardly during
     `infer()` (in `model.py:infer`, currently every token clamps `min=1.0`; if stress tokens
     sound stretched, allow non-speech framing/stress tokens `id in (10, 11, 12)` to clamp
     `min=0.0` at inference time!).
3. **Muffled consonants or high Whisper WER while Parakeet WER is good:**
   - Check voicing confusion matrix (`v=0, 1, 2`) on `val.npz`; if `MIXED` (`v=2`) is under-predicted,
     pass class weights `[1.0, 1.0, 1.5]` to `F.cross_entropy` in `train.py`.
   - If still underfitting at 16.5k params, also train `--preset rich` (`25.1 KB` int8, ~3.5 hr)
     so Jeff can see the full 7.8 KB → 16.9 KB → 25.1 KB scaling curve in the morning.

---

## Step 8: Morning Deliverables

When finished, Claude on Hamlet should:
1. Append the measured Round-1 and Round-2 tables (`micro` FP32/STTS, `sweet` FP32/STTS, plus
   `rich` if run) and training wall times to `docs/k6-sotto-tts.md`.
2. Verify `git status` contains **no** large binary `.npz`/`.pt`/`.wav` artifacts (keep those
   under `~/blowfang-work/sotto-tts/`).
3. Copy 4–6 representative Round-1 WAVs (`00`, `05`, `08` *"Received range..."*, `09` *"This is
   A G seven E W..."*) into `~/blowfang-work/sotto-tts/listen/` for Jeff’s morning listening check.
4. Commit the updated `docs/k6-sotto-tts.md` (and any validated `tools/sotto_tts/` tuning fixes)
   onto `sotto-tts`.
