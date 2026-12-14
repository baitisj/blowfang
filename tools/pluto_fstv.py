#!/usr/bin/env python3
"""Fast-scan amateur TV (FSTV) pictures for the bench Pluto: a monochrome test card (or a clip's
frames) as a 262-line progressive field of NTSC-like timing, modulated AM (negative, double
sideband), AM-VSB or narrowband FM. docs/uv5rmini-fstv-plan.md, phase 1. Numpy only.

The line is 63.5 us (15,748 Hz, NTSC's 63.556 us rounded so a line is a whole number of samples at
4 MS/s (254, the Pluto's rate) and at 6 MS/s (381, the Mini's 2.4 GHz tap)); 262 lines make a field
of 16.637 ms (60.11 Hz). Each line, from its sync's falling edge:

    0      4.7 us   H-sync (sync tip)
    4.7    9.4      back porch (blanking)
    9.4   62.0      active video, 128 pixels (52.6 us)
    62.0  63.5      front porch (blanking)

Lines 1-3 and 7-9 carry equalizing pulses (2.3 us at every half line), lines 4-6 broad pulses
(27.05 us low, then 4.7 us of blanking, every half line): the V-sync. Lines 20-259 are the
picture: 240 lines, each of the card's 120 rows on two of them.

Levels are the carrier's amplitude (AM, negative modulation as broadcast TV): sync tip 1.00,
blanking 0.75, black 0.70, peak white 0.15. Video is low-passed to VIDEO_BW (1.25 MHz, which the
128 pixels need), so AM takes +-1.25 MHz; FM maps sync tip to -1.25 MHz and white to +1.25 MHz.

AG7EW is in the card itself, and burnt into every frame of a clip (bottom left), so every field
on the air identifies the station besides the MCW ID before and after (pluto_bench.py fstv).
SPDX-License-Identifier: MIT
"""
import functools
import os
import struct
import zlib

import numpy as np

LINE_US = 63.5
LINES = 262
HSYNC_US = 4.7
BP_US = 4.7
ACTIVE_US = 52.6
ACTIVE_AT_US = HSYNC_US + BP_US            # 9.4
EQ_US = 2.3
BROAD_US = 27.05
FIRST_ACTIVE = 20                          # 1-based line numbers
LAST_ACTIVE = 259
W, H = 128, 120                            # the card; each row on two lines
VIDEO_BW = 1_250_000.0
CHROMA_BW = 600_000.0                      # quadrature Cb/Cr low-pass (matches 4:2:0 64-px chroma)
CHROMA_GAIN = 0.70                         # Q = +-0.35 at full Cb/Cr (+-0.5); sync tip stays 1.00 peak
FM_DEV = 1_250_000.0
SYNC, BLANK, BLACK, WHITE = 1.00, 0.75, 0.70, 0.15
VSB_LOW = 750_000.0                        # AM-VSB: the lower sideband kept to this, the upper whole
MODES = (
    "am",
    "vsb",
    "nbfm",
    "color",
)
COLOR_BARS = (                             # classic SMPTE-order RGB bars (descending luminance)
    (255, 255, 255),                       # white
    (255, 255, 0),                         # yellow
    (0, 255, 255),                         # cyan
    (0, 255, 0),                           # green
    (255, 0, 255),                         # magenta
    (255, 0, 0),                           # red
    (0, 0, 255),                           # blue
    (0, 0, 0),                             # black
)
ID_TEXT = "AG7EW"

