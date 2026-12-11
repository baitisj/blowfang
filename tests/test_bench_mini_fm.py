"""tools/bench_mini_fm.py against synthetic module lines (no radio, no captures)."""
import math
import os
import sys

import numpy as np

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
import bench_mini_fm as fm


def aud_lines(x, cap=0):
    """FP_MODE 7's "fp a N IDX HEX" lines, 46 s16 words a line"""
    v = np.asarray(x, np.int16).view(np.uint16)
    return [f"   module 01:02:03.456: fp a {cap} {i} " + "".join(f"{w:04x}" for w in v[i:i + 46])
            for i in range(0, len(v), 46)]


def test_audio_tone_and_offset():
    n = np.arange(9400)
    x = -337 * 2.0 + 600 * np.sin(2 * math.pi * 1000 * n / fm.AUDIO_FS)   # 2 kHz high, a 1 kHz tone
    caps = fm.audio_caps(aud_lines(np.round(x)))
    off, tone, snr, dev = fm.tone_report(caps[0])
    assert abs(off - 2.0) < 0.01
    assert abs(tone - 1000) < 2
    assert snr > 40
    assert abs(dev - 600 / 337) < 0.05


def test_grab_real_carrier():
    n = np.arange(512)
    a = (3000 * np.cos(2 * math.pi * 50e3 * n / fm.FS)).astype(np.int32)
    lines = ["fp iq on 145750 1 -40 0"] + [
        "fp w 0 " + " ".join(f"{int(w) & 0xFFFFFFFF:08x}" for w in a[i:i + 16]) for i in range(0, 512, 16)]
    g = fm.dumps(lines)[0]
    assert g["khz"] == 145750 and g["pw"] == -40 and len(g["w"]) == 512
    f, db = fm.peak_real(fm.words_s32(g["w"]))
    assert abs(f - 50e3) < fm.FS / 512 and db > 20


def test_filter_rows_per_send():
    out = ["   module 10:00:10.000: fp cf stock -40 1000 500 0",
           "   module 10:00:11.000: fp cf n5 -38 1000 900 0",
           "   module 10:00:30.000: fp cf n5 -38 1000 900 0",          # after the send's ID: left out
           "   module 10:00:05.000: fp rs n5 10 -45"]
    log = ["$ pluto_bench.py send tone.wav --gain -42", "start 10:00:04Z", "end 10:00:25Z"]
    rs, rows = fm.filter_rows(out, log)
    assert rs == {"n5": [(10, -45)]}
    g, row = rows[0]
    assert g == -42 and row["stock"][2] == 1 and row["n5"][2] == 1
    assert abs(row["n5"][0] - 10 * math.log10(900 / 100)) < 1e-9


def test_hsfm_seconds():
    rows = fm.hsfm_seconds([
        "   module 03:40:30.000: fh sec=5 pw=-45 nz=95 ref=2400 sq=1 hv=1172 irq=1 ov=0 gap=41 rms=2040 pk=3400 st=1",
        "   module 03:40:52.182: fh ps 0 hv=1175 ov=0 gap=41 rms=1256 pk=4192 sq=1",
        "   module 03:40:52.282: fh play off st=7"])
    assert rows[0] == ("idle", {"sec": 5, "pw": -45, "nz": 95, "ref": 2400, "sq": 1, "hv": 1172, "irq": 1, "ov": 0,
                                "gap": 41, "rms": 2040, "pk": 3400, "st": 1})
    assert rows[1][0] == "play" and rows[1][1]["hv"] == 1175
    assert len(rows) == 2
