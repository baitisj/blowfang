#!/usr/bin/env python3
"""Train SottoTTS (Path B): tiny 50 fps ConvNeXt-1D acoustic predictor with Sotto's WPICK
perceptual envelope loss, int8/Q8 Quantization-Aware Training (QAT), and STTS export.

Designed to run cleanly on plain CPU (e.g. Hamlet's 4 cores) overnight.

Usage:
  python3 tools/sotto_tts/train.py \
      --train ~/blowfang-work/sotto-tts/train.npz \
      --val   ~/blowfang-work/sotto-tts/val.npz \
      --preset sweet \
      --out   ~/blowfang-work/sotto-tts/runs/sweet_50fps \
      --epochs 200 --qat-epochs 40 --threads 4

SPDX-License-Identifier: MIT
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
import time
from pathlib import Path

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F
from torch.utils.data import DataLoader, Dataset

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import model as M  # noqa: E402

# Optional [UNVOICED, VOICED, MIXED] class weights for the voicing loss (--v-weights);
# None keeps plain cross-entropy.
V_WEIGHTS: torch.Tensor | None = None


class Sotto50FpsDataset(Dataset):
    """Loads 10 ms .npz dataset from extract_kokoro_dataset.py and forms 50 fps avg-pair targets."""

    def __init__(self, npz_path: str):
        d = np.load(npz_path)
        id_off = d["id_off"]
        fr_off = d["fr_off"]
        ids_all = d["ids"]
        dur10_all = d["dur_10ms"]
        f0_all = d["f0_hz"]
        en_all = d["en_db"]
        v_all = d["v"]
        rk_all = d["rk"]

        self.items = []
        n_utt = len(id_off) - 1
        for i in range(n_utt):
            ids = ids_all[id_off[i] : id_off[i + 1]].astype(np.int64)
            dur10 = dur10_all[id_off[i] : id_off[i + 1]].astype(np.int64)
            f0 = f0_all[fr_off[i] : fr_off[i + 1]]
            en = en_all[fr_off[i] : fr_off[i + 1]]
            v = v_all[fr_off[i] : fr_off[i + 1]]
            rk = rk_all[fr_off[i] : fr_off[i + 1]]

            n10 = len(f0)
            n20 = (n10 + 1) // 2
            if n20 < 4 or len(ids) < 3:
                continue

            # Pad odd final 10 ms frame by repeating the last frame
            if n10 % 2 == 1:
                f0 = np.concatenate([f0, f0[-1:]])
                en = np.concatenate([en, en[-1:]])
                v = np.concatenate([v, v[-1:]])
                rk = np.concatenate([rk, rk[-1:]], axis=0)

            # Convert exact 10 ms per-phoneme durations -> exact 20 ms counts summing to n20
            cum10 = np.cumsum(dur10, dtype=np.float64)
            edges20 = np.round(cum10 * (n20 / max(float(cum10[-1]), 1.0))).astype(np.int64)
            edges20[-1] = n20
            dur20 = np.diff(np.concatenate(([0], edges20))).astype(np.int64)
            # Ensure strictly non-negative (some stress tokens can round to 0; keep total exact)
            dur20 = np.maximum(dur20, 0)

            # Build exact Phase-1 winning avg-pair 50 fps targets
            v_even = v[0::2].astype(np.int64)
            v_odd = v[1::2].astype(np.int64)
            # Sotto onset rule: if even is unvoiced and odd is voiced, carry odd's pitch
            onset = (v_even == 0) & (v_odd != 0)
            f0_20 = np.where(onset, f0[1::2], f0[0::2])
            f0_20 = np.clip(f0_20, 50.0, 500.0)
            log2_f0 = np.log2(f0_20 / M.F0_REF_HZ).astype(np.float32)

            same_v = (v_even == v_odd)
            en_20 = np.where(same_v, 0.5 * (en[0::2] + en[1::2]), en[0::2]).astype(np.float32)
            en_norm = ((np.clip(en_20, -60.0, 86.0) - M.EN_MEAN_DB) / M.EN_SCALE_DB).astype(np.float32)

            rk_20 = np.where(same_v[:, None], 0.5 * (rk[0::2] + rk[1::2]), rk[0::2]).astype(np.float32)
            rk_20 = rk_20 - rk_20.mean(axis=-1, keepdims=True)
            rk_norm = (rk_20 / M.RK_SCALE_DB).astype(np.float32)

            # Active speech mask (for perceptual envelope weighting) and voiced mask (for f0)
            active = (en_20 > 12.0).astype(np.float32)
            voiced_m = ((v_even > 0) | (v_odd > 0)).astype(np.float32)

            self.items.append((ids, dur20, log2_f0, en_norm, v_even, v_odd, rk_norm, rk_20, active, voiced_m))

    def __len__(self) -> int:
        return len(self.items)

    def __getitem__(self, idx: int):
        return self.items[idx]


def collate_batch(batch):
    B = len(batch)
    max_n = max(len(x[0]) for x in batch)
    max_t = max(len(x[2]) for x in batch)

    ids = torch.zeros((B, max_n), dtype=torch.long)
    dur20 = torch.zeros((B, max_n), dtype=torch.long)
    tok_mask = torch.zeros((B, max_n), dtype=torch.bool)

    log2_f0 = torch.zeros((B, max_t), dtype=torch.float32)
    en_norm = torch.zeros((B, max_t), dtype=torch.float32)
    v_even = torch.zeros((B, max_t), dtype=torch.long)
    v_odd = torch.zeros((B, max_t), dtype=torch.long)
    rk_norm = torch.zeros((B, max_t, 20), dtype=torch.float32)
    rk_db = torch.zeros((B, max_t, 20), dtype=torch.float32)
    active = torch.zeros((B, max_t), dtype=torch.float32)
    voiced_m = torch.zeros((B, max_t), dtype=torch.float32)
    frm_mask = torch.zeros((B, max_t), dtype=torch.bool)

    for b, (i_a, d_a, f_a, e_a, ve_a, vo_a, rn_a, rd_a, act_a, vm_a) in enumerate(batch):
        n, t = len(i_a), len(f_a)
        ids[b, :n] = torch.from_numpy(i_a)
        dur20[b, :n] = torch.from_numpy(d_a)
        tok_mask[b, :n] = True
        log2_f0[b, :t] = torch.from_numpy(f_a)
        en_norm[b, :t] = torch.from_numpy(e_a)
        v_even[b, :t] = torch.from_numpy(ve_a)
        v_odd[b, :t] = torch.from_numpy(vo_a)
        rk_norm[b, :t] = torch.from_numpy(rn_a)
        rk_db[b, :t] = torch.from_numpy(rd_a)
        active[b, :t] = torch.from_numpy(act_a)
        voiced_m[b, :t] = torch.from_numpy(vm_a)
        frm_mask[b, :t] = True

    return dict(
        ids=ids, dur20=dur20, tok_mask=tok_mask, log2_f0=log2_f0, en_norm=en_norm,
        v_even=v_even, v_odd=v_odd, rk_norm=rk_norm, rk_db=rk_db,
        active=active, voiced_m=voiced_m, frm_mask=frm_mask,
    )


def compute_loss(logd: torch.Tensor, out: torch.Tensor, batch: dict) -> tuple[torch.Tensor, dict[str, float]]:
    tok_m = batch["tok_mask"].float()
    frm_m = batch["frm_mask"].float()
    n_tok = tok_m.sum().clamp(min=1.0)
    n_frm = frm_m.sum().clamp(min=1.0)

    # 1. Duration loss: per-token log1p(dur) + utterance total-duration consistency
    tgt_logd = torch.log1p(batch["dur20"].float())
    l_dur_tok = (F.smooth_l1_loss(logd, tgt_logd, reduction="none", beta=0.2) * tok_m).sum() / n_tok
    pred_tot = (torch.expm1(logd.clamp(-2.0, 5.0)).clamp(min=0.0) * tok_m).sum(dim=1)
    tgt_tot = (batch["dur20"].float() * tok_m).sum(dim=1)
    l_dur_sum = F.smooth_l1_loss(torch.log1p(pred_tot), torch.log1p(tgt_tot), beta=0.1)
    l_dur = l_dur_tok + 0.5 * l_dur_sum

    # 2. Pitch loss (masked to voiced / MIXED frames)
    pred_f0 = out[:, :, 0]
    vm = batch["voiced_m"] * frm_m
    l_f0 = (F.smooth_l1_loss(pred_f0, batch["log2_f0"], reduction="none", beta=0.05) * vm).sum() / vm.sum().clamp(min=1.0)
    # Temporal smoothness on voiced pitch transitions
    if pred_f0.shape[1] > 1:
        vm_d = vm[:, 1:] * vm[:, :-1]
        l_f0_d = (F.l1_loss(pred_f0[:, 1:] - pred_f0[:, :-1],
                            batch["log2_f0"][:, 1:] - batch["log2_f0"][:, :-1],
                            reduction="none") * vm_d).sum() / vm_d.sum().clamp(min=1.0)
        l_f0 = l_f0 + 0.5 * l_f0_d

    # 3. Frame energy loss
    pred_en = out[:, :, 1]
    l_en = (F.smooth_l1_loss(pred_en, batch["en_norm"], reduction="none", beta=0.1) * frm_m).sum() / n_frm
    if pred_en.shape[1] > 1:
        fm_d = frm_m[:, 1:] * frm_m[:, :-1]
        l_en = l_en + 0.3 * (F.l1_loss(pred_en[:, 1:] - pred_en[:, :-1],
                                       batch["en_norm"][:, 1:] - batch["en_norm"][:, :-1],
                                       reduction="none") * fm_d).sum() / fm_d.sum().clamp(min=1.0)

    # 4. 3-way voicing classification (even & odd half-frames)
    l_ve = (F.cross_entropy(out[:, :, 2:5].reshape(-1, 3), batch["v_even"].reshape(-1), weight=V_WEIGHTS,
                            reduction="none").reshape_as(frm_m) * frm_m).sum() / n_frm
    l_vo = (F.cross_entropy(out[:, :, 5:8].reshape(-1, 3), batch["v_odd"].reshape(-1), weight=V_WEIGHTS,
                            reduction="none").reshape_as(frm_m) * frm_m).sum() / n_frm
    l_v = 0.5 * (l_ve + l_vo)

    # 5. Perceptually weighted rate-K spectral envelope loss (Sotto's exact WPICK formula!)
    pred_rk = out[:, :, 8:28]
    tgt_rk = batch["rk_norm"]
    rk_db = batch["rk_db"]
    mx = rk_db.amax(dim=-1, keepdim=True)
    # sotto.c:568 -> w_k = 10^(0.5 * max(sh[k] - mx, -40) / 20)
    wpick = torch.pow(10.0, 0.5 * (rk_db - mx).clamp(min=-40.0) / 20.0)
    # Upweight active speech frames 4x over silence frames
    act_w = (0.25 + 0.75 * batch["active"]).unsqueeze(-1) * frm_m.unsqueeze(-1)
    w_tot = wpick * act_w
    err_rk = F.smooth_l1_loss(pred_rk, tgt_rk, reduction="none", beta=0.1) + 0.5 * (pred_rk - tgt_rk).pow(2)
    l_rk = (err_rk * w_tot).sum() / w_tot.sum().clamp(min=1.0)

    # Spectral slope (formant curvature) + temporal delta on rk[20]
    l_rk_spec = (F.l1_loss(pred_rk[:, :, 1:] - pred_rk[:, :, :-1],
                           tgt_rk[:, :, 1:] - tgt_rk[:, :, :-1],
                           reduction="none") * act_w).sum() / (act_w.sum().clamp(min=1.0) * 19.0)
    l_rk_time = torch.tensor(0.0, device=out.device)
    if pred_rk.shape[1] > 1:
        act_d = (act_w[:, 1:] * act_w[:, :-1])
        l_rk_time = (F.l1_loss(pred_rk[:, 1:] - pred_rk[:, :-1],
                               tgt_rk[:, 1:] - tgt_rk[:, :-1],
                               reduction="none") * act_d).sum() / (act_d.sum().clamp(min=1.0) * 20.0)
    l_rk_full = l_rk + 0.5 * l_rk_spec + 0.4 * l_rk_time

    loss = 1.0 * l_dur + 1.5 * l_f0 + 1.5 * l_en + 0.6 * l_v + 6.0 * l_rk_full
    metrics = dict(
        loss=float(loss.item()),
        dur=float(l_dur.item()),
        f0=float(l_f0.item()),
        en=float(l_en.item()),
        v=float(l_v.item()),
        rk=float(l_rk.item()),
    )
    return loss, metrics


def run_epoch(model: M.SottoTTS, loader: DataLoader, opt: torch.optim.Optimizer | None):
    training = opt is not None
    model.train(training)
    agg = {}
    n_steps = 0
    for batch in loader:
        with torch.set_grad_enabled(training):
            logd, out, _ = model(batch["ids"], batch["tok_mask"], batch["dur20"], max_frames=batch["log2_f0"].shape[1])
            loss, m = compute_loss(logd, out, batch)
            if training:
                opt.zero_grad(set_to_none=True)
                loss.backward()
                nn.utils.clip_grad_norm_(model.parameters(), 2.0)
                opt.step()
        for k, v in m.items():
            agg[k] = agg.get(k, 0.0) + v
        n_steps += 1
    return {k: v / max(n_steps, 1) for k, v in agg.items()}


class BucketBatchSampler:
    """Groups similar-length utterances to cut padding compute ~40% on CPU."""

    def __init__(self, lengths: list[int], batch_size: int, seed: int = 2026):
        self.lengths = lengths
        self.batch_size = batch_size
        self.rng = np.random.default_rng(seed)

    def __iter__(self):
        n = len(self.lengths)
        # Add small jitter before sorting so bucket boundaries vary every epoch
        order = np.argsort(np.asarray(self.lengths, dtype=np.float64) + self.rng.uniform(-15.0, 15.0, n))
        batches = [order[i : i + self.batch_size].tolist() for i in range(0, n, self.batch_size)]
        self.rng.shuffle(batches)
        for b in batches:
            yield b

    def __len__(self):
        return (len(self.lengths) + self.batch_size - 1) // self.batch_size


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--train", required=True, help="train .npz from extract_kokoro_dataset.py")
    ap.add_argument("--val", required=True, help="val .npz from extract_kokoro_dataset.py")
    ap.add_argument("--preset", choices=sorted(M.PRESETS), default="sweet")
    ap.add_argument("--out", required=True, help="output directory for checkpoints, logs, and .stts blob")
    ap.add_argument("--epochs", type=int, default=200, help="Stage 1 FP32 epochs")
    ap.add_argument("--qat-epochs", type=int, default=40, help="Stage 2 int8/Q8 QAT epochs")
    ap.add_argument("--batch-size", type=int, default=32)
    ap.add_argument("--lr", type=float, default=3e-3)
    ap.add_argument("--qat-lr", type=float, default=5e-4)
    ap.add_argument("--threads", type=int, default=max(1, os.cpu_count() or 1))
    ap.add_argument("--seed", type=int, default=2026)
    ap.add_argument("--resume", help="optional checkpoint .pt to resume from")
    ap.add_argument("--v-weights", type=float, nargs=3, metavar=("UV", "V", "MIXED"),
                    help="voicing-loss class weights, e.g. 1.0 1.0 1.5 if MIXED is under-predicted")
    a = ap.parse_args(argv)
    global V_WEIGHTS
    if a.v_weights:
        V_WEIGHTS = torch.tensor(a.v_weights, dtype=torch.float32)

    torch.set_num_threads(a.threads)
    torch.manual_seed(a.seed)
    np.random.seed(a.seed)

    out_dir = Path(a.out)
    out_dir.mkdir(parents=True, exist_ok=True)

    train_ds = Sotto50FpsDataset(a.train)
    val_ds = Sotto50FpsDataset(a.val)
    train_lens = [len(x[2]) for x in train_ds.items]
    train_ld = DataLoader(train_ds, batch_sampler=BucketBatchSampler(train_lens, a.batch_size, a.seed),
                          collate_fn=collate_batch)
    val_ld = DataLoader(val_ds, batch_size=a.batch_size, shuffle=False, collate_fn=collate_batch)

    cfg = M.PRESETS[a.preset]
    model = M.SottoTTS(cfg)
    if a.resume:
        ck = torch.load(a.resume, map_location="cpu", weights_only=False)
        model.load_state_dict(ck["state_dict"])

    n_params = model.count_params()
    print(f"SottoTTS preset={cfg.name} params={n_params:,} (d={cfg.d}, tok={cfg.n_tok}, frm={cfg.n_frm}) "
          f"| train={len(train_ds)} val={len(val_ds)} | threads={a.threads}", flush=True)

    history = []

    def train_stage(stage_name: str, n_epochs: int, lr: float, qat: bool):
        if n_epochs <= 0:
            return
        model.enable_qat(qat)
        opt = torch.optim.AdamW(model.parameters(), lr=lr, weight_decay=1e-4)
        sched = torch.optim.lr_scheduler.CosineAnnealingLR(opt, T_max=n_epochs, eta_min=lr * 0.03)
        best_val = float("inf")
        t_start = time.time()
        for ep in range(1, n_epochs + 1):
            t0 = time.time()
            tr = run_epoch(model, train_ld, opt)
            va = run_epoch(model, val_ld, None)
            sched.step()
            dt = time.time() - t0
            history.append(dict(stage=stage_name, epoch=ep, train=tr, val=va, sec=round(dt, 2)))
            improved = va["loss"] < best_val
            if improved:
                best_val = va["loss"]
                torch.save(
                    dict(cfg=cfg.__dict__, state_dict=model.state_dict(), stage=stage_name, epoch=ep, val=va),
                    out_dir / f"best_{stage_name}.pt",
                )
            if ep == 1 or ep % 10 == 0 or ep == n_epochs or improved:
                star = "*" if improved else " "
                print(
                    f"[{stage_name:4s} {ep:3d}/{n_epochs}] {star} "
                    f"tr={tr['loss']:.4f} va={va['loss']:.4f} "
                    f"(rk={va['rk']:.4f} f0={va['f0']:.4f} en={va['en']:.4f} v={va['v']:.3f} dur={va['dur']:.4f}) "
                    f"{dt:.1f}s",
                    flush=True,
                )
        print(f"Stage {stage_name} done in {(time.time() - t_start)/60:.1f} min | best val={best_val:.4f}", flush=True)
        # Reload best weights before moving on / exporting
        best_ck = torch.load(out_dir / f"best_{stage_name}.pt", map_location="cpu", weights_only=False)
        model.load_state_dict(best_ck["state_dict"])

    train_stage("fp32", a.epochs, a.lr, qat=False)
    train_stage("qat", a.qat_epochs, a.qat_lr, qat=True)

    blob = M.export_stts(model)
    stts_path = out_dir / f"{cfg.name}.stts"
    stts_path.write_bytes(blob)
    (out_dir / "history.json").write_text(json.dumps(history, indent=2))
    print(f"Exported {stts_path}: {len(blob):,} bytes ({n_params:,} params, CRC-32 verified)", flush=True)


if __name__ == "__main__":
    main()
