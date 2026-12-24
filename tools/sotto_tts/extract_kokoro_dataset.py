#!/usr/bin/env python3
"""Extract a Phase-2 training dataset from Kokoro af_heart with exact phoneme durations
and unquantized 10 ms Sotto analysis frames (sfrm_t).

Exposes Kokoro ONNX's internal `/encoder/Gather_output_0` duration node (600 samples =
25.000 ms @ 24 kHz per unit), giving sample-accurate per-phoneme durations with zero
forced aligner. Designed to run on plain CPU (e.g. Hamlet) using multiprocessing.

Usage:
  make -C tools/sotto_tts
  python3 tools/sotto_tts/extract_kokoro_dataset.py \
      --models ~/blowfang-work/tts/models \
      --texts sentences.txt \
      --out dataset_af_heart.npz \
      --workers 4

SPDX-License-Identifier: MIT
"""
import argparse
import concurrent.futures
import os
import subprocess
import sys
import tempfile
from pathlib import Path

import numpy as np
import onnx
import onnxruntime as ort

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "tools"))
import phonemes  # noqa: E402
import tts_say  # noqa: E402

ANALYZE = HERE / "sotto_analyze_dump"
SFRM_DTYPE = np.dtype([
    ("f0_hz", "<f4"),
    ("en_db", "<f4"),
    ("v", "<i4"),
    ("rk", "<f4", (20,)),
])
assert SFRM_DTYPE.itemsize == 92

_WORKER_CTX = {}


def _init_worker(models_dir: str, voice: str, dur_node: str):
    from kokoro_onnx import Kokoro

    onnx_path = os.path.join(models_dir, tts_say.KOKORO_MODEL)
    voices_path = os.path.join(models_dir, tts_say.KOKORO_VOICES)

    m = onnx.load(onnx_path)
    vi = onnx.helper.make_tensor_value_info(dur_node, onnx.TensorProto.INT64, None)
    m.graph.output.append(vi)
    so = ort.SessionOptions()
    so.intra_op_num_threads = 1
    so.inter_op_num_threads = 1
    sess = ort.InferenceSession(m.SerializeToString(), sess_options=so, providers=["CPUExecutionProvider"])

    kok = Kokoro(onnx_path, voices_path)
    style_pack = kok.get_voice_style(voice)
    _WORKER_CTX["sess"] = sess
    _WORKER_CTX["tok"] = kok.tokenizer
    _WORKER_CTX["style"] = style_pack


