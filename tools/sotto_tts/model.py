"""SottoTTS (Path B): tiny 50 fps ConvNeXt-1D acoustic predictor targeting Sotto's
fixed-point synth_pair() directly.

Designed for Baofeng UV-K6 (Cortex-M0, 96 MHz, no FPU) and TYT MD-UV380 (Cortex-M4F):
  - Compact 64-symbol English phoneme vocabulary (phonemes.py)
  - RMSNorm (no mean subtraction; reuses Sotto's fx_log2/fx_exp2 on MCU)
  - HardSwish activation: x * clamp(x + 3, 0, 6) / 6 (4 integer ops, zero libm/LUTs)
  - 50 fps (20 ms synth_pair) head: 28 outputs = [log2_f0, en_norm, v_even(3), v_odd(3), rk(20)]
  - Built-in symmetric int8 weight + int16 activation QAT fake-quantization
  - STTS binary blob export (CRC-32 checked) + pure-NumPy int8 reference forward pass.

SPDX-License-Identifier: MIT
"""
from __future__ import annotations

import math
import struct
import zlib
from dataclasses import dataclass

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

STTS_MAGIC = b"STTS"
STTS_VERSION = 1
STTS_N_OUT = 28  # log2_f0(1) + en_norm(1) + v_even(3) + v_odd(3) + rk(20)

# Fixed normalization constants shared between training, STTS export, and C99 runtime
F0_REF_HZ = 150.0
EN_MEAN_DB = 50.0
EN_SCALE_DB = 30.0
RK_SCALE_DB = 20.0


@dataclass(frozen=True)
class SottoTTSConfig:
    name: str
    vocab: int = 64
    e: int = 12
    d: int = 32
    n_tok: int = 3
    n_frm: int = 3
    kern: int = 5
    mult: int = 1
    n_out: int = STTS_N_OUT
    fps: int = 50


PRESETS: dict[str, SottoTTSConfig] = {
    "micro": SottoTTSConfig(name="micro", vocab=64, e=12, d=24, n_tok=2, n_frm=2, kern=5, mult=1),
    "sweet": SottoTTSConfig(name="sweet", vocab=64, e=12, d=32, n_tok=3, n_frm=3, kern=5, mult=1),
    "rich": SottoTTSConfig(name="rich", vocab=64, e=16, d=40, n_tok=3, n_frm=3, kern=5, mult=1),
}


def fake_quant_sym_int8(x: torch.Tensor) -> torch.Tensor:
    """Per-tensor symmetric int8 straight-through fake quantization [-127, 127]."""
    scale = x.detach().abs().amax().clamp(min=1e-6) / 127.0
    q = torch.round(x / scale).clamp(-127.0, 127.0) * scale
    return x + (q - x).detach()


def fake_quant_act_q8(x: torch.Tensor) -> torch.Tensor:
    """Fixed Q8 int16 activation quantization (step = 1/256, range [-127.996, 127.996])."""
    q = torch.round(x * 256.0).clamp(-32767.0, 32767.0) / 256.0
    return x + (q - x).detach()


class QLinear(nn.Linear):
    def __init__(self, in_features: int, out_features: int, bias: bool = True):
        super().__init__(in_features, out_features, bias=bias)
        self.qat = False

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        if self.qat:
            w = fake_quant_sym_int8(self.weight)
            b = fake_quant_act_q8(self.bias) if self.bias is not None else None
            return fake_quant_act_q8(F.linear(fake_quant_act_q8(x), w, b))
        return F.linear(x, self.weight, self.bias)


