#!/usr/bin/env python3
"""Digital Fast-Scan Amateur TV (DATV-OFDM) for the bench Pluto and UV-5R Mini JL_FFT hardware
demodulator (docs/uv5rmini-fstv-plan.md, Section 10). Numpy only.

Waveform matched 1:1 to the Mini's 6.000 MS/s 13 cm tap and 512-point hardware JL_FFT (0x102000):
  - Pluto TX: 3.000 MS/s, N=256 IFFT, CP=32 -> 288 samples/symbol (96.000 us), df = 11,718.75 Hz
  - Mini RX:  6.000 MS/s, N=512 JL_FFT, CP=64 -> 576 samples/symbol (96.000 us), df = 11,718.75 Hz
    With the Mini LO 1.500 MHz under the carrier, the OFDM center lands at exact bin +128 of the
    512-pt hardware FFT (zero software mixer, DC bin 0 and mirror bin 384 orthogonally separated).
  - Active subcarriers: 192 (sc in -96..-1, +1..+96; +-1.125 MHz BW): 16 comb pilots + 176 QPSK
    data subcarriers (352 raw bits/symbol).
  - Packet: 14 symbols (STF + LTF + 12 QPSK data = 4,032 TX samples = 1.344 ms):
    carries 262 net bytes (4-byte header + 32 x 8-byte 4-color DXT1 4x4 RGB565 blocks for one
    full-width 128x4 strip + CRC-16/CCITT), protected by rate-1/2 Extended Golay (24,12) FEC
    (175 codewords = 4,200 coded bits, interleaved across all 12 symbols and 176 subcarriers).
  - Frame: 30 strips (128x120 full 16-bit color) = 40.32 ms on air (24.8 frames/s).

AG7EW is in the card itself, and burnt into every clip frame (bottom left), alongside the MCW ID
before and after (pluto_bench.py datv).
SPDX-License-Identifier: MIT
"""
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pluto_fstv as fc  # noqa: E402

FS_TX = 3_000_000
N_TX = 256
CP_TX = 32
SYM_TX = N_TX + CP_TX                     # 288 samples = 96.000 us
N_DATA_SYMS = 12
PKT_SYMS = 2 + N_DATA_SYMS                # 14 symbols (STF + LTF + 12 data)
PKT_TX_SAMPLES = PKT_SYMS * SYM_TX        # 4,032 samples = 1.344 ms
HALF_BW = 1_300_000                       # occupied +-1.125 MHz, stays well inside +-1.3 MHz
CHECK_IF = 0                              # DC subcarrier (sc=0) is nulled, so RX can sit on carrier

SC_MAX = 96
ACTIVE_SC = tuple(k for k in range(-SC_MAX, SC_MAX + 1) if k != 0)   # 192 subcarriers
PILOT_SC = tuple(range(-90, 91, 12))                                  # 16 comb pilots
_PILOT_SET = set(PILOT_SC)
DATA_SC = tuple(k for k in ACTIVE_SC if k not in _PILOT_SET)          # 176 data subcarriers
STF_SC = tuple(k for k in ACTIVE_SC if (k & 1) == 0)                  # 96 even subcarriers

SEED_STF = 0x5A3C9617
SEED_LTF = 0x13579BDF
SEED_PILOT = 0x2468ACE1

PKT_MAGIC = (0xD7, 0xA5)
STRIPS_PER_FRAME = fc.H // 4              # 30 strips of 128 x 4 pixels
BLOCKS_PER_STRIP = fc.W // 4              # 32 DXT1 4x4 blocks per strip
PKT_PAYLOAD_BYTES = BLOCKS_PER_STRIP * 8  # 256 bytes
PKT_BYTES = 4 + PKT_PAYLOAD_BYTES + 2     # 262 bytes (magic[2], strip_y, frame_id, dxt1[256], crc16[2])
GOLAY_WORDS = (PKT_BYTES * 8 + 11) // 12  # 175 codewords = 2,100 data bits -> 4,200 coded bits
CODED_BITS = N_DATA_SYMS * len(DATA_SC) * 2   # 4,224 raw QPSK bit slots (24 trailing pad bits)
CLIP_RMS = 2.0                            # the packet clipped at this x its RMS, then scaled to unit peak:
#                                           2.0 (6 dB PAPR) carries ~3.9 dB more power than 3.2 at the same
#                                           DAC peak; at a fixed peak SNR of 15 dB the reference receiver goes
#                                           from 0 to 19 of 32 strips (mini-13cm-vid-d2a: the Mini saw only
#                                           ~8 dB a subcarrier at gain 0 with 3.2)
INTERLEAVE_MUL = 97                       # coded bit k -> slot k * 97 mod 4,224 (gcd 1): sym = slot % 12,
#                                           bit = slot // 12, so a codeword's 24 bits ride 24 subcarriers

