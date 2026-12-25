#!/usr/bin/env python3
"""Write c/k6/mod/usbtx_tables.h, the tables c/k6/mod/ssb_live_dsp.h runs on in the K6's USB
transceiver (c/k6/mod/usbtx.h): python3 tools/k6_usbtx_tables.py [OUT.h]

Everything but two things is Tyler F. Carr's table for the Orange K6, whose chip (FD6818, ID 0x4819)
and low power word (0xAAD7) are our K6's too: flux_radio c/k6/mod/ssb_usb_tables_4819.h at 20e54b32
(2026-12-23), made by his tools/ssb_live_tables.py from the Orange's driver codes, held-FSK table
and fitted PA-loop model, and used on 70 cm with the Orange's own mic. MIT.

What is ours:
- sl_adv, the phase each REG_70 gain moves the carrier by in half a slot, from our K6's own
  held-FSK table (fskhold.c, run k6-fskhold-b, 2026-12-25), with Tyler's formula and his 1200 Hz
  dial (the carrier 1200 Hz under the dial; usbtx.h's UV_TX_DIAL_HZ). It is within 15 Hz of his.
- the gain control's levels, SL_PEAK_MIN and SL_QUIET: our base's mic (c/common/mic.c) gives
  MIC_FS = 24000 at full scale, where his reader gives 7 x 6000 = 42000, so a voice reads 4.9 dB
  lower here. Both moved down by that; a build can set its own (-D SL_PEAK_MIN=, -D SL_QUIET=).
SPDX-License-Identifier: MIT"""
import math
import sys
from pathlib import Path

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
# Tyler's, as his header has them (SL_PEAK_MIN and SL_QUIET are then moved by MIC_DB)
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
    'SL_LATE': '8u',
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
    'SL_WINDOW': '13107',
}
SL_CI = [  # int16_t
    6,
    7,
    4,
    0,
    -1,
    6,
    19,
    32,
    37,
    30,
    13,
    -2,
    1,
    24,
    57,
    79,
    70,
    28,
    -27,
    -59,
    -45,
    11,
    69,
    81,
    17,
    -103,
    -218,
    -259,
    -198,
    -75,
    16,
    -16,
    -196,
    -448,
    -631,
    -622,
    -406,
    -110,
    50,
    -100,
    -565,
    -1131,
    -1442,
    -1171,
    -215,
    1210,
    2632,
    3518,
]
SL_CQ = [  # int16_t
    3,
    -1,
    -3,
    0,
    7,
    14,
    16,
    8,
    -9,
    -25,
    -30,
    -19,
    1,
    15,
    5,
    -33,
    -82,
    -115,
    -111,
    -69,
    -18,
    -1,
    -42,
    -132,
    -220,
    -248,
    -186,
    -62,
    48,
    64,
    -39,
    -206,
    -320,
    -275,
    -50,
    258,
    475,
    460,
    206,
    -117,
    -234,
    89,
    884,
    1911,
    2736,
    2922,
    2248,
    844,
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
LEVELS = ("SL_PEAK_MIN", "SL_QUIET")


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


def header():
    d = dict(DEFINES, SL_GAINS=str(len(adv())))
    d["SL_PEAK_MIN"] = str(round(int(DEFINES["SL_PEAK_MIN"]) + MIC_DB))
    d["SL_QUIET"] = str(round(int(DEFINES["SL_QUIET"]) + 256 * MIC_DB))
    lines = ["/* tools/k6_usbtx_tables.py: Tyler F. Carr's 0x4819 tables (flux_radio ssb_usb_tables_4819.h,",
             "   20e54b32) with our K6's held-FSK phase steps and mic levels. Do not edit: run the tool.",
             "   SPDX-License-Identifier: MIT */",
             "#include <stdint.h>"]
    for k, v in d.items():
        if k in LEVELS:
            lines += ["#ifndef %s" % k, "#define %s %s" % (k, v), "#endif"]
        else:
            lines.append("#define %s %s" % (k, v))
    for ty, name, vals in ARRAYS:
        vals = adv() if vals is None else vals
        lines.append("static const %s %s[] = {" % (ty, name))
        lines += ["    %d," % v for v in vals]
        lines.append("};")
    return "\n".join(lines) + "\n"


if __name__ == "__main__":
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else OUT
    out.write_text(header())
