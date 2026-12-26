#!/usr/bin/env python3
"""Evaluate a trained SottoTTS checkpoint (.pt) or exported int8 STTS blob (.stts)
on blowfang's held-out Round-1 (10) or Round-2 (45) sentences through the exact
UV-K6 fixed-point Sotto synthesizer (sotto_synth_oracle --mode 50fps-uv50).

Usage:
  python3 tools/sotto_tts/eval_model.py \
      --model ~/blowfang-work/sotto-tts/runs/sweet_50fps/sweet.stts \
      --models ~/blowfang-work/tts/models \
      --set long --out ~/blowfang-work/sotto-tts/runs/sweet_50fps/eval_wavs

SPDX-License-Identifier: MIT
"""
from __future__ import annotations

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
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "tools"))
import model as M  # noqa: E402
import phonemes  # noqa: E402
import tts_compare as tc  # noqa: E402
import tts_say  # noqa: E402

ORACLE = HERE / "sotto_synth_oracle"


def synth_sfrm_to_pcm8(sfrm: np.ndarray, td: Path, mode: str = "50fps-uv50") -> np.ndarray:
    sf_p = td / "pred.sfrm"
    raw_p = td / "pred.raw"
    sfrm.tofile(sf_p)
    subprocess.run([str(ORACLE), "--mode", mode, str(sf_p), str(raw_p)], check=True, capture_output=True)
    return np.fromfile(raw_p, np.int16)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--model", required=True, help=".stts int8 blob or .pt PyTorch checkpoint")
    ap.add_argument("--models", default=tts_say.models_dir(), help="models dir (Kokoro + ASR + DNSMOS)")
    ap.add_argument("--set", choices=sorted(tc.SETS), default="long", help="short (10) or long (45 Round-2)")
    ap.add_argument("--length-scale", type=float, default=1.0)
    ap.add_argument("--out", help="optional directory to save WAVs")
    ap.add_argument("--no-score", action="store_true", help="only synthesize WAVs, skip ASR/DNSMOS")
    ap.add_argument("--verbose", action="store_true", help="print per-sentence Parakeet hypotheses")
    a = ap.parse_args(argv)

    if not ORACLE.is_file():
        sys.exit(f"missing {ORACLE}: run `make -C tools/sotto_tts`")

    from kokoro_onnx import Kokoro
    kok = Kokoro(os.path.join(a.models, tts_say.KOKORO_MODEL), os.path.join(a.models, tts_say.KOKORO_VOICES))
    tok = kok.tokenizer

    model_path = Path(a.model)
    is_stts = model_path.suffix == ".stts"
    if is_stts:
        blob = model_path.read_bytes()
        cfg, _ = M.load_stts(blob)
        label = f"STTS int8 ({len(blob):,} B, d={cfg.d})"
        pt_model = None
    else:
        import torch
        ck = torch.load(model_path, map_location="cpu", weights_only=False)
        cfg = M.SottoTTSConfig(**ck["cfg"])
        pt_model = M.SottoTTS(cfg)
        pt_model.load_state_dict(ck["state_dict"])
        pt_model.eval()
        label = f"PT {ck.get('stage', 'fp32')} ({pt_model.count_params():,} p, d={cfg.d})"
        blob = None

    sentences = tc.SETS[a.set]
    sc = None if a.no_score else tc.Scorer(a.models)
    out_dir = Path(a.out) if a.out else None
    if out_dir:
        out_dir.mkdir(parents=True, exist_ok=True)

    wp, ww, ov, sg, pq, spw = [], [], [], [], [], []
    with tempfile.TemporaryDirectory() as td_str:
        td = Path(td_str)
        for i, text in enumerate(sentences):
            ipa = tok.phonemize(text, lang="en-us")
            ids, _ = phonemes.ipa_to_ids(ipa)
            if is_stts:
                _, head_out = M.infer_stts_np(blob, ids, length_scale=a.length_scale)
            else:
                _, head_out = pt_model.infer(ids, length_scale=a.length_scale)
            sfrm = M.head_to_sfrm10ms(head_out)
            pcm = tts_say.to_int16(synth_sfrm_to_pcm8(sfrm, td).astype(np.float64) / 32768.0)

            if out_dir:
                tts_say.write_wav(str(out_dir / f"{i:02d}_sottotts.wav"), pcm, 8000)

            spw.append(len(pcm) / 8000.0 / len(tc.words(text)))
            if sc is not None:
                x = pcm.astype(np.float32) / 32768.0
                hp = sc.asr(sc.pk, x, 8000)
                hw = sc.asr(sc.wh, x, 8000)
                w_pk, w_wh = tc.wer(text, hp), tc.wer(text, hw)
                sig, _, ovr = sc.dnsmos(tts_say.resample(x, 8000, 16000))
                wp.append(w_pk)
                ww.append(w_wh)
                ov.append(ovr)
                sg.append(sig)
                if a.verbose:
                    print(f"  [{i:02d}] pk={w_pk:.2f} wh={w_wh:.2f} ovrl={ovr:.2f} | {hp}", flush=True)

    if sc is not None:
        print(
            f"{label:36s} | set={a.set:5s} | wer_pk={np.mean(wp):.3f}  wer_wh={np.mean(ww):.3f}  "
            f"ovrl={np.mean(ov):.2f}  sig={np.mean(sg):.2f}  s/w={np.mean(spw):.3f}",
            flush=True,
        )
    else:
        print(f"{label} | synthesized {len(sentences)} WAVs to {out_dir}")


if __name__ == "__main__":
    main()