# Verified symmetric self-dual Extended Golay (24, 12) parity matrix (d_min = 8)
GOLAY_B = (
    0xDC5, 0xEE2, 0xB71, 0xDB8, 0xADC, 0x96E,
    0x8B7, 0xC5B, 0xE2D, 0xF16, 0xB8B, 0x7FF,
)


def pn_bpsk(seed, n):
    """deterministic +-1 sequence matching datv_core.h's LCG bit-for-bit"""
    s = seed & 0xFFFFFFFF
    out = np.empty(n, np.float64)
    for i in range(n):
        s = (s * 1664525 + 1013904223) & 0xFFFFFFFF
        out[i] = -1.0 if (s & 0x80000000) else 1.0
    return out


STF_PN = pn_bpsk(SEED_STF, len(STF_SC))
LTF_PN = pn_bpsk(SEED_LTF, len(ACTIVE_SC))
PILOT_PN = pn_bpsk(SEED_PILOT, len(PILOT_SC))

_DATA_BINS_TX = np.array([k & (N_TX - 1) for k in DATA_SC], dtype=int)
_PILOT_BINS_TX = np.array([k & (N_TX - 1) for k in PILOT_SC], dtype=int)
_ACTIVE_BINS_TX = np.array([k & (N_TX - 1) for k in ACTIVE_SC], dtype=int)
_STF_BINS_TX = np.array([k & (N_TX - 1) for k in STF_SC], dtype=int)


def crc16_ccitt(data):
    """CRC-16/CCITT (poly 0x1021, init 0xFFFF)"""
    crc = 0xFFFF
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
    return crc


def _golay_parity(x):
    p = 0
    for i in range(12):
        if (x >> i) & 1:
            p ^= GOLAY_B[i]
    return p


_GOLAY_PARITY_LUT = np.array([_golay_parity(x) for x in range(4096)], dtype=np.uint16)


def golay_encode_packet(pkt_bytes):
    """262 bytes -> 4,224 coded bits (uint8 0/1), systematic Extended Golay (24, 12)"""
    assert len(pkt_bytes) == PKT_BYTES
    # Unpack bytes LSB-first into 2,100 data bits (2,096 + 4 zero pad bits)
    b = np.frombuffer(pkt_bytes, dtype=np.uint8)
    raw_bits = np.unpackbits(b, bitorder="little")
    padded = np.zeros(GOLAY_WORDS * 12, dtype=np.uint8)
    padded[:len(raw_bits)] = raw_bits
    w12 = padded.reshape(GOLAY_WORDS, 12)
    weights = (1 << np.arange(12, dtype=np.uint32))
    d = (w12.astype(np.uint32) * weights).sum(axis=1)
    p = _GOLAY_PARITY_LUT[d].astype(np.uint32)
    cw24 = d | (p << 12)
    bits24 = ((cw24[:, None] >> np.arange(24, dtype=np.uint32)) & 1).astype(np.uint8).ravel()
    out = np.zeros(CODED_BITS, dtype=np.uint8)
    out[:len(bits24)] = bits24
    return out


def golay_decode_12(d, p):
    """correct up to 3 bit errors in a 24-bit codeword (d low 12, p high 12); -1 if uncorrectable"""
    s = p ^ int(_GOLAY_PARITY_LUT[d])
    if s.bit_count() <= 3:
        return d
    for i in range(12):
        if (s ^ GOLAY_B[i]).bit_count() <= 2:
            return d ^ (1 << i)
    sb = int(_GOLAY_PARITY_LUT[s])
    if sb.bit_count() <= 3:
        return d ^ sb
    for i in range(12):
        if (sb ^ GOLAY_B[i]).bit_count() <= 2:
            return d ^ sb ^ GOLAY_B[i]
    return -1