def _extract_one(text: str):
    sess = _WORKER_CTX["sess"]
    tok = _WORKER_CTX["tok"]
    style_pack = _WORKER_CTX["style"]

    text = text.strip()
    if not text:
        return None
    ipa = tok.phonemize(text, lang="en-us")
    if not ipa:
        return None
    k_toks = tok.tokenize(ipa)
    if len(k_toks) == 0 or len(k_toks) > 510:
        return None

    inp = np.array([[0, *k_toks, 0]], dtype=np.int64)
    style = style_pack[len(k_toks)]
    audio, k_dur = sess.run(None, {"tokens": inp, "style": style, "speed": np.array([1.0], np.float32)})
    audio = np.asarray(audio, dtype=np.float32).reshape(-1)
    k_dur = np.asarray(k_dur, dtype=np.int64).reshape(-1)
    if len(k_dur) != inp.shape[1] or int(k_dur.sum()) < 2:
        return None

    # Map Kokoro IPA string -> compact 64-symbol IDs and accumulate any skipped-symbol durations
    # onto the preceding kept symbol so total duration is preserved identically.
    ids, kept_idx = phonemes.ipa_to_ids(ipa)
    dur_units = np.zeros(len(ids), dtype=np.int64)
    # Build map from Kokoro index -> output index (skipped chars merge into previous kept slot)
    k_to_out = np.zeros(len(k_dur), dtype=np.int64)
    oi = 0
    for ki in range(len(k_dur)):
        if oi + 1 < len(kept_idx) and ki == kept_idx[oi + 1]:
            oi += 1
        k_to_out[ki] = oi
    np.add.at(dur_units, k_to_out, k_dur)

    # Resample 24 kHz -> 8 kHz (-1 dBFS peak) and extract exact 10 ms unquantized Sotto frames
    pcm8 = tts_say.to_int16(tts_say.resample(audio, 24000, 8000))
    with tempfile.TemporaryDirectory() as td:
        raw_p = os.path.join(td, "in.raw")
        sfrm_p = os.path.join(td, "out.sfrm")
        pcm8.tofile(raw_p)
        subprocess.run([str(ANALYZE), raw_p, sfrm_p], check=True, capture_output=True)
        sfrm = np.fromfile(sfrm_p, dtype=SFRM_DTYPE)

    n_10ms = len(sfrm)
    if n_10ms < 4:
        return None

    # Convert exact Kokoro duration units (25 ms each) into exact 10 ms frame counts
    # summing to n_10ms via cumulative rounding (zero cumulative drift).
    cum = np.cumsum(dur_units, dtype=np.float64)
    scale = n_10ms / float(cum[-1])
    edges = np.round(cum * scale).astype(np.int32)
    edges[-1] = n_10ms
    dur_10ms = np.diff(np.concatenate(([0], edges))).astype(np.int16)

    return dict(
        text=text,
        ids=np.asarray(ids, dtype=np.uint8),
        dur_10ms=dur_10ms,
        f0_hz=sfrm["f0_hz"].astype(np.float32),
        en_db=sfrm["en_db"].astype(np.float32),
        v=sfrm["v"].astype(np.uint8),
        rk=sfrm["rk"].astype(np.float32),
    )


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--models", default=tts_say.models_dir(), help="models dir containing Kokoro ONNX + voices")
    ap.add_argument("--voice", default="af_heart", help="Kokoro voice (default: af_heart)")
    ap.add_argument("--texts", required=True, help="UTF-8 file with one sentence per line")
    ap.add_argument("--out", required=True, help="output .npz dataset path")
    ap.add_argument("--workers", type=int, default=max(1, os.cpu_count() or 1))
    ap.add_argument("--dur-node", default="/encoder/Gather_output_0", help="Kokoro ONNX duration tensor name")
    a = ap.parse_args(argv)

    if not ANALYZE.is_file():
        sys.exit(f"missing {ANALYZE}: run `make -C tools/sotto_tts` first")

    lines = [ln.strip() for ln in open(a.texts, encoding="utf-8") if ln.strip()]
    print(f"Extracting {len(lines)} utterances with Kokoro {a.voice} ({a.workers} workers)...", flush=True)

    rows = []
    with concurrent.futures.ProcessPoolExecutor(
        max_workers=a.workers,
        initializer=_init_worker,
        initargs=(a.models, a.voice, a.dur_node),
    ) as ex:
        for i, res in enumerate(ex.map(_extract_one, lines), 1):
            if res is not None:
                rows.append(res)
            if i % 100 == 0 or i == len(lines):
                hrs = sum(len(r["f0_hz"]) for r in rows) * 0.01 / 3600.0
                print(f"  {i}/{len(lines)} done ({len(rows)} kept, {hrs:.2f} hrs)", flush=True)

    # Pack ragged arrays compactly with offsets for fast PyTorch Dataset loading
    id_off = np.zeros(len(rows) + 1, dtype=np.int64)
    fr_off = np.zeros(len(rows) + 1, dtype=np.int64)
    for i, r in enumerate(rows):
        id_off[i + 1] = id_off[i] + len(r["ids"])
        fr_off[i + 1] = fr_off[i] + len(r["f0_hz"])

    np.savez_compressed(
        a.out,
        voice=np.array(a.voice),
        id_off=id_off,
        fr_off=fr_off,
        ids=np.concatenate([r["ids"] for r in rows]),
        dur_10ms=np.concatenate([r["dur_10ms"] for r in rows]),
        f0_hz=np.concatenate([r["f0_hz"] for r in rows]),
        en_db=np.concatenate([r["en_db"] for r in rows]),
        v=np.concatenate([r["v"] for r in rows]),
        rk=np.concatenate([r["rk"] for r in rows], axis=0),
    )
    total_sec = fr_off[-1] * 0.01
    print(f"Saved {a.out}: {len(rows)} utterances, {total_sec:.1f} s ({total_sec/3600:.2f} hrs), "
          f"{os.path.getsize(a.out)/1e6:.2f} MB")


if __name__ == "__main__":
    main()