# 5 x 7, one row a byte, bit 4 the left dot (radios/uv5rmini/platform/lcd.c's font)
_FONT = {
    "A": (0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),
    "B": (0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E),
    "C": (0x0E, 0x11, 0x10, 0x10, 0x10, 0x11, 0x0E),
    "D": (0x1E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x1E),
    "E": (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F),
    "F": (0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10),
    "G": (0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0F),
    "H": (0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11),
    "I": (0x0E, 0x04, 0x04, 0x04, 0x04, 0x04, 0x0E),
    "K": (0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11),
    "L": (0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F),
    "M": (0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11),
    "N": (0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11),
    "O": (0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
    "P": (0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10),
    "R": (0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11),
    "S": (0x0F, 0x10, 0x10, 0x0E, 0x01, 0x01, 0x1E),
    "T": (0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04),
    "U": (0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E),
    "V": (0x11, 0x11, 0x11, 0x11, 0x11, 0x0A, 0x04),
    "W": (0x11, 0x11, 0x11, 0x15, 0x15, 0x1B, 0x11),
    "0": (0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E),
    "1": (0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E),
    "2": (0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F),
    "3": (0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E),
    "4": (0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02),
    "5": (0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E),
    "7": (0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08),
    " ": (0, 0, 0, 0, 0, 0, 0),
}


def text(img, s, x, y, scale=1, value=255):
    """5 x 7 characters into img (uint8) at (x, y), scale x scale dots, 6 x scale apart"""
    for k, ch in enumerate(s.upper()):
        rows = _FONT[ch]
        for r in range(7):
            for c in range(5):
                if rows[r] >> (4 - c) & 1:
                    x0, y0 = x + (6 * k + c) * scale, y + r * scale
                    img[y0:y0 + scale, x0:x0 + scale] = value
    return img


def burn_id(frame):
    """AG7EW in white on a black box, bottom left: every frame of a clip carries it"""
    f = np.array(frame, np.uint8, copy=True)
    f[H - 11:H, 0:33] = 0
    return text(f, ID_TEXT, 2, H - 9)


def test_card(motion=None):
    """the 128 x 120 card (uint8, 0 black, 255 white). Rows 0-29: eight grey bars, black to white;
    30-79: AG7EW large and 13CM FSTV, beside vertical bars of 1, 2 and 4 pixels; 80-119: a
    checkerboard and a diagonal wedge. motion k (0..15): a bright square moved k steps along the
    checkerboard, for counting frames on a receiver"""
    img = np.zeros((H, W), np.uint8)
    for b in range(8):
        img[0:30, 16 * b:16 * b + 16] = round(255 * b / 7)
    text(img, ID_TEXT, 2, 34, scale=3)                 # 5 glyphs at 18 px: 2..90
    text(img, "13CM FSTV", 2, 62, scale=2)              # 9 at 12 px: 2..110, rows 62..75
    for i, period in enumerate((2, 4, 8)):             # 1-, 2- and 4-pixel bars, x 96..127
        x0 = 96 + 11 * i
        cols = np.arange(x0, min(x0 + 10, W))
        img[34:58, cols] = np.where(((cols - x0) // (period // 2)) % 2 == 0, 255, 0).astype(np.uint8)[None, :]
    yy, xx = np.mgrid[80:120, 0:64]
    img[80:120, 0:64] = np.where(((yy - 80) // 8 + xx // 8) % 2 == 0, 255, 0)
    yy, xx = np.mgrid[80:120, 64:128]
    img[80:120, 64:128] = np.where((xx - 64) > 1.6 * (yy - 80), 255, 40)   # a 45-ish degree edge
    if motion is not None:
        k = int(motion) % 16
        x0 = 4 * k
        img[96:104, x0:x0 + 8] = 255
        img[96:104, x0 + 1:x0 + 7] = 160
    return img


FISH_PNG = os.path.join(os.path.dirname(os.path.abspath(__file__)), "pluto_fstv_fish.png")


@functools.lru_cache(maxsize=1)
def fish_rgb():
    """the Blowfang fish for the color card: 60 x 48 RGB, cut from the logo (docs/img/
    blowfang-logo.jpg, the fish and its water) and area-averaged (tools/pluto_fstv_fish.png, written by
    pluto_fstv_rx.write_png: 8-bit RGB, filter 0)"""
    with open(FISH_PNG, "rb") as f:
        png = f.read()
    if png[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"{FISH_PNG}: not a PNG")
    pos, idat, w, h = 8, b"", 0, 0
    while pos < len(png):
        n, kind = struct.unpack(">I4s", png[pos:pos + 8])
        data = png[pos + 8:pos + 8 + n]
        if kind == b"IHDR":
            w, h, depth, ctype = struct.unpack(">IIBB", data[:10])
            if (depth, ctype) != (8, 2):
                raise ValueError(f"{FISH_PNG}: 8-bit RGB only")
        elif kind == b"IDAT":
            idat += data
        pos += 12 + n
    rows = np.frombuffer(zlib.decompress(idat), np.uint8).reshape(h, 1 + 3 * w)
    if np.any(rows[:, 0]):
        raise ValueError(f"{FISH_PNG}: filter 0 rows only")
    return rows[:, 1:].reshape(h, w, 3).copy()


def test_card_color(motion=None):
    """the 128 x 120 RGB color card (uint8 H x W x 3). Rows 0-29: eight SMPTE-order color bars
    (White, Yellow, Cyan, Green, Magenta, Red, Blue, Black); 30-79: yellow AG7EW and cyan 13CM /
    COLOR on the left, the Blowfang fish (FISH_PNG) on the right; 80-119: 4-color RGBY
    checkerboard on the left, greyscale ramp + hue sweep on the right. The grey card keeps the
    1/2/4-pixel resolution bars"""
    img = np.zeros((H, W, 3), np.uint8)
    for b, rgb in enumerate(COLOR_BARS):
        img[0:30, 16 * b:16 * b + 16] = rgb
    text(img, ID_TEXT, 2, 34, scale=2, value=(255, 255, 0))           # AG7EW yellow, 5 x 12 px: 2..62
    text(img, "13CM", 2, 50, scale=2, value=(0, 255, 255))            # cyan
    text(img, "COLOR", 2, 66, scale=2, value=(0, 255, 255))
    fish = fish_rgb()
    fy, fx = 31, W - 2 - fish.shape[1]                                # 60 x 48: x 66..125, rows 31..78
    img[fy:fy + fish.shape[0], fx:fx + fish.shape[1]] = fish
    # 4-color 8x8 checkerboard on bottom-left (checks 4:2:0 chroma registration)
    cb_pal = np.array([(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0)], np.uint8)
    yy, xx = np.mgrid[80:120, 0:64]
    img[80:120, 0:64] = cb_pal[(((yy - 80) // 8) * 2 + (xx // 8)) % 4]
    # bottom-right top half (80..99): neutral grey ramp; bottom half (100..119): saturated hue wheel
    ramp = np.round(np.linspace(0, 255, 64)).astype(np.uint8)
    img[80:100, 64:128] = ramp[None, :, None]
    h6 = np.linspace(0.0, 6.0, 64, endpoint=False)
    hi = np.floor(h6).astype(int) % 6
    hf = h6 - np.floor(h6)
    r = np.choose(hi, [1.0, 1.0 - hf, 0.0, 0.0, hf, 1.0])
    g = np.choose(hi, [hf, 1.0, 1.0, 1.0 - hf, 0.0, 0.0])
    b = np.choose(hi, [0.0, 0.0, hf, 1.0, 1.0, 1.0 - hf])
    hue_row = np.round(np.stack([r, g, b], axis=-1) * 255.0).astype(np.uint8)
    img[100:120, 64:128] = hue_row[None, :, :]
    if motion is not None:
        k = int(motion) % 16
        x0 = 4 * k
        img[96:104, x0:x0 + 8] = (255, 255, 255)
        img[96:104, x0 + 1:x0 + 7] = (255, 0, 255)
    return img


def rgb_to_ycbcr(rgb):
    """BT.601 full-range RGB (0..255) -> (Y in 0..255, Cb in -0.5..+0.5, Cr in -0.5..+0.5)"""
    a = np.asarray(rgb, float)
    r, g, b = a[..., 0], a[..., 1], a[..., 2]
    y = 0.299 * r + 0.587 * g + 0.114 * b
    cb = (b - y) / (1.772 * 255.0)
    cr = (r - y) / (1.402 * 255.0)
    return y, cb, cr


def ycbcr_to_rgb(y, cb, cr):
    """BT.601 full-range (Y in 0..255, Cb/Cr in -0.5..+0.5) -> uint8 RGB (..., 3)"""
    y = np.asarray(y, float)
    cb255 = np.asarray(cb, float) * 255.0
    cr255 = np.asarray(cr, float) * 255.0
    r = y + 1.402 * cr255
    g = y - 0.344136 * cb255 - 0.714136 * cr255
    b = y + 1.772 * cb255
    return np.clip(np.round(np.stack([r, g, b], axis=-1)), 0, 255).astype(np.uint8)


def gray_level(g):
    """grey 0..255 -> carrier amplitude (black 0.70 .. white 0.15)"""
    return BLACK - (BLACK - WHITE) * (np.asarray(g, float) / 255.0)


def samples_per_line(fs):
    n = LINE_US * 1e-6 * fs
    if abs(n - round(n)) > 1e-6:
        raise ValueError(f"{fs} S/s gives {n} samples a line: use a rate with whole lines (4 or 6 MS/s)")
    return int(round(n))


def field_levels(frame, fs):
    """one field's amplitude (sync tip 1.0 .. white 0.15) at fs, sharp edged, LINES lines;
    accepts grey (H x W) or RGB (H x W x 3, using BT.601 luminance Y)"""
    f = np.asarray(frame)
    luma = rgb_to_ycbcr(f)[0] if f.ndim == 3 else f
    n = samples_per_line(fs)
    t = np.arange(n) / fs * 1e6                       # us into the line
    out = np.full((LINES, n), BLANK)
    hl = LINE_US / 2
    for ln in range(1, LINES + 1):
        row = out[ln - 1]
        if ln in (1, 2, 3, 7, 8, 9):                  # equalizing: a short pulse every half line
            row[(t % hl) < EQ_US] = SYNC
        elif ln in (4, 5, 6):                         # broad: low for most of every half line
            row[(t % hl) < BROAD_US] = SYNC
        else:
            row[t < HSYNC_US] = SYNC
            if FIRST_ACTIVE <= ln <= LAST_ACTIVE:
                r = (ln - FIRST_ACTIVE) // 2
                act = (t >= ACTIVE_AT_US) & (t < ACTIVE_AT_US + ACTIVE_US)
                px = np.minimum(((t[act] - ACTIVE_AT_US) / ACTIVE_US * W).astype(int), W - 1)
                row[act] = gray_level(luma[r, px])
    return out.reshape(-1)


def field_chroma(frame, fs):
    """one field's quadrature chroma Q(t) at fs for mode 'color': strictly 0 during sync,
    back/front porch, and blanking so carrier phase lock is unaffected; +CHROMA_GAIN * Cb on
    even active lines (20, 22, .. 258) and +CHROMA_GAIN * Cr on odd active lines (21, 23, .. 259)"""
    n = samples_per_line(fs)
    out = np.zeros((LINES, n), float)
    f = np.asarray(frame)
    if f.ndim != 3:
        return out.reshape(-1)
    _, cb, cr = rgb_to_ycbcr(f)
    t = np.arange(n) / fs * 1e6
    act = (t >= ACTIVE_AT_US) & (t < ACTIVE_AT_US + ACTIVE_US)
    px = np.minimum(((t[act] - ACTIVE_AT_US) / ACTIVE_US * W).astype(int), W - 1)
    for ln in range(FIRST_ACTIVE, LAST_ACTIVE + 1):
        r = (ln - FIRST_ACTIVE) // 2
        src = cr if ((ln - FIRST_ACTIVE) & 1) else cb
        out[ln - 1, act] = CHROMA_GAIN * src[r, px]
    return out.reshape(-1)


def lowpass(n_taps, cutoff, fs):
    """a windowed-sinc low-pass (Blackman), unity at DC"""
    m = np.arange(n_taps) - (n_taps - 1) / 2
    h = np.sinc(2 * cutoff / fs * m) * np.blackman(n_taps)
    return h / h.sum()


def circular_filter(x, h):
    """x convolved with h, wrapping round (a field repeats, so its last line runs into its first).
    Direct, on a copy with h's half-length wrapped onto each end: a field is 99,822 samples at
    6 MS/s = 2 x 3 x 127 x 131, a slow FFT length, so this is ~10x faster than FFTs (a color clip
    has two of these a new picture and must keep up with the air)"""
    h = np.ascontiguousarray(h, np.float64)
    x = np.asarray(x, np.float64)
    k = len(h) // 2
    xp = np.concatenate([x[len(x) - k:], x, x[:len(h) - 1 - k]])
    return np.convolve(xp, h, "valid")


def modulate(levels, fs, mode="am", chroma=None):
    """a field's levels -> complex baseband (unit peak), carrier at 0 Hz:
       am     the video low-passed to VIDEO_BW, as the carrier's amplitude (both sidebands)
       vsb    the same with the lower sideband cut to VSB_LOW (a Nyquist slope through the carrier)
       nbfm   sync tip -FM_DEV .. white +FM_DEV, phase continuous over the field (a whole number of
              cycles of nothing: the field joins itself)
       color  I/Q line-sequential color: standard negative AM luminance on I (VIDEO_BW), plus
              line-alternating Cb/Cr chroma low-passed to CHROMA_BW on Q (0 on sync/blanking)"""
    if mode not in MODES:
        raise ValueError(f"mode {mode!r}: one of {', '.join(MODES)}")
    ntaps = int(round(31 * fs / 4e6)) | 1
    h = lowpass(ntaps, VIDEO_BW, fs)
    v = circular_filter(levels, h)
    if mode == "am":
        return (v / np.max(np.abs(v))).astype(np.complex64)     # the filter's ringing kept under full scale
    if mode == "color":
        if chroma is None:
            q = np.zeros_like(v)
        else:
            q = circular_filter(chroma, lowpass(ntaps, CHROMA_BW, fs))
        z = v + 1j * q
        return (z / np.max(np.abs(z))).astype(np.complex64)
    if mode == "vsb":
        f = np.fft.fftfreq(len(v), 1 / fs)
        g = np.ones(len(v))
        g[f < 0] = np.clip((f[f < 0] + VSB_LOW) / VSB_LOW, 0.0, 1.0)   # 1 at 0 Hz .. 0 at -VSB_LOW
        g[f < -VSB_LOW] = 0.0
        g[f == 0] = 1.0
        z = np.fft.ifft(np.fft.fft(v) * g)
        return (z / np.max(np.abs(z))).astype(np.complex64)
    dev = FM_DEV * (1.0 - 2.0 * (v - WHITE) / (SYNC - WHITE))       # sync tip -dev .. white +dev
    dev -= dev.mean()                                               # the field ends where it began
    ph = 2 * np.pi * np.cumsum(dev) / fs
    return np.exp(1j * ph).astype(np.complex64)


def field_iq(frame, fs, mode="am"):
    chroma = field_chroma(frame, fs) if mode == "color" else None
    return modulate(field_levels(frame, fs), fs, mode, chroma=chroma)


class Fields:
    """the fields to send, one after another: the card (still, or moving with motion=True), or a
    clip's frames (uint8, n x 120 x 128 or n x 120 x 128 x 3 RGB, AG7EW burnt in here) at fps.
    Each distinct picture is modulated once"""

    def __init__(self, fs, mode="am", frames=None, fps=None, motion=False):
        self.fs, self.mode, self.cache = fs, mode, {}
        if frames is None:
            card_fn = test_card_color if mode == "color" else test_card
            pics = [card_fn(k) for k in range(16)] if motion else [card_fn()]
            self.frames, self.fps = pics, (60.0 / 4 if motion else None)   # motion: 4 fields a step
        else:
            f = np.asarray(frames, np.uint8)
            if not ((f.ndim == 3 and f.shape[1:] == (H, W)) or (f.ndim == 4 and f.shape[1:] == (H, W, 3))):
                raise ValueError(f"frames must be n x {H} x {W} (or x 3 RGB), not {f.shape}")
            self.frames, self.fps = [burn_id(x) for x in f], float(fps or 24.0)
        self.field_s = LINES * samples_per_line(fs) / fs

    def picture(self, k):
        """the frame index shown in field k"""
        if self.fps is None or len(self.frames) == 1:
            return 0
        return int(k * self.field_s * self.fps) % len(self.frames)

    def field(self, k):
        i = self.picture(k)
        if i not in self.cache:
            if len(self.cache) > 64:
                self.cache.clear()
            self.cache[i] = field_iq(self.frames[i], self.fs, self.mode)
        return self.cache[i]

    def count(self, seconds):
        return max(1, int(round(seconds / self.field_s)))


def load_clip(path):
    """a clip for --video: .npz with frames (n x 120 x 128 [x 3] uint8) and fps"""
    with np.load(path) as z:
        return np.asarray(z["frames"], np.uint8), float(z["fps"])


def make_clip(src, start_s=0.0, seconds=140.0, fps=12.0, color=False):
    """a film -> frames for --video: grey (or RGB with color=True), letterboxed 128 x 96 in the
    120 rows (4:3 kept; AG7EW goes in the bottom bar), through ffmpeg"""
    import subprocess
    w, h = W, 96
    fmt = "rgb24" if color else "gray"
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-ss", f"{start_s:g}", "-t", f"{seconds:g}", "-i", src,
           "-vf", f"fps={fps:g},scale={w}:{h}:flags=area,format={fmt}", "-f", "rawvideo", "-"]
    raw = subprocess.run(cmd, capture_output=True, check=True).stdout
    if color:
        f = np.frombuffer(raw, np.uint8).reshape(-1, h, w, 3)
        out = np.zeros((len(f), H, W, 3), np.uint8)
    else:
        f = np.frombuffer(raw, np.uint8).reshape(-1, h, w)
        out = np.zeros((len(f), H, W), np.uint8)
    out[:, (H - h) // 2 - 4:(H - h) // 2 - 4 + h] = f      # 8 rows above, 16 below for the call
    return out


def main(argv=None):
    import argparse
    ap = argparse.ArgumentParser(description="fast-scan TV pictures: the card as a PNG, or a film as a clip")
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("card", help="the test card as a PNG (twice size)")
    c.add_argument("png")
    c.add_argument("--motion", type=int, default=None)
    c.add_argument("--color", action="store_true", help="RGB SMPTE color test card")
    k = sub.add_parser("clip", help="a film -> CLIP.npz for pluto_bench.py fstv --video (needs ffmpeg)")
    k.add_argument("src")
    k.add_argument("out")
    k.add_argument("--start", type=float, default=0.0)
    k.add_argument("--seconds", type=float, default=140.0)
    k.add_argument("--fps", type=float, default=12.0)
    k.add_argument("--color", action="store_true", help="keep RGB24 color for --mode color")
    a = ap.parse_args(argv)
    import pluto_fstv_rx as fr
    if a.cmd == "card":
        fr.write_png(a.png, test_card_color(a.motion) if a.color else test_card(a.motion), 2)
        return 0
    frames = make_clip(a.src, a.start, a.seconds, a.fps, color=a.color)
    np.savez_compressed(a.out, frames=frames, fps=np.float32(a.fps))
    fr.write_png(a.out + ".png", burn_id(frames[len(frames) // 2]), 2)
    print(f"{a.out}: {len(frames)} {'color ' if a.color else ''}frames at {a.fps:g} fps ({len(frames) / a.fps:.1f} s)")
    return 0


if __name__ == "__main__":
    import sys
    sys.exit(main())
