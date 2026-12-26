#!/usr/bin/env python3
"""Write c/k6/mod/usbtx_tables.h, the tables c/k6/mod/ssb_live_dsp.h runs on in the K6's USB
transceiver (c/k6/mod/usbtx.h): python3 tools/k6_usbtx_tables.py [OUT.h]

PA/driver tables for the FD6818 (0x4819, low power word 0xAAD7) come from Tyler F. Carr's
flux_radio (c/k6/mod/ssb_usb_tables_4819.h at 20e54b32, MIT); the complex bandpass FIR (sl_ci,
sl_cq, SL_WINDOW=7373) is his full 300-2800 Hz voice filter (flux_radio c/k6/mod/ssb_usb_tables.h
at 2f5ac7f, MIT) instead of 4819.h's accidental 300-2100 Hz filter (SL_WINDOW=13107), which killed
2.2-2.8 kHz consonants by 14-84 dB.

What is ours:
- 2 m: Tyler has no 2 m model for the 0x4819. tools/k6_pa_models/2m.json is ours, fitted by
  tools/k6_pa_fit.py (his method) to his PA probe played on 145.749 MHz (usbtx.h -D
  UV_TX_LADDER=5, run k6-usbtrx-pamap-a). As he found on his 0x4829's 2 m, the driver codes
  hardly change the level there (all within 3 dB), so 2 m sends one code and the APC target
  alone carries the voice, peaks at SL_HEAD / 256 of the radio's own low-power target: his
  tools/ssb_bench/tables_2m.py's block, made from our fit (SL_BANDS; s->vhf picks it). Below
  -25 dB (where int8 iqslice hit its floor), pa2m_slice.json measured APC=58 at -29.1 dB and
  APC=54 at -41.6 dB median, so the 2 m map tapers down to APC=54 (SPAN=35 dB, SL_REST_APC=54)
  without changing >= -25 dB or touching ssb_live_dsp.h's 0x36 clamp.
- 70 cm: our K6's power loop swings by itself at about 130 Hz for APC targets of 70 to 100,
  with any driver code and whoever writes REG_36 (runs k6-usbtrx-steady-a, -pamap-a), where
  his Orange is steady to 88. So 70 cm stops at SL_APC_MAX_70 (60).
- sl_adv, the phase each REG_70 gain moves the carrier by in half a slot, from our K6's own
  held-FSK table (fskhold.c, run k6-fskhold-b, 2026-12-25), with Tyler's formula and his 1200 Hz
  dial (the carrier 1200 Hz under the dial; usbtx.h's UV_TX_DIAL_HZ). It is within 15 Hz of his.
- the gain control's levels, SL_PEAK_MIN and SL_QUIET: our base's mic (c/common/mic.c) gives
  MIC_FS = 24000 at full scale, where his reader gives 7 x 6000 = 42000, so a voice reads 4.9 dB
  lower here. Both moved down by that; a build can set its own (-D SL_PEAK_MIN=, -D SL_QUIET=).
SPDX-License-Identifier: MIT"""
import json
import math
import sys
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "c" / "k6" / "mod" / "usbtx_tables.h"
DIAL_HZ = 1200
RATE = 4000
# our K6's held-FSK table: REG_70 gain -> Hz over the plain carrier (k6-fskhold-b, 440.850 MHz)
HELD = [
    (0, 628),
    (8, 785),
    (16, 943),
    (24, 1096),
    (32, 1253),
    (40, 1565),
    (48, 1880),
    (56, 2193),
    (64, 2507),
    (72, 3132),
    (80, 3759),
    (88, 4387),
    (96, 5014),
]
MIC_DB = 20 * math.log10(24000 / 42000)
APC_MAX_70 = 60
MODELS = ROOT / "tools" / "k6_pa_models"
# his tables_2m.py's choices, extended down to APC 54 (-41.6 dB measured in pa2m_slice.json)
HEAD = 230                       # the voice's peaks: this / 256 of the radio's low-power APC target
SPAN = 35                        # dB under the peaks to the quiet word (APC 54 = -41.6 dB median)
FLOOR_APC_2M = 54.0              # 0x36, matches ssb_live_dsp.h's lower APC clamp
WID = 9                          # the APC smoothing window, slots
EMPH = 1.0
# 2 m: no clip on the planner's top (his 2 m clips 6 dB, 1536). With REG_36 on time (LATE_2M) the near
# two-tone went from 9.6 dB over the rest with his clip to 16.4 dB without, products from 12 to 24
# dB down (k6-usbtrx-late0-a); speech in the emulator scored about the same either way.
CLIP_2M = 0
# 2 m: REG_36 with no delay after its phase. On air (k6-usbtrx-fit2m-b, -fsk-a, 145.749) the
# envelope's null still came 14 samples (1.75 ms) after the near two-tone's phase flip at a delay of
# 6 slots, and tones over the rest went 5.0, 5.8, 6.8, 7.0, 8.1, 9.1, 9.5 dB for 10, 8, 6, 6, 4, 2, 0
# slots. Tyler's 8 (his 0x4819's REG_70 1.86 ms behind REG_36) stays on 70 cm, unmeasured here.
LATE_2M = 0
# Tyler's, as his header has them (SL_PEAK_MIN and SL_QUIET are then moved by MIC_DB; SL_WINDOW is
# 7373 for the 300-2800 Hz bandpass, matching flux_radio ssb_usb_tables.h)
DEFINES = {
    'SL_CHIP': '0x4819u',
    'SL_OFF': '0x7fu',
    'SL_K': '4u',
    'SL_AHEAD': '8u',
    'SL_TAPS': '96u',
    'SL_RATE': '4000u',
    'SL_SLOT': '4000u',
    'SL_AM_AT': '1760u',
    'SL_CODES': '12',
    'SL_GAINS': '97',
    'SL_LATE': '(s->vhf ? SL_LATE_2M : 8u)',
    'SL_MAP_LO': '(-40)',
    'SL_MAP_N': '50',
    'SL_KB': '479',
    'SL_TS': '122',
    'SL_UP': '205',
    'SL_DOWN': '337',
    'SL_BIAS': '(-1024)',
    'SL_TRIM': '(-1280)',
    'SL_CLIP': '1536',
    'SL_RELEASE': '164',
    'SL_PEAK_MIN': '146',
    'SL_QUIET': '35584',
    'SL_COMP': '38',
    'SL_BOOST': '3840',
    'SL_FADE': '6',
    'SL_APC_MAX': '88',
    'SL_REST_APC': '55',
    'SL_WINDOW': '7373',
}
# 300-2800 Hz 96-tap Kaiser(5.0) complex bandpass at 16 kHz (Tyler's flux_radio ssb_usb_tables.h)
SL_CI = [  # int16_t
    6,
    7,
    3,
    -1,
    2,
    15,
    26,
    24,
    9,
    0,
    14,
    44,
    58,
    37,
    -2,
    -13,
    24,
    73,
    75,
    10,
    -64,
    -67,
    9,
    75,
    33,
    -108,
    -218,
    -181,
    -38,
    32,
    -101,
    -351,
    -474,
    -330,
    -71,
    -24,
    -331,
    -741,
    -815,
    -404,
    92,
    48,
    -714,
    -1556,
    -1433,
    178,
    2641,
    4482,
]
SL_CQ = [  # int16_t
    4,
    0,
    -2,
    2,
    11,
    14,
    3,
    -12,
    -17,
    -2,
    15,
    10,
    -23,
    -57,
    -54,
    -18,
    8,
    -21,
    -93,
    -139,
    -107,
    -30,
    -2,
    -77,
    -195,
    -229,
    -125,
    16,
    32,
    -120,
    -282,
    -250,
    -5,
    225,
    188,
    -94,
    -288,
    -80,
    446,
    813,
    620,
    51,
    -149,
    663,
    2288,
    3615,
    3418,
    1408,
]
SL_MAP = [  # int16_t
    14228,
    14228,
    14228,
    14228,
    14228,
    14228,
    14228,
    14281,
    14333,
    14386,
    14438,
    14490,
    14543,
    14595,
    14647,
    14700,
    14752,
    14848,
    14944,
    15041,
    15137,
    15233,
    15329,
    15563,
    15797,
    16031,
    16265,
    16499,
    16655,
    16733,
    16810,
    16888,
    17068,
    17400,
    17733,
    18065,
    18723,
    19381,
    20039,
    20697,
    21355,
    21534,
    21712,
    21891,
    22070,
    22249,
    22428,
    22607,
    22785,
    22785,
]
SL_SMOOTH = [  # int16_t
    0,
    0,
    0,
    0,
    1239,
    4380,
    6494,
    5104,
    1024,
    -3356,
    -5470,
    -4080,
    -1239,
    0,
    0,
    0,
    0,
]
SL_DRV = [  # uint8_t
    215,
    214,
    213,
    207,
    212,
    206,
    205,
    211,
    204,
    210,
    209,
    200,
]
SL_LV = [  # int16_t
    0,
    -870,
    -1843,
    -2304,
    -2970,
    -3558,
    -4992,
    -5350,
    -6093,
    -6912,
    -8627,
    -10496,
]
SL_PM = [  # uint16_t
    0,
    0,
    182,
    1638,
    64990,
    182,
    60257,
    59893,
    54431,
    50062,
    41324,
    40050,
]
ARRAYS = (
    ("int16_t", "sl_ci", SL_CI),
    ("int16_t", "sl_cq", SL_CQ),
    ("int16_t", "sl_adv", None),
    ("int16_t", "sl_map", SL_MAP),
    ("int16_t", "sl_smooth", SL_SMOOTH),
    ("uint8_t", "sl_drv", SL_DRV),
    ("int16_t", "sl_lv", SL_LV),
    ("uint16_t", "sl_pm", SL_PM),
)
LEVELS = ("SL_PEAK_MIN", "SL_QUIET", "SL_LATE", "SL_COMP", "SL_BOOST", "SL_FADE")  # a build may set its own


