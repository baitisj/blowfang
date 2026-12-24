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