def golay_decode_packet(coded_bits):
    """4,224 coded bits (uint8 0/1) -> (262 bytes, uncorrectable_codewords)"""
    bits24 = np.asarray(coded_bits[:GOLAY_WORDS * 24], dtype=np.uint8).reshape(GOLAY_WORDS, 24)
    w12 = (1 << np.arange(12, dtype=np.uint32))
    ds = (bits24[:, :12].astype(np.uint32) * w12).sum(axis=1)
    ps = (bits24[:, 12:].astype(np.uint32) * w12).sum(axis=1)
    out_bits = np.zeros(GOLAY_WORDS * 12, dtype=np.uint8)
    bad = 0
    for idx in range(GOLAY_WORDS):
        dec = golay_decode_12(int(ds[idx]), int(ps[idx]))
        if dec < 0:
            bad += 1
            dec = int(ds[idx])
        for b in range(12):
            out_bits[idx * 12 + b] = (dec >> b) & 1
    pkt = np.packbits(out_bits[:PKT_BYTES * 8], bitorder="little").tobytes()
    return pkt, bad


def _interleave_map():
    """k in 0..4223 -> (sym in 0..11, bit_pos in 0..351)"""
    slot = (np.arange(CODED_BITS, dtype=int) * INTERLEAVE_MUL) % CODED_BITS
    sym = slot % N_DATA_SYMS
    pos = slot // N_DATA_SYMS
    return sym, pos


_IL_SYM, _IL_POS = _interleave_map()


def rgb888_to_rgb565(rgb):
    r = (rgb[..., 0].astype(np.uint16) >> 3) & 0x1F
    g = (rgb[..., 1].astype(np.uint16) >> 2) & 0x3F
    b = (rgb[..., 2].astype(np.uint16) >> 3) & 0x1F
    return (r << 11) | (g << 5) | b


def rgb565_to_rgb888(c):
    c = np.asarray(c, np.uint16)
    r5 = (c >> 11) & 0x1F
    g6 = (c >> 5) & 0x3F
    b5 = c & 0x1F
    r = (r5 << 3) | (r5 >> 2)
    g = (g6 << 2) | (g6 >> 4)
    b = (b5 << 3) | (b5 >> 2)
    return np.stack([r, g, b], axis=-1).astype(np.uint8)


_DXT1_W = np.array([[1.0, 0.0], [0.0, 1.0], [2 / 3, 1 / 3], [1 / 3, 2 / 3]])   # palette i = w0 p0 + w1 p1


def _dxt1_q565(rgb):
    """float RGB endpoints -> RGB565 codes"""
    return rgb888_to_rgb565(np.clip(np.rint(rgb), 0, 255).astype(np.uint8))


