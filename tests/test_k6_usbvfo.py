"""The upper-sideband VFO (c/k6/mod/usbvfo.c) on an emulated Cortex-M0 with the real keypad
matrix (test_k6_i2s run(..., keypad=...)): it starts on 144.200 MHz in the chip's zero-IF "USB"
(AF 5, REG_3D 0, the narrowest filter, squelch open), tunes by the step and by the side keys, steps
through the steps and the bands, takes a typed frequency, switches modes (CW listening under the
dial), reports PTT as needing a new base, and puts every register it touched back at EXIT.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, START, need_clang, run  # noqa: E402,F401

SRC = os.path.join(ROOT, "c", "k6", "mod", "usbvfo.c")
AF_DSB, AF_FM, AF_AM, AF_MUTE = 0x6540, 0x6140, 0x6740, 0x6040
BW_NARROWER = 0x3658
# the core's receive set-up before the module (Aura's FM): REG_47 muted, the AGC, the AFC on,
# the wide filter, the IF at 8.46 kHz, the squelch words
AURA = {0x47: 0x6040, 0x13: 0x03BE, 0x73: 0x0000, 0x7E: 0x302E, 0x43: 0x3028, 0x3D: 0x2AAB,
        0x4D: 0xA040, 0x4E: 0x5A42, 0x4F: 0x2E30, 0x78: 0x4F48}


def gpioa(ptt=()):
    """GPIOA: PA15 (POW_DET) low, the knob on; PA10 (PTT, the cable's receive line) high, low
    during the ptt spans (us)"""
    def rd(uc, off, size, st):
        if off != 0x10:
            return 0
        return 0 if any(a <= st["us"] < b for a, b in ptt) else 1 << 10
    return (0x48000000, 0x400, rd, lambda uc, off, size, value, st: None)


def taps(keys, t0=300_000, gap=250_000, hold=100_000):
    return [(t0 + i * gap, t0 + i * gap + hold, k) for i, k in enumerate(keys)]


def go(keys, ptt=(), level=18, regs=None, core=None):
    from modem import k6mod
    code, entry = k6mod.build(SRC)
    tunes = []
    lcd = {}
    r = {**START, **AURA, **(regs or {})}
    ret, said, regs, writes = run(r, code=(code, entry), level=level, lcd=lcd, keypad=keys,
                                  keys=[(a, b) for a, b, _ in keys],
                                  tune=lambda hz, wide, us: tunes.append((hz, wide, us)),
                                  count=300_000_000, mmio=[gpioa(ptt)], paint=True,
                                  core={"mv": 7900, **(core or {})})
    return ret, said, regs, writes, lcd, tunes


def last(lcd, line):
    return lcd["frames"][-1]["text"][line]


def frame_at(lcd, us):
    return [f for f in lcd["frames"] if f["us"] <= us][-1]


def test_builds_small():
    need_clang()
    from modem import k6mod
    code, _ = k6mod.build(SRC)
    assert len(code) < 5000          # far under a level-6 arena (11,776 B)


def test_starts_on_144200_usb_and_restores():
    need_clang()
    ret, said, regs, writes, lcd, tunes = go(taps(["X"]))
    assert ret == 0
    assert said[0] == "usbvfo 144.20000 USB" and said[-1] == "end"
    assert tunes[0][:2] == (144_200_000, 0)          # narrow (not FM)
    first = frame_at(lcd, 250_000)
    assert first["text"][1] == "144.200.00"
    assert first["big"] & 2                          # lines 1-2 in the big font
    assert first["text"][0].startswith("USB 2m") and first["text"][0].endswith("7.9V")
    assert "STEP 100Hz" in first["text"][3] and "AGC" in first["text"][3]
    w = [(reg, v) for reg, v, *_ in writes]
    assert (0x3D, 0) in w and (0x43, BW_NARROWER) in w and (0x47, AF_DSB) in w
    assert (0x4F, 0x7F7F) in w and (0x78, 0) in w    # squelch open
    for reg in (0x47, 0x13, 0x73, 0x7E, 0x43, 0x3D, 0x4D, 0x4E, 0x4F, 0x78):
        assert regs[reg] == AURA[reg], hex(reg)
    assert not any(reg in (0x30, 0x33, 0x36, 0x37) for reg, _ in w)


def test_tunes_by_step_side_keys_and_step_key():
    need_clang()
    keys = taps(["U", "U", "D", "A", "#", "U", "B", "X"])
    ret, said, regs, writes, lcd, tunes = go(keys)
    hz = [t[0] for t in tunes]
    # +100 +100 -100, +10 (side 1), step 500 Hz, +500, -10 (side 2)
    assert hz[1:] == [144_200_100, 144_200_200, 144_200_100, 144_200_110, 144_200_610, 144_200_600]
    assert "STEP 500Hz" in frame_at(lcd, keys[-1][0])["text"][3]
    assert frame_at(lcd, keys[-1][0])["text"][1] == "144.200.60"
    # every retune with the speaker off around it, and the narrow filter again after it
    w = [(reg, v) for reg, v, *_ in writes]
    assert w.count((0x43, BW_NARROWER)) >= len(tunes)


def test_bands_cycle_from_the_dial():
    need_clang()
    keys = taps(["N", "N", "N", "X"])
    ret, said, regs, writes, lcd, tunes = go(keys)
    assert [t[0] for t in tunes][1:] == [222_100_000, 432_100_000, 50_125_000]
    assert frame_at(lcd, keys[2][0] - 1)["text"][0].startswith("USB 70cm")
    assert frame_at(lcd, keys[3][0] - 1)["text"][0].startswith("USB 6m")


def test_typed_frequency():
    need_clang()
    keys = taps(list("432*1") + ["#"] + list("5") + ["D"] + list("50*3135") + ["M", "9", "#", "X"])
    ret, said, regs, writes, lcd, tunes = go(keys)
    hz = [t[0] for t in tunes]
    assert hz[1:] == [432_100_000, 50_313_500]
    assert frame_at(lcd, keys[3][0] - 1)["text"][1] == "432_"
    assert frame_at(lcd, keys[5][0] - 1)["text"][1] == "432.1_"
    assert frame_at(lcd, keys[5][0] - 1)["text"][5] == "#/MENU:GO EXIT:DROP"
    # 9 MHz is under what the K6 receives: refused with a note, the dial stays
    assert any("18-630" in f["text"][5] for f in lcd["frames"])


def test_modes_cw_listens_under_the_dial():
    need_clang()
    keys = taps(["W", "W", "W", "W", "X"])
    ret, said, regs, writes, lcd, tunes = go(keys)
    assert [(t[0], t[1]) for t in tunes][1:] == [(144_199_300, 0), (144_200_000, 0), (144_200_000, 1),
                                                 (144_200_000, 0)]
    afs = [v for reg, v, *_ in writes if reg == 0x47 and v != AF_MUTE]
    assert afs[:5] == [AF_DSB, AF_DSB, AF_AM, AF_FM, AF_DSB]
    assert frame_at(lcd, keys[0][0] + 200_000)["text"][0].startswith("CW 2m")
    assert regs[0x3D] == AURA[0x3D]


def test_gain_key_cycles_and_restores():
    need_clang()
    keys = taps(["*", "*", "*", "X"])
    ret, said, regs, writes, lcd, tunes = go(keys)
    g13 = [v for reg, v, *_ in writes if reg == 0x13]
    assert g13[:3] == [0x03FF, 0x03BE, 0x037E]
    assert "G-12" in frame_at(lcd, keys[3][0] - 1)["text"][3]
    assert regs[0x13] == AURA[0x13] and regs[0x7E] == AURA[0x7E]


def test_ptt_says_it_needs_a_new_base():
    need_clang()
    keys = taps(["X"], t0=1_500_000)
    ret, said, regs, writes, lcd, tunes = go(keys, ptt=[(400_000, 900_000)])
    assert "usbvfo ptt: receive only (USB TRX transmits)" in said
    assert any(f["text"][5] == "RECEIVE ONLY" for f in lcd["frames"])


def test_short_cable_bytes_are_not_ptt():
    need_clang()
    keys = taps(["X"], t0=1_000_000)
    blips = [(400_000 + 20_000 * i, 400_000 + 20_000 * i + 200) for i in range(20)]
    ret, said, regs, writes, lcd, tunes = go(keys, ptt=blips)
    assert not any("ptt" in s for s in said)


def test_level_6_image_plain_text():
    need_clang()
    ret, said, regs, writes, lcd, tunes = go(taps(["X"]), level=6)
    f = frame_at(lcd, 250_000)
    assert f["text"][1] == "144.200.00 MHz" and not f.get("big")
    assert f["text"][0].rstrip() == "USB 2m"


def test_stack_fits():
    need_clang()
    ret, said, regs, writes, lcd, tunes = go(taps(list("432*1") + ["#", "N", "W", "*", "M", "X"]))
    assert lcd["st"]["stack"] < 700, lcd["st"]["stack"]


def test_bench_build_logs_levels(tmp_path):
    need_clang()
    from modem import k6mod
    src = tmp_path / "usbvfo.c"
    src.write_text("#define UV_LOG_MS 500\n#define UV_RUN_MS 3000\n#define UV_HOME_HZ 145749000u\n"
                   + open(SRC).read().replace('"k6ui.h"', '"' + os.path.join(ROOT, "c", "k6", "mod", "k6ui.h") + '"')
                   .replace('"../k6_mod.h"', '"' + os.path.join(ROOT, "c", "k6", "k6_mod.h") + '"')
                   .replace('"../../common/bk_rx.inc"', '"' + os.path.join(ROOT, "c", "common", "bk_rx.inc") + '"'))
    code, entry = k6mod.build(str(src))
    lcd = {}
    ret, said, regs, writes = run({**START, **AURA, 0x6F: 0x0025}, code=(code, entry), level=18, lcd=lcd,
                                  keypad=[], keys=[], count=300_000_000, mmio=[gpioa()], core={})
    assert ret == 0 and said[0] == "usbvfo 145.74900 USB"
    lv = [s.split() for s in said if s.startswith("lv ")]
    assert 5 <= len(lv) <= 7 and all(v[2] == "-120" and v[3] == "37" for v in lv), lv


def test_locked_keypad_says_how_to_unlock():
    need_clang()
    ret, said, regs, writes, lcd, tunes = go(taps(["X"], t0=600_000), level=19, core={"locked": True})
    assert frame_at(lcd, 500_000)["text"][5] == "LOCKED: HOLD * 3S"