def adv():
    """Tyler's: round((f(gain) - dial) / rate * 65536 / 2), the held table read straight between points"""
    out = []
    for g in range(97):
        k = min(g // 8, len(HELD) - 2)
        (g0, f0), (g1, f1) = HELD[k], HELD[k + 1]
        f = f0 + (f1 - f0) * (g - g0) / (g1 - g0)
        out.append(round((f - DIAL_HZ) / RATE * 65536 / 2))
    assert all(a < 32768 for a in out)
    return out


def block_2m(f):
    """his tables_2m.py, from our fit f: the 2 m defines and tables"""
    # Below -25 dB, 2m.json flattened at APC=58 because int8 iqslice hit its -42 dB noise floor;
    # pa2m_slice.json measured APC=58 at -29.1 dB and APC=54 (0x36) at -41.6 dB median, so anchor
    # the lower tail to 54 at -40 dB and 58 at -30 dB while keeping >= -25 dB identical to 2m.json.
    kn = [-45.0, -40.0, -30.0] + list(f["KN"][3:])
    mv = [FLOOR_APC_2M, FLOOR_APC_2M, 58.0] + list(f["m"][3:])

    def total(lv):
        return np.clip(np.interp(lv, kn, mv) + f["kb"] * np.asarray(lv), FLOOR_APC_2M, 252)
    dt, sub, ahead = .25, .125, 8
    w = np.hanning(WID + 2)[1:-1]
    pad0 = (17 - WID) // 2
    w = np.r_[np.zeros(pad0), w / w.sum(), np.zeros(pad0)]
    pad = np.r_[0, w, 0]
    t = np.round(4096 * (w + EMPH * f["ts"] / (2 * dt) * (pad[2:] - pad[:-2]))).astype(int)
    t[ahead] += 4096 - t.sum()
    q12 = lambda v: int(round(4096 * v))   # noqa: E731
    two = {
        "SL_APC_MAX": "s->cap",
        "SL_REST_APC": str(int(round(float(total(-SPAN))))),
        "SL_KB": "0",
        "SL_UP": str(q12(sub * f["gu"])),
        "SL_DOWN": str(q12(sub * f["gd"])),
        "SL_TS": str(q12(1 - np.exp(-sub / f["ts"]))),
        "SL_BIAS": "s->top",
        "SL_TRIM": "(0)",
        "SL_CLIP": "SL_CLIP_2M",
        "SL_FLOOR": "(%d)" % round(-256 * SPAN),
    }
    return two, [round(128 * float(total(i - 40))) for i in range(50)], t.tolist()


def header():
    d = dict(DEFINES, SL_GAINS=str(len(adv())))
    d["SL_PEAK_MIN"] = str(round(int(DEFINES["SL_PEAK_MIN"]) + MIC_DB))
    d["SL_QUIET"] = str(round(int(DEFINES["SL_QUIET"]) + 256 * MIC_DB))
    d["SL_APC_MAX"] = str(APC_MAX_70)
    d["SL_FLOOR"] = "(sl_lv[SL_CODES - 1] + SL_BIAS)"
    two, map_2m, smooth_2m = block_2m(json.loads((MODELS / "2m.json").read_text()))
    lines = ["/* tools/k6_usbtx_tables.py: Tyler F. Carr's 0x4819 PA/driver tables (flux_radio",
             "   ssb_usb_tables_4819.h, 20e54b32) + 300-2800 Hz FIR (ssb_usb_tables.h, 2f5ac7f) with our",
             "   K6's held-FSK steps, mic levels, 70 cm APC cap and 2 m model (tools/k6_pa_models/2m.json).",
             "   Do not edit: run the tool. SPDX-License-Identifier: MIT */",
             "#include <stdint.h>"]
    for k, v in d.items():
        if k in two:
            continue
        if k in LEVELS:
            lines += ["#ifndef %s" % k, "#define %s %s" % (k, v), "#endif"]
        else:
            lines.append("#define %s %s" % (k, v))
    for ty, name, vals in ARRAYS:
        vals = adv() if vals is None else vals
        lines.append("static const %s %s[] = {" % (ty, name))
        lines += ["    %d," % v for v in vals]
        lines.append("};")
    lines += ["/* 2 m (s->vhf, set before sl_init with s->cap, the radio's low-power APC target): one driver",
              "   code, the APC target alone carrying the voice, on our fitted model; Q7 map */",
              "#define SL_BANDS 1",
              "#ifndef SL_CLIP_2M",
              "#define SL_CLIP_2M %d" % CLIP_2M,
              "#endif",
              "#ifndef SL_LATE_2M",
              "#define SL_LATE_2M %du" % LATE_2M,
              "#endif",
              "#define SL_HEAD %d" % HEAD,
              "#define SL_MAP_SHIFT (s->vhf ? 1 : 0)"]
    for name, vals in (("sl_map_2m", map_2m), ("sl_smooth_2m", smooth_2m)):
        lines.append("static const int16_t %s[] = {" % name)
        lines += ["    %d," % v for v in vals]
        lines.append("};")
    lines += ["#define SL_MAP (s->vhf ? sl_map_2m : sl_map)",
              "#define SL_SMOOTH (s->vhf ? sl_smooth_2m : sl_smooth)",
              "#define SL_DRV(c) (s->vhf ? sl_drv[0] : sl_drv[c])",
              "#define SL_LV(c) (s->vhf ? 0 : sl_lv[c])",
              "#define SL_PM(c) (s->vhf ? sl_pm[0] : sl_pm[c])",
              "#define SL_FULL_WORD (s->cap << 8 | 0xd7)"]
    for k, v in two.items():
        lines.append("#define %s (s->vhf ? %s : %s)" % (k, v, d[k]))
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else OUT
    out.write_text(header())
