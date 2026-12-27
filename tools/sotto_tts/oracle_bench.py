#!/usr/bin/env python3
"""Phase 1 oracle ceiling benchmark for SottoTTS (Path B).

Generates Kokoro af_heart speech on blowfang's Round-2 45-sentence set (344 words),
extracts exact unquantized 10 ms Sotto analysis frames via sotto_analyze_dump, and
measures Parakeet WER, Whisper WER, DNSMOS P.835, and NB PESQ across:
  - Clean 8 kHz Kokoro af_heart
  - Sotto 2400 (v3.7 fixed-point codec)
  - Sotto 1200 (v3.7 fixed-point codec)
  - Unquantized Sotto @ 100 fps (K6 fixed-point synth, 10 ms)
  - Unquantized Sotto @ 50 fps  (K6 fixed-point synth_pair, 20 ms)
  - 50 fps variants (avg-pair target, 50 Hz unvoiced harmonics, postfilter)

Usage:
  make -C sotto/c VARIANT=v3.7 fixed PYTHON=false
  make -C tools/sotto_tts
  python3 tools/sotto_tts/oracle_bench.py --models DIR [--set short|long] [--out DIR]

SPDX-License-Identifier: MIT
"""
import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
from pesq import pesq

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import tts_compare as tc  # noqa: E402
import tts_say  # noqa: E402

ANALYZE = HERE / "sotto_analyze_dump"
ORACLE = HERE / "sotto_synth_oracle"
ENC = ROOT / "sotto" / "c" / "fixed" / "sotto_enc_fx"
DEC = ROOT / "sotto" / "c" / "fixed" / "sotto_dec_fx"


def run_codec(pcm8k: np.ndarray, lr: bool, td: Path) -> np.ndarray:
    raw, bit, out = td / "in.raw", td / "a.bit", td / "out.raw"
    pcm8k.astype(np.int16).tofile(raw)
    flag = ["-1200"] if lr else []
    subprocess.run([str(ENC), *flag, str(raw), str(bit)], check=True, capture_output=True)
    subprocess.run([str(DEC), *flag, str(bit), str(out)], check=True, capture_output=True)
    return np.fromfile(out, np.int16)


def run_oracle(sfrm_path: Path, args, td: Path) -> np.ndarray:
    out = td / "o.raw"
    subprocess.run([str(ORACLE), *args, str(sfrm_path), str(out)], check=True, capture_output=True)
    return np.fromfile(out, np.int16)


def score_list(sc: tc.Scorer, sentences, pcm_list, ref_list, label: str):
    wp, ww, ov, sg, pq = [], [], [], [], []
    for text, pcm, ref in zip(sentences, pcm_list, ref_list):
        x = pcm.astype(np.float32) / 32768.0
        wp.append(tc.wer(text, sc.asr(sc.pk, x, 8000)))
        ww.append(tc.wer(text, sc.asr(sc.wh, x, 8000)))
        sig, _, ovr = sc.dnsmos(tts_say.resample(x, 8000, 16000))
        ov.append(ovr)
        sg.append(sig)
        n = min(len(ref), len(pcm))
        pq.append(pesq(8000, ref[:n].astype(float), pcm[:n].astype(float), "nb"))
    row = dict(
        label=label,
        wer_pk=float(np.mean(wp)),
        wer_wh=float(np.mean(ww)),
        ovrl=float(np.mean(ov)),
        sig=float(np.mean(sg)),
        pesq=float(np.mean(pq)),
    )
    print(
        f"{label:34s} | wer_pk={row['wer_pk']:.3f}  wer_wh={row['wer_wh']:.3f}  "
        f"ovrl={row['ovrl']:.2f}  sig={row['sig']:.2f}  pesq={row['pesq']:.2f}",
        flush=True,
    )
    return row


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--models", default=tts_say.models_dir(), help="models directory (Kokoro + ASR + DNSMOS)")
    ap.add_argument("--voice", default="af_heart", help="Kokoro voice (default: af_heart)")
    ap.add_argument("--set", choices=sorted(tc.SETS), default="long", help="short (10) or long (45 Round-2)")
    ap.add_argument("--out", help="optional directory to save comparison WAVs for the first 4 sentences")
    a = ap.parse_args(argv)

    for b in (ANALYZE, ORACLE, ENC, DEC):
        if not b.is_file():
            sys.exit(f"missing binary: {b} (run make -C sotto/c VARIANT=v3.7 fixed && make -C tools/sotto_tts)")

    sentences = tc.SETS[a.set]
    print(f"Synthesizing {len(sentences)} sentences with Kokoro {a.voice}...", flush=True)
    sc = tc.Scorer(a.models)

    modes = [
        ("oracle 100fps (uv=50, pf=0)", ["--mode", "100fps", "--uv-hz", "50"]),
        ("oracle 100fps (uv=100, pf=0)", ["--mode", "100fps", "--uv-hz", "100"]),
        ("oracle 100fps (uv=50, pf=1)", ["--mode", "100fps", "--uv-hz", "50", "--postfilter"]),
        ("oracle 50fps  (k6 synth_pair)", ["--mode", "50fps"]),
        ("oracle 50fps  (uv=50, pf=0)", ["--mode", "50fps-uv50"]),
        ("oracle 50fps  (avg-pair, pf=0)", ["--mode", "50fps-avg"]),
        ("oracle 50fps  (uv=50, pf=1)", ["--mode", "50fps-uv50", "--postfilter"]),
    ]

    clean8, c2400, c1200 = [], [], []
    by_mode = {name: [] for name, _ in modes}

    with tempfile.TemporaryDirectory() as td_str:
        td = Path(td_str)
        for i, text in enumerate(sentences):
            y, fs = tts_say.synth(text, "kokoro", a.voice, 1.0, a.models)
            pcm = tts_say.to_int16(tts_say.resample(y, fs, 8000))
            clean8.append(pcm)
            c2400.append(run_codec(pcm, False, td))
            c1200.append(run_codec(pcm, True, td))

            raw, sfrm = td / f"s{i:02d}.raw", td / f"s{i:02d}.sfrm"
            pcm.tofile(raw)
            subprocess.run([str(ANALYZE), str(raw), str(sfrm)], check=True)
            for name, margs in modes:
                by_mode[name].append(run_oracle(sfrm, margs, td))

            if a.out and i < 4:
                out_dir = Path(a.out)
                out_dir.mkdir(parents=True, exist_ok=True)
                tts_say.write_wav(str(out_dir / f"{i:02d}_clean8k.wav"), pcm, 8000)
                tts_say.write_wav(str(out_dir / f"{i:02d}_sotto1200.wav"), c1200[-1], 8000)
                tts_say.write_wav(str(out_dir / f"{i:02d}_oracle_100fps.wav"), by_mode["oracle 100fps (uv=50, pf=0)"][-1], 8000)
                tts_say.write_wav(str(out_dir / f"{i:02d}_oracle_50fps_uv50.wav"), by_mode["oracle 50fps  (uv=50, pf=0)"][-1], 8000)

    print(f"\n=== Kokoro {a.voice} Phase-1 Oracle Ceiling ({a.set}: {len(sentences)} sentences) ===", flush=True)
    score_list(sc, sentences, clean8, clean8, f"Kokoro {a.voice} clean (8 kHz)")
    score_list(sc, sentences, c2400, clean8, "Sotto 2400 codec (v3.7 fx)")
    score_list(sc, sentences, c1200, clean8, "Sotto 1200 codec (v3.7 fx)")
    for name, _ in modes:
        score_list(sc, sentences, by_mode[name], clean8, name)


if __name__ == "__main__":
    main()