class QDepthwiseConv1d(nn.Module):
    def __init__(self, d: int, kern: int):
        super().__init__()
        self.d = d
        self.kern = kern
        self.weight = nn.Parameter(torch.empty(d, 1, kern))
        self.bias = nn.Parameter(torch.zeros(d))
        nn.init.kaiming_uniform_(self.weight, a=math.sqrt(5))
        self.qat = False

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        # x: [B, T, d]
        xt = x.transpose(1, 2)
        if self.qat:
            w = fake_quant_sym_int8(self.weight)
            b = fake_quant_act_q8(self.bias)
            y = F.conv1d(fake_quant_act_q8(xt), w, b, padding=self.kern // 2, groups=self.d)
            return fake_quant_act_q8(y.transpose(1, 2))
        y = F.conv1d(xt, self.weight, self.bias, padding=self.kern // 2, groups=self.d)
        return y.transpose(1, 2)


class RMSNorm(nn.Module):
    def __init__(self, d: int, eps: float = 1e-5):
        super().__init__()
        self.weight = nn.Parameter(torch.ones(d))
        self.eps = eps
        self.qat = False

    def forward(self, x: torch.Tensor) -> torch.Tensor:
        rms = torch.rsqrt(x.pow(2).mean(dim=-1, keepdim=True) + self.eps)
        w = fake_quant_sym_int8(self.weight) if self.qat else self.weight
        y = x * rms * w
        return fake_quant_act_q8(y) if self.qat else y


class ConvNeXt1DBlock(nn.Module):
    def __init__(self, d: int, kern: int, mult: int):
        super().__init__()
        dm = d * mult
        self.dw = QDepthwiseConv1d(d, kern)
        self.norm = RMSNorm(d)
        self.p1 = QLinear(d, dm)
        self.p2 = QLinear(dm, d)
        self.gamma = nn.Parameter(torch.full((d,), 0.1))
        self.qat = False

    def forward(self, x: torch.Tensor, mask: torch.Tensor | None = None) -> torch.Tensor:
        # mask: [B, T, 1] float (1 for valid, 0 for pad)
        if mask is not None:
            x_in = x * mask
        else:
            x_in = x
        y = self.dw(x_in)
        y = self.norm(y)
        h = F.hardswish(self.p1(y))
        if self.qat:
            h = fake_quant_act_q8(h)
        o = self.p2(h)
        g = fake_quant_sym_int8(self.gamma) if self.qat else self.gamma
        out = x + o * g
        if self.qat:
            out = fake_quant_act_q8(out)
        if mask is not None:
            out = out * mask
        return out


class SottoTTS(nn.Module):
    """Tiny 50 fps neural acoustic predictor driving Sotto's synth_pair() directly."""

    def __init__(self, cfg: SottoTTSConfig):
        super().__init__()
        self.cfg = cfg
        self.emb = nn.Embedding(cfg.vocab, cfg.e)
        nn.init.normal_(self.emb.weight, std=0.2)
        self.proj = QLinear(cfg.e, cfg.d)
        self.tok = nn.ModuleList([ConvNeXt1DBlock(cfg.d, cfg.kern, cfg.mult) for _ in range(cfg.n_tok)])
        self.dur = QLinear(cfg.d, 1)
        self.pos = QLinear(3, cfg.d)
        self.frm = nn.ModuleList([ConvNeXt1DBlock(cfg.d, cfg.kern, cfg.mult) for _ in range(cfg.n_frm)])
        self.head = QLinear(cfg.d, cfg.n_out)
        self.qat = False

    def enable_qat(self, enabled: bool = True):
        self.qat = enabled
        for m in self.modules():
            if hasattr(m, "qat") and m is not self:
                m.qat = enabled

    def count_params(self) -> int:
        return sum(p.numel() for p in self.parameters())

    def encode_tokens(self, ids: torch.Tensor, tok_mask: torch.Tensor) -> tuple[torch.Tensor, torch.Tensor]:
        # ids: [B, N], tok_mask: [B, N] bool
        ew = fake_quant_sym_int8(self.emb.weight) if self.qat else self.emb.weight
        x = F.embedding(ids, ew)
        x = self.proj(x)
        m = tok_mask.unsqueeze(-1).float()
        x = x * m
        for blk in self.tok:
            x = blk(x, m)
        logd = self.dur(x).squeeze(-1)  # predicts log1p(dur_20ms)
        return x, logd

    def expand_and_decode(
        self,
        tok_x: torch.Tensor,
        dur_20ms: torch.Tensor,
        tok_mask: torch.Tensor,
        max_frames: int | None = None,
    ) -> tuple[torch.Tensor, torch.Tensor]:
        """Expand token states [B, N, d] using integer durations [B, N] -> [B, T, n_out]."""
        B, N, d = tok_x.shape
        device = tok_x.device
        dur_eff = (dur_20ms * tok_mask.long()).clamp(min=0)
        totals = dur_eff.sum(dim=1)
        T = int(max_frames if max_frames is not None else totals.max().item())
        T = max(T, 1)

        frm_x = tok_x.new_zeros((B, T, d))
        pos_feat = tok_x.new_zeros((B, T, 3))
        frm_mask = torch.zeros((B, T), dtype=torch.bool, device=device)

        for b in range(B):
            t = 0
            n_valid = int(tok_mask[b].sum().item())
            d_list = dur_eff[b, :n_valid].tolist()
            for i, D in enumerate(d_list):
                if D <= 0:
                    continue
                end = min(t + D, T)
                span = end - t
                if span <= 0:
                    break
                frm_x[b, t:end] = tok_x[b, i]
                pp = torch.arange(span, device=device, dtype=tok_x.dtype)
                a = (pp + 0.5) / float(D)
                lg = math.log(float(D)) / 3.0
                pos_feat[b, t:end, 0] = a
                pos_feat[b, t:end, 1] = 1.0 - a
                pos_feat[b, t:end, 2] = lg
                frm_mask[b, t:end] = True
                t = end

        h = frm_x + self.pos(pos_feat)
        if self.qat:
            h = fake_quant_act_q8(h)
        fm = frm_mask.unsqueeze(-1).float()
        h = h * fm
        for blk in self.frm:
            h = blk(h, fm)
        out = self.head(h) * fm
        return out, frm_mask

    def forward(
        self,
        ids: torch.Tensor,
        tok_mask: torch.Tensor,
        dur_20ms: torch.Tensor,
        max_frames: int | None = None,
    ) -> tuple[torch.Tensor, torch.Tensor, torch.Tensor]:
        tok_x, logd = self.encode_tokens(ids, tok_mask)
        out, frm_mask = self.expand_and_decode(tok_x, dur_20ms, tok_mask, max_frames=max_frames)
        return logd, out, frm_mask

    @torch.no_grad()
    def infer(self, ids: list[int], length_scale: float = 1.0) -> tuple[np.ndarray, np.ndarray]:
        """Single-utterance inference -> (dur_20ms [N], out [T, 28])."""
        device = next(self.parameters()).device
        t_ids = torch.tensor([ids], dtype=torch.long, device=device)
        t_mask = torch.ones_like(t_ids, dtype=torch.bool)
        tok_x, logd = self.encode_tokens(t_ids, t_mask)
        dur_f = torch.expm1(logd[0]).clamp(min=0.0) * length_scale
        # Keep BOS/EOS pauses allowed to be >=1, all speech tokens >=1
        dur_i = torch.round(dur_f).clamp(min=1.0).long()
        out, _ = self.expand_and_decode(tok_x, dur_i.unsqueeze(0), t_mask)
        return dur_i.cpu().numpy(), out[0].cpu().numpy()


def _quant_tensor_i8(t: torch.Tensor) -> tuple[np.ndarray, float]:
    arr = t.detach().cpu().float().numpy()
    scale = float(max(np.max(np.abs(arr)), 1e-6) / 127.0)
    q = np.clip(np.round(arr / scale), -127, 127).astype(np.int8)
    return q, scale


def _quant_bias_q8(t: torch.Tensor) -> np.ndarray:
    arr = t.detach().cpu().float().numpy()
    return np.clip(np.round(arr * 256.0), -32767, 32767).astype(np.int16)


def export_stts(model: SottoTTS) -> bytes:
    """Export SottoTTS to compact CRC-32-checked STTS binary blob (int8 weights + int16 Q8 biases).

    Layout:
      - 32-byte header:
          magic[4] = "STTS"
          ver (u16), hdr_bytes (u16=32)
          vocab, e, d, n_tok, n_frm, kern, mult, n_out, fps, flags (10 x u16)
          payload_bytes (u32)
      - Payload: fixed deterministic sequence of tensors (each int8 tensor prefixed by f32 scale;
        each bias stored as int16 Q8)
      - Trailer: payload CRC-32 (u32), header+payload CRC-32 (u32)
    """
    cfg = model.cfg
    payload = bytearray()

    def put_i8(t: torch.Tensor):
        q, sc = _quant_tensor_i8(t)
        payload.extend(struct.pack("<f", sc))
        payload.extend(q.tobytes())

    def put_b16(t: torch.Tensor):
        payload.extend(_quant_bias_q8(t).tobytes())

    put_i8(model.emb.weight)
    put_i8(model.proj.weight)
    put_b16(model.proj.bias)

    for grp in (model.tok, model.frm):
        for blk in grp:
            put_i8(blk.dw.weight.squeeze(1))  # [d, kern]
            put_b16(blk.dw.bias)
            put_i8(blk.norm.weight)
            put_i8(blk.p1.weight)
            put_b16(blk.p1.bias)
            put_i8(blk.p2.weight)
            put_b16(blk.p2.bias)
            put_i8(blk.gamma)

    put_i8(model.dur.weight)
    put_b16(model.dur.bias)
    put_i8(model.pos.weight)
    put_b16(model.pos.bias)
    put_i8(model.head.weight)
    put_b16(model.head.bias)

    hdr = struct.pack(
        "<4s12HI",
        STTS_MAGIC,
        STTS_VERSION,
        32,
        cfg.vocab,
        cfg.e,
        cfg.d,
        cfg.n_tok,
        cfg.n_frm,
        cfg.kern,
        cfg.mult,
        cfg.n_out,
        cfg.fps,
        0,
        len(payload),
    )
    assert len(hdr) == 32
    crc_pay = zlib.crc32(payload) & 0xFFFFFFFF
    crc_all = zlib.crc32(hdr + payload) & 0xFFFFFFFF
    return hdr + bytes(payload) + struct.pack("<II", crc_pay, crc_all)


def load_stts(blob: bytes) -> tuple[SottoTTSConfig, dict]:
    """Load and CRC-verify an STTS binary blob into dequantized float32 weights for NumPy reference."""
    if len(blob) < 40 or blob[:4] != STTS_MAGIC:
        raise ValueError("not an STTS blob")
    fields = struct.unpack_from("<4s12HI", blob, 0)
    _, ver, hdr_bytes, vocab, e, d, n_tok, n_frm, kern, mult, n_out, fps, _flags, pay_len = fields
    if ver != STTS_VERSION or hdr_bytes != 32 or len(blob) != 32 + pay_len + 8:
        raise ValueError("STTS header/size mismatch")
    payload = blob[32 : 32 + pay_len]
    crc_pay, crc_all = struct.unpack_from("<II", blob, 32 + pay_len)
    if (zlib.crc32(payload) & 0xFFFFFFFF) != crc_pay or (zlib.crc32(blob[: 32 + pay_len]) & 0xFFFFFFFF) != crc_all:
        raise ValueError("STTS CRC-32 mismatch")

    pos = 0

    def get_i8(shape):
        nonlocal pos
        (sc,) = struct.unpack_from("<f", payload, pos)
        pos += 4
        n = int(np.prod(shape))
        arr = np.frombuffer(payload, dtype=np.int8, count=n, offset=pos).reshape(shape).astype(np.float32) * sc
        pos += n
        return arr

    def get_b16(n):
        nonlocal pos
        arr = np.frombuffer(payload, dtype="<i2", count=n, offset=pos).astype(np.float32) / 256.0
        pos += 2 * n
        return arr

    dm = d * mult
    w = {}
    w["emb"] = get_i8((vocab, e))
    w["proj_w"] = get_i8((d, e))
    w["proj_b"] = get_b16(d)
    for gname, nb in (("tok", n_tok), ("frm", n_frm)):
        blks = []
        for _ in range(nb):
            blks.append(dict(
                dw_w=get_i8((d, kern)),
                dw_b=get_b16(d),
                norm_w=get_i8((d,)),
                p1_w=get_i8((dm, d)),
                p1_b=get_b16(dm),
                p2_w=get_i8((d, dm)),
                p2_b=get_b16(d),
                gamma=get_i8((d,)),
            ))
        w[gname] = blks
    w["dur_w"] = get_i8((1, d))
    w["dur_b"] = get_b16(1)
    w["pos_w"] = get_i8((d, 3))
    w["pos_b"] = get_b16(d)
    w["head_w"] = get_i8((n_out, d))
    w["head_b"] = get_b16(n_out)
    assert pos == len(payload), f"STTS trailing bytes: {pos} != {len(payload)}"
    cfg = SottoTTSConfig(name="stts", vocab=vocab, e=e, d=d, n_tok=n_tok, n_frm=n_frm,
                         kern=kern, mult=mult, n_out=n_out, fps=fps)
    return cfg, w


def _q8(x: np.ndarray) -> np.ndarray:
    return np.clip(np.round(x * 256.0), -32767.0, 32767.0).astype(np.float32) / 256.0


def _hardswish(x: np.ndarray) -> np.ndarray:
    return x * np.clip(x + 3.0, 0.0, 6.0) / 6.0


def _block_np(x: np.ndarray, blk: dict, q8_act: bool = True) -> np.ndarray:
    # x: [T, d]
    T, d = x.shape
    kern = blk["dw_w"].shape[1]
    half = kern // 2
    xp = np.pad(x, ((half, half), (0, 0)))
    y = np.zeros_like(x)
    for k in range(kern):
        y += xp[k : k + T] * blk["dw_w"][:, k]
    y += blk["dw_b"]
    if q8_act:
        y = _q8(y)
    rms = 1.0 / np.sqrt(np.mean(y * y, axis=-1, keepdims=True) + 1e-5)
    y = y * rms * blk["norm_w"]
    if q8_act:
        y = _q8(y)
    h = _hardswish(y @ blk["p1_w"].T + blk["p1_b"])
    if q8_act:
        h = _q8(h)
    o = h @ blk["p2_w"].T + blk["p2_b"]
    out = x + o * blk["gamma"]
    return _q8(out) if q8_act else out


def infer_stts_np(blob: bytes, ids: list[int], length_scale: float = 1.0) -> tuple[np.ndarray, np.ndarray]:
    """Pure-NumPy int8-weight / Q8-activation reference inference matching our future C99 runtime."""
    cfg, w = load_stts(blob)
    x = _q8(w["emb"][np.asarray(ids, dtype=np.int64)] @ w["proj_w"].T + w["proj_b"])
    for blk in w["tok"]:
        x = _block_np(x, blk, q8_act=True)
    logd = (x @ w["dur_w"].T + w["dur_b"]).reshape(-1)
    dur = np.maximum(1, np.round(np.expm1(logd) * length_scale)).astype(np.int32)
    T = int(dur.sum())
    frm = np.zeros((T, cfg.d), dtype=np.float32)
    pf = np.zeros((T, 3), dtype=np.float32)
    t = 0
    for i, D in enumerate(dur.tolist()):
        frm[t : t + D] = x[i]
        a = (np.arange(D, dtype=np.float32) + 0.5) / float(D)
        pf[t : t + D, 0] = a
        pf[t : t + D, 1] = 1.0 - a
        pf[t : t + D, 2] = math.log(float(D)) / 3.0
        t += D
    h = _q8(frm + (pf @ w["pos_w"].T + w["pos_b"]))
    for blk in w["frm"]:
        h = _block_np(h, blk, q8_act=True)
    out = _q8(h @ w["head_w"].T + w["head_b"])
    return dur, out


def head_to_sfrm10ms(out_50fps: np.ndarray) -> np.ndarray:
    """Convert 50 fps head predictions [T20, 28] into 10 ms sfrm_t array [2*T20] for sotto_synth_oracle."""
    T20 = len(out_50fps)
    sfrm_dtype = np.dtype([("f0_hz", "<f4"), ("en_db", "<f4"), ("v", "<i4"), ("rk", "<f4", (20,))])
    sfrm = np.zeros(2 * T20, dtype=sfrm_dtype)
    f0 = np.clip(F0_REF_HZ * np.exp2(np.clip(out_50fps[:, 0], -2.0, 2.0)), 50.0, 500.0)
    en = np.clip(out_50fps[:, 1] * EN_SCALE_DB + EN_MEAN_DB, -60.0, 86.0)
    v_even = np.argmax(out_50fps[:, 2:5], axis=-1).astype(np.int32)
    v_odd = np.argmax(out_50fps[:, 5:8], axis=-1).astype(np.int32)
    rk = out_50fps[:, 8:28] * RK_SCALE_DB
    rk = rk - rk.mean(axis=-1, keepdims=True)
    # Fill even and odd slots (sotto_synth_oracle --mode 50fps-uv50 reads even rk/en/f0 + v_even/v_odd)
    sfrm["f0_hz"][0::2] = f0
    sfrm["f0_hz"][1::2] = f0
    sfrm["en_db"][0::2] = en
    sfrm["en_db"][1::2] = en
    sfrm["v"][0::2] = v_even
    sfrm["v"][1::2] = v_odd
    sfrm["rk"][0::2] = rk
    sfrm["rk"][1::2] = rk
    return sfrm