def _dxt1_assign(blk, c0, c1):
    """each pixel's nearest of the 4 colors the Mini will draw from (c0, c1): (indices, block SSE)"""
    p0 = rgb565_to_rgb888(c0).astype(np.int32)
    p1 = rgb565_to_rgb888(c1).astype(np.int32)
    pal = np.stack([p0, p1, (2 * p0 + p1 + 1) // 3, (p0 + 2 * p1 + 1) // 3], axis=-2)   # (..., 4, 3)
    d = ((blk[..., :, None, :] - pal[..., None, :, :]) ** 2).sum(-1)                   # (..., 16, 4)
    idx = d.argmin(-1)
    return idx, np.take_along_axis(d, idx[..., None], -1)[..., 0].sum(-1)


def _dxt1_refit(blk, idx):
    """least-squares endpoints for fixed indices (the 4 colors are fixed blends of the 2 ends)"""
    w = _DXT1_W[idx]                                                      # (..., 16, 2)
    a = np.einsum("...ki,...kj->...ij", w, w) + 1e-6 * np.eye(2)
    b = np.einsum("...ki,...kc->...ic", w, blk.astype(np.float64))
    p = np.linalg.solve(a, b)                                             # (..., 2, 3)
    return p[..., 0, :], p[..., 1, :]


def dxt1_encode_frame(frame, refits=2):
    """120 x 128 [x 3] uint8 -> 30 strips x 256 bytes (32 blocks of 8-byte 4-color DXT1 RGB565).
    Each 4x4 block tries two endpoint pairs, the brightest/darkest pixel by BT.601 luminance and the
    ends of the block's principal colour axis, refits each by least squares on the colours the
    Mini actually draws (RGB565 and its integer 1/3 blends) `refits` times, and keeps the pair with
    the least squared error. About +2.3..+4 dB PSNR over luminance ends alone (card 24.6 -> 28.8
    dB, cartoon frames ~30.2 -> ~32.7 dB), ~25 ms a frame; the Mini's decoder is unchanged."""
    f = np.asarray(frame, np.uint8)
    if f.ndim == 2:
        f = np.repeat(f[:, :, None], 3, axis=2)
    assert f.shape == (fc.H, fc.W, 3), f"expected ({fc.H}, {fc.W}, 3), got {f.shape}"
    blk = f.reshape(STRIPS_PER_FRAME, 4, BLOCKS_PER_STRIP, 4, 3).transpose(0, 2, 1, 3, 4).reshape(
        STRIPS_PER_FRAME, BLOCKS_PER_STRIP, 16, 3).astype(np.int32)

    def pick(i):
        return np.take_along_axis(blk, i[..., None, None], -2)[..., 0, :]

    luma = 77 * blk[..., 0] + 150 * blk[..., 1] + 29 * blk[..., 2]
    mean = blk.mean(-2, keepdims=True)
    x = blk - mean
    cov = np.einsum("...ki,...kj->...ij", x, x)
    v = np.ones(cov.shape[:-1])
    for _ in range(8):                                                    # power iteration: main axis
        v = np.einsum("...ij,...j->...i", cov, v)
        v /= np.linalg.norm(v, axis=-1, keepdims=True) + 1e-9
    t = np.einsum("...ki,...i->...k", x, v)
    cands = ((pick(luma.argmax(-1)), pick(luma.argmin(-1))),
             (mean[..., 0, :] + t.max(-1)[..., None] * v, mean[..., 0, :] + t.min(-1)[..., None] * v))
    best = None
    for e0, e1 in cands:
        c0, c1 = _dxt1_q565(e0), _dxt1_q565(e1)
        idx, err = _dxt1_assign(blk, c0, c1)
        for _ in range(refits):
            r0, r1 = _dxt1_refit(blk, idx)
            n0, n1 = _dxt1_q565(r0), _dxt1_q565(r1)
            idx2, err2 = _dxt1_assign(blk, n0, n1)
            ok = err2 < err
            c0, c1, err = np.where(ok, n0, c0), np.where(ok, n1, c1), np.where(ok, err2, err)
            idx = np.where(ok[..., None], idx2, idx)
        if best is None:
            best = [c0, c1, idx, err]
        else:
            ok = err < best[3]
            best = [np.where(ok, c0, best[0]), np.where(ok, c1, best[1]),
                    np.where(ok[..., None], idx, best[2]), np.where(ok, err, best[3])]
    c0, c1, idx = best[0], best[1], best[2].astype(np.uint32)
    bits = (idx << (2 * np.arange(16, dtype=np.uint32))).sum(axis=-1)
    out = np.empty((STRIPS_PER_FRAME, BLOCKS_PER_STRIP, 8), dtype=np.uint8)
    out[:, :, 0] = c0 & 0xFF
    out[:, :, 1] = c0 >> 8
    out[:, :, 2] = c1 & 0xFF
    out[:, :, 3] = c1 >> 8
    out[:, :, 4] = bits & 0xFF
    out[:, :, 5] = (bits >> 8) & 0xFF
    out[:, :, 6] = (bits >> 16) & 0xFF
    out[:, :, 7] = (bits >> 24) & 0xFF
    return out.reshape(STRIPS_PER_FRAME, PKT_PAYLOAD_BYTES)


def dxt1_decode_strip(payload):
    """256 bytes (32 DXT1 blocks) -> (4, 128, 3) uint8 RGB"""
    b = np.frombuffer(payload, dtype=np.uint8).reshape(BLOCKS_PER_STRIP, 8)
    c0 = b[:, 0].astype(np.uint16) | (b[:, 1].astype(np.uint16) << 8)
    c1 = b[:, 2].astype(np.uint16) | (b[:, 3].astype(np.uint16) << 8)
    bits = (b[:, 4].astype(np.uint32) | (b[:, 5].astype(np.uint32) << 8) |
            (b[:, 6].astype(np.uint32) << 16) | (b[:, 7].astype(np.uint32) << 24))
    p0 = rgb565_to_rgb888(c0).astype(np.int32)
    p1 = rgb565_to_rgb888(c1).astype(np.int32)
    p2 = (2 * p0 + p1 + 1) // 3
    p3 = (p0 + 2 * p1 + 1) // 3
    pal = np.stack([p0, p1, p2, p3], axis=1)           # (32, 4, 3)
    idx = ((bits[:, None] >> (2 * np.arange(16, dtype=np.uint32))[None, :]) & 3).astype(int)
    px = pal[np.arange(BLOCKS_PER_STRIP)[:, None], idx].astype(np.uint8)   # (32, 16, 3)
    return px.reshape(BLOCKS_PER_STRIP, 4, 4, 3).transpose(1, 0, 2, 3).reshape(4, fc.W, 3)


def pack_strip(strip_y, frame_id, dxt1_256):
    """build a 262-byte DATV strip packet with magic header and CRC-16/CCITT"""
    body = bytes((PKT_MAGIC[0], PKT_MAGIC[1], strip_y & 0xFF, frame_id & 0xFF)) + bytes(dxt1_256)
    crc = crc16_ccitt(body)
    return body + bytes((crc >> 8, crc & 0xFF))


def _ofdm_sym(freq_256):
    """256-bin spectrum -> 288 time-domain samples (CP_TX + N_TX)"""
    t = np.fft.ifft(freq_256) * np.sqrt(N_TX)
    return np.concatenate([t[-CP_TX:], t])


# Precompute STF and LTF time-domain preamble symbols (fixed across all packets)
def _make_preamble():
    f_stf = np.zeros(N_TX, dtype=np.complex128)
    f_stf[_STF_BINS_TX] = np.sqrt(2.0) * STF_PN
    f_ltf = np.zeros(N_TX, dtype=np.complex128)
    f_ltf[_ACTIVE_BINS_TX] = LTF_PN
    return _ofdm_sym(f_stf), _ofdm_sym(f_ltf)


_STF_SYM, _LTF_SYM = _make_preamble()


def modulate_packet(pkt_262, clip_rms=None):
    """262-byte strip packet -> 4,032 complex64 baseband samples at FS_TX (3.0 MS/s), unit peak"""
    coded = golay_encode_packet(pkt_262)
    mat = np.zeros((N_DATA_SYMS, len(DATA_SC) * 2), dtype=np.uint8)
    mat[_IL_SYM, _IL_POS] = coded
    # QPSK: bit 0 -> +1, bit 1 -> -1, normalized by 1/sqrt(2) to match LTF/pilot power
    re = np.where(mat[:, 0::2] == 0, 1.0, -1.0)
    im = np.where(mat[:, 1::2] == 0, 1.0, -1.0)
    qpsk = (re + 1j * im) * (1.0 / np.sqrt(2.0))
    freqs = np.zeros((N_DATA_SYMS, N_TX), dtype=np.complex128)
    freqs[:, _PILOT_BINS_TX] = PILOT_PN[None, :]
    freqs[:, _DATA_BINS_TX] = qpsk
    t = np.fft.ifft(freqs, axis=1) * np.sqrt(N_TX)
    data_syms = np.concatenate([t[:, -CP_TX:], t], axis=1).reshape(-1)
    pkt = np.concatenate([_STF_SYM, _LTF_SYM, data_syms])
    # PAPR clip at CLIP_RMS x RMS: more average power for the same DAC peak
    rms = np.sqrt(np.mean(np.abs(pkt) ** 2))
    clip = (CLIP_RMS if clip_rms is None else clip_rms) * rms
    mag = np.abs(pkt)
    over = mag > clip
    if np.any(over):
        pkt[over] *= clip / mag[over]
    peak = np.max(np.abs(pkt))
    return (pkt / (peak if peak > 1e-12 else 1.0)).astype(np.complex64)


def modulate_frame(frame, frame_id=0, clip_rms=None):
    """120 x 128 [x 3] frame -> 30 concatenated OFDM strip packets (120,960 complex64 = 40.32 ms)"""
    strips = dxt1_encode_frame(frame)
    return np.concatenate([modulate_packet(pack_strip(sy, frame_id, strips[sy]), clip_rms)
                           for sy in range(STRIPS_PER_FRAME)])


class DatvStream:
    """continuous DATV-OFDM frames for pluto_bench.py datv: the color test card (still or moving)
    or a clip's frames (AG7EW burnt in). Each frame is 30 strips = 40.32 ms on air (24.8 fps).
    hold > 0 holds each transmitted picture (and its 8-bit frame_id) for exactly `hold` passes so
    the Mini's DATV_FRAME_BUF staging buffer collects all 30 strips of one frame with zero tearing."""

    def __init__(self, frames=None, fps=None, motion=False, hold=0):
        self.cache = {}
        self.hold = max(0, int(hold or 0))
        if frames is None:
            pics = [fc.test_card_color(k) for k in range(16)] if motion else [fc.test_card_color()]
            self.frames = pics
            self.fps = (24.8 / 2 if motion else None)
        else:
            f = np.asarray(frames, np.uint8)
            if not ((f.ndim == 3 and f.shape[1:] == (fc.H, fc.W)) or (f.ndim == 4 and f.shape[1:] == (fc.H, fc.W, 3))):
                raise ValueError(f"frames must be n x {fc.H} x {fc.W} (or x 3 RGB), not {f.shape}")
            self.frames = [fc.burn_id(x) for x in f]
            self.fps = float(fps or 12.0)
        self.frame_s = STRIPS_PER_FRAME * PKT_TX_SAMPLES / FS_TX   # 0.04032 s

    def picture_and_id(self, k):
        if self.fps is None or len(self.frames) == 1:
            return 0, 0
        if self.hold > 0:
            grp = k // self.hold
            idx = int(grp * self.hold * self.frame_s * self.fps) % len(self.frames)
            return idx, grp & 0xFF
        idx = int(k * self.frame_s * self.fps) % len(self.frames)
        return idx, idx & 0xFF

    def picture(self, k):
        return self.picture_and_id(k)[0]

    def frame_iq(self, k):
        key = self.picture_and_id(k)
        if key not in self.cache:
            if len(self.cache) > 32:
                self.cache.clear()
            self.cache[key] = modulate_frame(self.frames[key[0]], frame_id=key[1])
        return self.cache[key]

    def count(self, seconds):
        return max(1, int(round(seconds / self.frame_s)))


def receive(iq, fs=FS_TX, carrier_hz=0.0):
    """Reference DATV-OFDM receiver at FS_TX (3.0 MS/s) or 2*FS_TX (6.0 MS/s, Mini tap rate).
    Returns dict: packets, crc_ok, strips_got, golay_bad, cfo_hz, picture (120 x 128 x 3 uint8 or None)."""
    z = np.asarray(iq, np.complex128)
    if carrier_hz:
        z = z * np.exp(-2j * np.pi * carrier_hz / fs * np.arange(len(z)))
    if int(round(fs)) == 2 * FS_TX:
        # 6.0 MS/s Mini-rate mode: 512-pt FFT directly at 6 MS/s (carrier already shifted to 0 Hz)
        n_fft, cp, sym = 512, 64, 576
    elif int(round(fs)) == FS_TX:
        n_fft, cp, sym = N_TX, CP_TX, SYM_TX
    else:
        raise ValueError(f"unsupported DATV fs {fs} (use {FS_TX} or {2 * FS_TX})")
    half = n_fft // 2
    pkt_len = PKT_SYMS * sym
    out = {"samples": len(z), "fs": fs, "packets": 0, "crc_ok": 0, "strips_got": 0,
           "golay_bad": 0, "cfo_hz": None, "picture": None}
    if len(z) < pkt_len:
        return out
    # Schmidl-Cox running metric M(d) = |P(d)|^2 / R(d)^2
    prod = np.conj(z[:-half]) * z[half:]
    pwr = np.abs(z[half:]) ** 2
    cp_p = np.concatenate([[0j], np.cumsum(prod)])
    cp_r = np.concatenate([[0.0], np.cumsum(pwr)])
    P = cp_p[half:] - cp_p[:-half]
    R = np.maximum(cp_r[half:] - cp_r[:-half], 1e-12)
    M = (np.abs(P) ** 2) / (R ** 2)

    pic = np.zeros((fc.H, fc.W, 3), dtype=np.uint8)
    seen = set()
    active_bins = np.array([k & (n_fft - 1) for k in ACTIVE_SC], dtype=int)
    pilot_bins = np.array([k & (n_fft - 1) for k in PILOT_SC], dtype=int)
    data_bins = np.array([k & (n_fft - 1) for k in DATA_SC], dtype=int)
    pilot_in_active = np.array([ACTIVE_SC.index(k) for k in PILOT_SC], dtype=int)
    data_in_active = np.array([ACTIVE_SC.index(k) for k in DATA_SC], dtype=int)

    pos = 0
    limit = len(z) - pkt_len
    while pos <= limit:
        win = M[pos:min(pos + pkt_len, limit + 1)]
        if len(win) == 0:
            break
        pk = int(np.argmax(win))
        if win[pk] < 0.25:
            pos += pkt_len
            continue
        # Refine plateau center (CP makes M(d) flat for cp samples; pick midpoint of plateau)
        d0 = pos + pk
        above = np.flatnonzero(M[max(0, d0 - cp): min(len(M), d0 + cp + 1)] >= 0.85 * M[d0])
        d_stf = max(0, d0 - cp) + int(round(above.mean())) if len(above) else d0
        # Start of STF FFT window (back off ~cp//4 into CP for safe ISI-free window)
        if d_stf + pkt_len - cp > len(z):
            break
        out["packets"] += 1
        dph_frac = np.angle(P[d_stf]) / half
        # d_stf sits at ~cp/2 (midpoint of STF plateau), so d_stf + sym lands at the exact
        # dead center of LTF's CP (+-cp/2 ISI-free timing margin for LTF and all data symbols)
        seg_start = d_stf + sym
        seg_end = seg_start + (1 + N_DATA_SYMS) * sym
        if seg_end > len(z):
            break
        seg = z[seg_start:seg_end] * np.exp(-1j * dph_frac * np.arange(seg_end - seg_start))
        # LTF FFT + integer CFO search (-6..+6 bins)
        Y_ltf = np.fft.fft(seg[:n_fft])
        best_k, best_c = 0, -1.0
        for kc in range(-6, 7):
            bins = (active_bins + kc) & (n_fft - 1)
            # Differential correlation across adjacent bins (immune to timing-offset phase slope!)
            v = Y_ltf[bins] * LTF_PN
            c = float(np.abs(np.sum(v[1:] * np.conj(v[:-1]))))
            if c > best_c:
                best_c, best_k = c, kc
        out["cfo_hz"] = float((dph_frac * fs / (2 * np.pi)) + best_k * (fs / n_fft))
        H = Y_ltf[(active_bins + best_k) & (n_fft - 1)] * LTF_PN
        H_pil = H[pilot_in_active]
        H_dat = H[data_in_active]
        p_bins = (pilot_bins + best_k) & (n_fft - 1)
        d_bins = (data_bins + best_k) & (n_fft - 1)

        mat = np.zeros((N_DATA_SYMS, len(DATA_SC) * 2), dtype=np.uint8)
        for s_idx in range(N_DATA_SYMS):
            st = (1 + s_idx) * sym
            Ys = np.fft.fft(seg[st:st + n_fft])
            # Common phase error from 16 comb pilots
            cpe_v = np.sum(Ys[p_bins] * np.conj(H_pil) * PILOT_PN)
            cpe = np.conj(cpe_v) / max(np.abs(cpe_v), 1e-12)
            eq = (Ys[d_bins] * np.conj(H_dat)) * cpe
            mat[s_idx, 0::2] = (np.real(eq) < 0).astype(np.uint8)
            mat[s_idx, 1::2] = (np.imag(eq) < 0).astype(np.uint8)
        coded = mat[_IL_SYM, _IL_POS]
        pkt, bad = golay_decode_packet(coded)
        out["golay_bad"] += bad
        if pkt[0] == PKT_MAGIC[0] and pkt[1] == PKT_MAGIC[1]:
            got_crc = (pkt[-2] << 8) | pkt[-1]
            if crc16_ccitt(pkt[:-2]) == got_crc and pkt[2] < STRIPS_PER_FRAME:
                out["crc_ok"] += 1
                sy = pkt[2]
                pic[sy * 4: sy * 4 + 4] = dxt1_decode_strip(pkt[4:4 + PKT_PAYLOAD_BYTES])
                seen.add(sy)
        pos = d_stf + pkt_len - cp
    out["strips_got"] = len(seen)
    if seen:
        out["picture"] = pic
    return out


def summary(r):
    cfo = "-" if r["cfo_hz"] is None else f"{r['cfo_hz']:+.0f} Hz"
    return (f"datv rx: {r['samples'] / r['fs'] * 1e3:.1f} ms, {r['packets']} pkts, {r['crc_ok']} CRC ok,"
            f" {r['strips_got']}/{STRIPS_PER_FRAME} strips, golay_bad {r['golay_bad']}, cfo {cfo}")
