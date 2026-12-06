"""The band surfing module (c/k6/mod/surf.c) on an emulated Cortex-M0, against the modelled
FD6818 receiver of test_k6_rxmap (RSSI restarts at -173 dBm on every tune and ramps as Phase 0
measured) and the real keypad matrix (test_k6_i2s run(..., keypad=...)): the bargraph on its lens
scale (the listening frequency always in the middle, 2.5 kHz bins within +-20 kHz, wider ones
out to the span) with its caret and ruler, peak jumps with the side keys, UP/DOWN moving the
scale, band and zoom keys, the band's edge, monitor, the squelch's open and hang, and EXIT
putting the audio path back. SPDX-License-Identifier: MIT"""
import os
import struct
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, START, need_clang, run  # noqa: E402
from test_k6_rxmap import FLOOR, Receiver  # noqa: E402

sys.path.insert(0, os.path.join(ROOT, "tools"))
import k6_screen  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "surf.c")
AUTO = os.path.join(ROOT, "c", "k6", "mod", "surfauto.c")
KEYS = os.path.join(ROOT, "c", "k6", "mod", "surfkeys.c")
FOREVER = 10**12
ARENA = 15408                   # the module arena of the level 13-15 images (the oldest on the
                                # radio; 16,688 since level 16): header + code + tag, then the
                                # state and the peaks. The 11,776 B voice images' arena held it
                                # until fine steps, AM FIX and CW (2026-12-06); EXPLORE's 5,376 B
                                # is too small since the axis and the narrow lens
C, KI, NV = 31, 8, 63           # the middle bin, the lens's bins each side, the bins on screen
SPANS = [40, 100, 200, 400, 1000, 2000, 4000, 10000]     # x 2.5 kHz: +-100 kHz .. +-25 MHz
SEVENTY = (430_000_000, 450_000_000)
# Aura's receive set-up for FM: the AGC table's top entry, REG_14 / REG_49 (AGC), REG_73 (AFC
# on), REG_7E (AGC, not fixed)
AURA = {0x13: 0x03BE, 0x14: 0x0019, 0x49: 0x2A38, 0x73: 0x0000, 0x7E: 0x302E}


LK = {40: (82, 60201), 100: (344, 11442), 200: (520, 6458), 400: (688, 4196), 1000: (906, 2620),
      2000: (1070, 1925), 4000: (1237, 1435), 10000: (1463, 991)}         # surf.c's LK, LG: the curve's ratio (Q12) and 256 a, per span


def lens(span=400):
    """each bin's offset from the middle (x 500 Hz), as surf.c's lens() works it out: a geometric
    curve, each step at least one unit"""
    k, g0 = LK[span]
    g, off = g0, [0]
    for _ in range(C):
        g += (g * k) >> 12
        off.append(max(off[-1] + 1, (g - g0 + 128) >> 8))
    return off


def scale(cen, span=400, band=SEVENTY):
    """the 63 bins' frequencies around cen, 0 outside the band"""
    off = lens(span)
    hz = [cen + (1 if i > C else -1) * 500 * off[abs(i - C)] for i in range(NV)]
    return [f if band[0] <= f <= band[1] else 0 for f in hz]


def bin_for(f, cen, span=400, band=SEVENTY):
    return min((abs(h - f), i) for i, h in enumerate(scale(cen, span, band)) if h)[1]


def labels(span=400):
    """line 5: the axis's labels, the span at each end and the lens's edges under their ticks"""
    k = span * 2.5
    t = (f"{k / 1000:g}M" if k >= 1000 else f"{k:g}k")
    line = list(" " * 21)
    line[0:1 + len(t)] = "-" + t
    line[20 - len(t):21] = "+" + t
    line[6:15] = "-20k +20k"
    return "".join(line)


class Bumpy(Receiver):
    """bumps: [(hz, dBm)] that show only in reads under 5 ms after a tune (the noise bumps bench
    run 1 jumped to on 2026-11-08), not in a settled read"""

    def __init__(self, signals, bumps):
        super().__init__(signals)
        self.bumps, self.now, self.wide, self.tunes, self.regs = bumps, 0, 1, [], {}

    def tune(self, hz, wide, us):
        super().tune(hz, wide, us)
        self.wide = wide
        self.tunes.append((us, hz))
        self.regs[0x43] = 0x3028 if wide else 0x4048   # (the firmware's tune writes the filter)

    def rssi(self, us):
        """the narrow filter passes +-6 kHz (the wide one +-12) and settles in ~20 ms (12); a
        fixed gain (REG_7E bit 15) moves the level by its dB from the AGC's top entry (0x03BE)"""
        from test_k6_rxmap import ramp, rssi_reg
        self.now = us
        g = ramp(us - self.t) if self.wide else ramp((us - self.t) * 12 // 20)
        lvl = max(-160, self.level(us) + self.gain_db())               # (REG_67 bottoms out)
        return rssi_reg(round(-173 + (lvl + 173) * g))

    def gain_db(self):
        r = self.regs
        if not r.get(0x7E, 0) & 0x8000:
            return 0
        return GAIN_DB[GAINS.index(r.get(0x13, 0x03BE))] + 7 if r.get(0x13, 0x03BE) in GAINS else 0

    def level(self, us):
        import math
        half = 3_000 if self.regs.get(0x43) == 0x3658 else 12_000 if self.wide else 6_000
        p = 10 ** (FLOOR / 10)
        for hz, dbm, a, b in self.sig:
            if abs(hz - self.f) <= half and a <= us < b:
                p += 10 ** (dbm / 10)
        if us - self.t < 5000:
            p += sum(10 ** (d / 10) for hz, d in self.bumps if abs(hz - self.f) <= half)
        return 10 * math.log10(p)


GAINS = [0x03FF, 0x03BE, 0x037E, 0x035E, 0x033E, 0x031E, 0x031C, 0x031A]   # surf_core.inc's
GAIN_DB = [0, -7, -12, -17, -22, -27, -33, -45]


# the title's glyphs (API level 9): the surfer, MON's speaker, HLD's pause
S, SPK, HLD = "\x80", "\x81", "\x82"


def title(left, mode="FM"):
    """the title line: left, then the demodulator at the far right (21 columns)"""
    return left + " " * (21 - len(left) - len(mode)) + mode


def rt_record(slot, rx_hz, call=b"", off=0, tx_tone=0, state=0xFFFC):
    """(slot, 64 bytes): an explorer repeater-table record as c/k6/rt.h lays it out (no CRC: surf
    doesn't check it)"""
    return slot, struct.pack("<HHIiHHHBBI16s10sBBBBHII", state, 1, rx_hz, off, 0, tx_tone, 0, 0, 0, 0,
                             b"", call, 0, 0, 0, 0, slot + 1, slot + 1, 0)


# GPIOA: SURF watches PA15 (POW_DET, high once the power knob opens: km_power_switch_off); it
# reads low here, the knob on
GPIOA_POWER_ON = (0x48000000, 0x400, lambda uc, off, size, st: 0, lambda uc, off, size, value, st: None)


def go(signals, keys, rx_hz=440_600_000, level=9, regs=None, src=SRC, bumps=(), table=()):
    from modem import k6mod
    code, entry = k6mod.build(src)
    m = Bumpy([(f, d, a, b) for f, d, a, b in signals], list(bumps))
    lcd = {}
    mem = bytearray(b"\xff" * 0x110000)
    for slot, rec in table:
        mem[64 * slot:64 * slot + 64] = rec
    r = {**START, **AURA, 0x67: m.rssi, 0x47: 0x6040, 0x43: 0x3028, **(regs or {})}
    m.regs = r
    ret, said, regs, writes = run(r, code=(code, entry), tune=m.tune, level=level, lcd=lcd, keypad=keys,
                                  spare=ARENA - 24 - len(code), count=3_000_000_000, rx_hz=rx_hz,
                                  flash={"mem": mem}, paint=True, mmio=[GPIOA_POWER_ON], live_regs=True)
    lcd["tunes"] = m.tunes
    return ret, said, regs, writes, lcd


def taps(keys, t0, gap=200_000, hold=100_000):
    """keys pressed one after another from t0 (us): [(from, to, key)]"""
    return [(t0 + i * gap, t0 + i * gap + hold, k) for i, k in enumerate(keys)]


AX = 27                         # the axis line's row; its ticks in rows 28 (all) and 29 (major)
ROWS = 30


def lit(frame, r, x):
    return bool(frame["wf"][r][x >> 3] & (0x80 >> (x & 7)))


def split(frame):
    """(the bars' pixels with the carets taken off, {bin: caret tip row}). A remembered peak's
    caret is XORed over the bars: its tip on both pixels of its bin in row r, its feet on the
    neighbours' near pixels in row r + 1. The bars fill both pixels of a bin alike, so only feet
    make a bin's two pixels differ: in a feet row, bin j's differ where c[j - 1] ^ c[j + 1] (c: a
    caret at that bin), and x 126 (past the last bin) is the last bin's right foot alone, which
    solves each row's carets exactly"""
    if "_split" in frame:
        return frame["_split"]
    g = [[lit(frame, r, x) for x in range(128)] for r in range(ROWS)]
    tips = {}
    for R in range(5, AX):         # (feet rows: a caret riding a full bar has its tip in row 4)
        d = [g[R][2 * j] != g[R][2 * j + 1] for j in range(NV)] + [g[R][126]]
        c = [False] * NV
        c[NV - 1] = d[NV]
        for i in range(NV - 3, -1, -2):
            c[i] = d[i + 1] ^ c[i + 2]
        c[1] = d[0]
        for i in range(3, NV, 2):
            c[i] = d[i - 1] ^ c[i - 2]
        for i in (i for i in range(NV) if c[i]):
            tips[i] = R - 1
            for x, r in ((2 * i, R - 1), (2 * i + 1, R - 1), (2 * i - 1, R), (2 * i + 2, R)):
                if 0 <= x < 128:
                    g[r][x] = not g[r][x]
    frame["_split"] = (g, tips)
    return g, tips


def height(frame, i):
    g = split(frame)[0]
    return sum(1 for r in range(6, AX) if g[r][2 * i])


def carets(frame):
    """the remembered peaks' carets: {bin: its height in px over the floor (1 .. 21: on top of a
    tall bar it rides above the bar)}"""
    return {i: AX - 2 - r for i, r in split(frame)[1].items()}


def ticks(frame, major=False):
    """the axis's ticks (x), all or the major ones, without the middle's (x 62-63)"""
    return {x for x in range(128) if x not in (62, 63) and lit(frame, AX + 1 + major, x)}


def caret(frame):
    """the caret's bin: the single pixel pair of its tip (row 3), near the middle"""
    row = frame["wf"][3]
    xs = [x for x in range(56, 72) if row[x >> 3] & (0x80 >> (x & 7))]
    return xs[0] // 2 if xs else None


def marks(frame):
    """the bins with a known-repeater mark (row 0)"""
    row = frame["wf"][0]
    return {x // 2 for x in range(0, 128, 2) if row[x >> 3] & (0x80 >> (x & 7))}


def sels(said):
    return [ln.split()[1] for ln in said if ln.startswith("sel ")]


def at(frames, us):
    return next(f for f in frames if f["us"] >= us)


@need_clang
@pytest.mark.parametrize("src", [SRC, AUTO, KEYS])
def test_builds_level_6_and_fits_the_store(src):
    from modem import k6mod
    code, entry = k6mod.build(src)
    assert k6mod.source_level(src) == 6 and entry == 16   # after its name
    # the arena, with the remembered peaks (128 x 8 B, the rest of the store) and room to grow
    # (the bitmap and the state: the stack)
    assert len(code) <= ARENA - 24 - 8 * 128 - 200
    assert len(code) <= 11776 - 24 - 8 * 128 - 200   # (the code alone still fits the old block)


def test_lens_scale_steps_grow_outward_and_end_on_the_span():
    for span in SPANS:
        off = lens(span)
        steps = [b - a for a, b in zip(off, off[1:])]
        assert abs(off[KI] * 500 - 20_000) <= 500                # the lens's edge on +-20 kHz
        assert off[C] * 500 == span * 2500                       # the last bin on the span
        assert all(st > 0 for st in steps)
        # log all the way (Jeff 2026-11-10): each step about a fixed ratio over the last, also
        # through the lens's edge (it was 2.5 kHz flat inside, then a jump)
        assert all(b >= a - 1 for a, b in zip(steps, steps[1:]))    # growing (whole units)
        assert steps[0] < steps[KI] <= 1.5 * steps[KI - 1] + 1     # no jump at the lens's edge
    assert lens(400)[C] * 500 == 1_000_000 and lens(400)[1] * 500 == 1500


@need_clang
def test_bench_build_surfs_by_itself_and_wraps():
    # 70cm from 440.600: peaks at 440.850 and 441.200, none above (the screen is +-1 MHz), so it
    # wraps to 430.000 and finds 430.300; then straight back up to 440.850, 10 MHz off the screen
    # but remembered (its caret still up: Jeff 2026-11-11), and round again
    sig = [(440_850_000, -80, 0, FOREVER), (441_200_000, -95, 0, FOREVER), (430_300_000, -90, 0, FOREVER)]
    ret, said, regs, writes, lcd = go(sig, [], src=AUTO)
    s = sels(said)
    assert s[:2] == ["440.8500", "441.2000"]                 # each with its confirming read
    lv = [ln.split()[2:] for ln in said if ln.startswith("sel ")][:2]
    assert lv[0][0] == "-80" and int(lv[0][1]) < -120 and int(lv[1][0]) > int(lv[1][1]) + 10
    assert s[2:6] == ["430.3000", "440.8500", "441.2000", "430.3000"] and said[-1].startswith("end sw=")
    assert lcd["st"]["us"] >= 60_000_000 and regs[0x47] == 0x6040
    # the last bargraph comes back as say lines (under 60 characters), and draws as the screen did
    assert all(len(ln) < 60 for ln in said)
    f = k6_screen.surf_frame(said)
    assert f is not None and len(f["heights"]) == NV
    last = lcd["frames"][-1]
    same = sum(height(f, i) == height(last, i) for i in range(NV))
    assert same >= NV - 4, same                             # (a last sweep)
    # every bin in the band draws
    cen = float(next(ln for ln in said if ln.startswith("bar ")).split()[1]) * 1e6
    assert all(f["heights"][i] >= 1 for i, h in enumerate(scale(round(cen))) if h)


@need_clang
def test_bargraph_peaks_side_keys_and_audio():
    sig = [(440_850_000, -70, 0, FOREVER), (441_200_000, -95, 0, FOREVER), (440_500_000, -105, 0, FOREVER)]
    keys = [(3_000_000, 3_200_000, "A"), (4_000_000, 4_200_000, "A"), (5_000_000, 5_200_000, "M"),
            (6_000_000, 6_200_000, "B"), (6_500_000, 6_700_000, "M"), (8_000_000, 8_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    assert said[0] == "surf 70cm 440.600 25k" and said[-1].startswith("end sw=") and ret > 0
    # SIDE1 twice: the -70 at 440.850 and then the -95 at 441.200; SIDE2 back to 440.850
    assert sels(said) == ["441.2000", "440.8500"]
    # the audio path, the AFC, the gain and the filter written only to be put back
    assert {r for r, _ in writes} == {0x47, 0x13, 0x73, 0x7E, 0x43} and regs[0x47] == 0x6040
    assert writes_of(writes, 0x43) == [0x3028]                         # (FM: never narrowed)
    assert all(regs[r] == v for r, v in AURA.items())
    spk = lcd["st"]["spk"]
    assert spk[0] == (0, 0) and spk[-1][1] == 0                          # speaker amp off again
    # opens on the first jump, once the moved scale has been swept
    assert 3_000_000 < spk[1][0] < 3_700_000 and spk[1][1] == 4
    fr = lcd["frames"]
    quiet = at(fr, 2_000_000)
    assert quiet["text"][0] == title(S + "70cm 25k")
    assert quiet["text"][1] == "440.6000 -137dBm"
    assert quiet["text"][5] == labels(400) == "-1M   -20k +20k   +1M"
    # the three signals stand out in order of level (a carrier between two wide bins lights
    # both), the rest is floor
    hs = {i: height(quiet, i) for i in range(NV)}
    b85, b12, b05 = (bin_for(f, 440_600_000) for f in (440_850_000, 441_200_000, 440_500_000))
    assert hs[b85] == 21 and 12 <= hs[b12] < 21 and 8 <= hs[b05]
    lit = {i for i, h in hs.items() if h > 1} - {C}
    assert {b85, b12, b05} <= lit and len(lit) <= 5, lit
    assert caret(quiet) == C
    on = at(fr, 3_700_000)
    assert on["text"][1] == "440.8500 -70dBm RX" and caret(on) == C
    assert on["text"][5] == labels(400)
    # the lens: the carrier fills the middle bins within the wide filter (+-12 kHz), and no
    # further (the narrow one, until Jeff saw its flat top on 2026-11-10: +-6)
    off = lens(400)
    assert all(height(on, i) >= 18 for i in range(NV) if off[abs(i - C)] * 500 <= 11_000)
    assert all(height(on, i) <= 2 for i in range(C - KI, C + KI + 1) if off[abs(i - C)] * 500 >= 13_000)
    assert at(fr, 5_100_000)["text"][1] == "441.2000 -95dBm RX"
    # the listening bar is drawn like the others, steady (it blinked until Jeff, 2026-11-10)
    rx = [f for f in fr if f["text"][1] == "440.8500 -70dBm RX"]
    assert len(rx) >= 2 and all(height(f, C) >= 20 for f in rx)


@need_clang
def test_side_keys_skip_bumps_a_settled_read_doesnt_confirm():
    # bumps at 440.700 and 441.000 in the quick reads only; the station at 441.200 is real
    sig = [(441_200_000, -95, 0, FOREVER)]
    # (MENU 0.8 s after each jump: a jump onto a station sweeps the moved scale before the audio)
    keys = taps("AM", 2_000_000, gap=800_000) + taps("BM", 4_000_000, gap=800_000) + [(6_000_000, 6_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys, bumps=[(440_700_000, -90), (441_000_000, -90)])
    fr = lcd["frames"]
    hs = {i: height(at(fr, 1_900_000), i) for i in range(NV)}
    assert hs[bin_for(440_700_000, 440_600_000)] > 8                # the bumps do show as bars
    assert hs[bin_for(441_000_000, 440_600_000)] > 8
    # a settled read never confirmed them: no caret (the station has one)
    cs = carets(at(fr, 1_900_000))
    assert bin_for(441_200_000, 440_600_000) in cs
    assert not {bin_for(440_700_000, 440_600_000), bin_for(441_000_000, 440_600_000)} & set(cs)
    got = sels(said)
    assert got[0] == "441.2000"                              # SIDE1 skips them
    assert got[1] not in ("441.0000", "440.7000")            # SIDE2 too (it hunts on down the band)


@need_clang
def test_known_repeaters_marked_and_named():
    # the explorer's table: 440.850 simplex (AG7EW), 441.200 +5 MHz tone 103.5 (N0CALL), a replaced
    # record at 441.000 and one off the scale (443.525); the bar visits the first two
    table = [rt_record(0, 440_850_000, b"AG7EW"), rt_record(1, 441_000_000, b"OLD", state=0xFFF8),
             rt_record(70, 441_200_000, b"N0CALL", 5_000_000, 1035), rt_record(900, 443_525_000, b"FAR")]
    sig = [(440_850_000, -70, 0, FOREVER), (441_200_000, -95, 0, FOREVER)]
    keys = taps("A", 3_000_000) + taps("A", 4_000_000) + [(5_500_000, 5_800_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys, table=table)
    fr = lcd["frames"]
    quiet = at(fr, 2_000_000)
    assert marks(quiet) == {bin_for(440_850_000, 440_600_000), bin_for(441_200_000, 440_600_000)}
    assert quiet["text"][5] == labels(400)                  # bar on 440.600: not a known one
    on = at(fr, 3_700_000)
    assert on["text"][5] == "AG7EW" and C in marks(on)
    assert marks(on) == {C, bin_for(441_200_000, 440_850_000)}
    assert at(fr, 4_700_000)["text"][5] == "N0CALL +5.0 103.5"


@need_clang
def test_up_down_move_the_scale_with_the_middle():
    keys = taps("U" * 33 + "M", 1_000_000) + taps("DM", 9_000_000) + [(10_000_000, 10_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    assert sels(said) == ["441.4250", "441.4000"]           # 33 channels of 25 kHz up, one down
    fr = lcd["frames"]
    assert at(fr, 900_000)["text"][1].startswith("440.6000 ")
    late = at(fr, 8_500_000)
    assert late["text"][1].startswith("441.4250 ") and late["text"][5] == labels(400)
    assert caret(late) == C                                 # the bar stays in the middle
    # a station's bar moves with the scale at once (each bin keeps the old level nearest it)
    keys = taps("UUUU", 2_000_000) + [(3_500_000, 3_800_000, "X")]
    ret, said, regs, writes, lcd = go([(441_200_000, -95, 0, FOREVER)], keys)
    fr = lcd["frames"]
    assert height(at(fr, 1_900_000), bin_for(441_200_000, 440_600_000)) > 15
    # (drawn at once after the press: the old bin's loudest read can land one bin off)
    moved = next(f for f in fr if f["text"][1].startswith("440.7000 "))
    b = bin_for(441_200_000, 440_700_000)
    assert max(height(moved, j) for j in (b - 1, b, b + 1)) > 15


@need_clang
def test_axis_ticks_show_the_frequency_intervals():
    keys = taps("3", 2_000_000) + taps("1", 3_000_000) + taps("1", 4_000_000) + [(5_000_000, 5_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    every = [5, 10, 15, 20] + list(range(30, 100, 10)) + list(range(100, 1000, 100)) + [1000, 2000, 3000, 4000, 5000]

    def want(cen, span, major=False):
        xs = set()
        for v in every:
            if major and v not in (20, 100, 1000):
                continue
            o = 1000 * v
            if o > 2500 * span:
                break
            for e in (-1, 1):
                d = [(abs(h - (cen + e * o)), i) for i, h in enumerate(scale(cen, span)) if h]
                dist, j = min(d)
                lens_ = lens(span)
                a = abs(j - C)
                step = 500 * (lens_[a + 1] - lens_[a] if a < C else lens_[C] - lens_[C - 1])
                if 2 * dist <= step:
                    xs.add(2 * j + (e > 0))
        return xs

    one = at(fr, 1_500_000)                                   # +-1 MHz
    assert ticks(one) == want(440_600_000, 400) and ticks(one, True) == want(440_600_000, 400, True)
    assert {46, 79} <= ticks(one, True)                      # +-20 kHz, the lens's edges, are major
    assert all(lit(one, AX, x) for x in range(126))          # the axis line under every bin
    assert one["text"][5] == labels(400)
    two = at(fr, 2_500_000)                                   # 3: +-2.5 MHz
    assert two["text"][5] == labels(1000) == "-2.5M -20k +20k +2.5M"
    assert ticks(two) == want(440_600_000, 1000) and ticks(two, True) == want(440_600_000, 1000, True)
    half = at(fr, 4_500_000)                                  # 1, 1: +-500 kHz
    assert half["text"][5] == labels(200) == "-500k -20k +20k +500k"
    assert ticks(half) == want(440_600_000, 200)


@need_clang
def test_band_and_zoom_keys():
    keys = taps("N", 1_000_000) + taps("1", 3_000_000) + taps("3", 5_000_000) + taps("NNNNNN", 7_000_000) \
        + [(9_000_000, 9_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    gm = (462_550_000, 467_725_000)
    gmrs = at(fr, 2_000_000)
    assert gmrs["text"][0] == title(S + "GMRS 12.5k")
    assert gmrs["text"][1].startswith("465.1375 ")          # mid-band, on the 12.5 kHz raster
    assert gmrs["text"][5] == labels(1000)                  # +-2.5 MHz
    assert at(fr, 4_000_000)["text"][5] == labels(400)      # 1: +-1 MHz
    assert at(fr, 4_000_000)["text"][1].startswith("465.1375 ")           # the middle stays
    assert at(fr, 6_000_000)["text"][5] == labels(1000)
    # six more: marine/WX, airband, CUSTOM, 2m, 1.25m, 70cm
    assert at(fr, 8_500_000)["text"][0] == title(S + "70cm 25k")
    assert at(fr, 8_500_000)["text"][1].startswith("440.0000 ")


def writes_of(writes, reg):
    return [v for r, v in writes if r == reg]


@need_clang
def test_airband_listens_in_am_and_other_bands_in_fm():
    # Jeff 2026-11-10: "add air band (AM)". Receive only: no TX call exists at level 6.
    sig = [(127_500_000, -80, 3_000_000, 5_000_000)]
    keys = taps("NNN", 1_000_000, gap=400_000) + taps("N", 6_000_000) + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    air = at(fr, 2_500_000)
    assert air["text"][0] == title(S + "AIR 25k", "AM") and air["text"][1].startswith("127.5000 ")
    assert at(fr, 4_000_000)["text"][1] == "127.5000 -80dBm RX"
    # AM (AF 7, AFC off) on the way in, FM (Aura's REG_73) on the way out; Aura's AM AGC left
    # out (REG_14 / 49: the RSSI never rose with it on 2026-11-06)
    assert 0x6740 in writes_of(writes, 0x47)
    assert 0x10 in writes_of(writes, 0x73)
    assert not {0x14, 0x49} & {r for r, _ in writes}
    user = at(fr, 6_500_000)                 # BAND after airband: CUSTOM, the custom range (FM)
    assert user["text"][0] == title(S + "CUSTOM 25k") and user["text"][1].startswith("539.0000 ")
    assert regs[0x73] == 0 and regs[0x14] == 0x0019 and regs[0x49] == 0x2A38
    i = max(j for j, (r, v) in enumerate(writes) if v == 0x6740)
    assert writes_of(writes[i:], 0x73)[0] == 0                   # back to FM after airband


@need_clang
def test_key_4_cycles_fm_dsb_am_cw_and_a_band_resets_it():
    # Jeff 2026-11-11: "since the 4 key isn't used, pressing it should go from FM to DSB to AM";
    # CW after AM since 2026-12-06 (it opens the squelch: monitor's glyph, and shuts it after).
    # DSB = the firmwares' "USB": REG_47 AF 5 at the zero IF (REG_3D 0), the AFC off
    sig = [(440_600_000, -80, 0, FOREVER)]
    keys = taps("4", 1_000_000) + taps("4", 2_000_000) + taps("9", 3_000_000) + taps("4", 4_000_000) \
        + taps("4", 5_000_000) + taps("N", 6_000_000) + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys, regs={0x3D: 0x2AAB})
    fr = lcd["frames"]
    assert at(fr, 1_500_000)["text"][0] == title(S + "70cm 25k", "DSB") and at(fr, 1_300_000)["text"][5] == "DSB"
    assert at(fr, 2_500_000)["text"][0] == title(S + "70cm 25k", "AM")
    assert at(fr, 3_500_000)["text"][0] == title(S + "70cm 25k G0", "AM")   # the fixed gain
    assert at(fr, 4_500_000)["text"][0] == title(S + "70cm 25k " + SPK + " G0", "CW")
    assert at(fr, 5_500_000)["text"][0] == title(S + "70cm 25k G0")         # FM again: the band's own
    assert at(fr, 6_500_000)["text"][0] == title(S + "GMRS 12.5k G0")      # a new band: its demodulator
    assert writes_of(writes, 0x3D) == [0, 0x2AAB, 0, 0x2AAB, 0x2AAB, 0x2AAB]   # (and at EXIT)
    i = writes.index((0x3D, 0))
    assert 0x10 in writes_of(writes[i:], 0x73)[:1]               # the AFC off with DSB
    assert 0x6540 in writes_of(writes, 0x47) and 0x6740 in writes_of(writes, 0x47)
    assert regs[0x3D] == 0x2AAB and regs[0x73] == 0 and regs[0x47] == 0x6040


@need_clang
def test_step_key_cycles_the_steps_and_a_band_resets_it():
    # Jeff 2026-11-10: # goes through the common steps; a band change goes back to its default
    keys = taps("#", 1_000_000) + taps("UM", 2_000_000) + taps("##", 3_000_000, gap=400_000) + taps("UM", 4_000_000) \
        + taps("#", 5_000_000) + taps("N", 6_000_000) + [(7_500_000, 7_800_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    assert at(fr, 1_300_000)["text"][0] == title(S + "70cm 50k")
    assert at(fr, 1_300_000)["text"][5] == "step 50k"
    assert at(fr, 4_000_000)["text"][0] == title(S + "70cm 1k")      # 100k, then round to 1k (Jeff 11-11)
    assert at(fr, 5_300_000)["text"][0] == title(S + "70cm 5k")
    assert sels(said) == ["440.6500", "440.6510"]               # one 50 kHz step, one of 1 kHz
    keys = taps("#####", 1_000_000, gap=400_000) + taps("UM", 3_000_000) + [(4_000_000, 4_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    assert sels(said) == ["440.60625"]                          # 6.25 kHz: five decimals
    assert at(lcd["frames"], 3_700_000)["text"][1].startswith("440.60625 ")
    gm = at(fr, 7_000_000)
    assert gm["text"][0] == title(S + "GMRS 12.5k")


@need_clang
def test_key_5_goes_to_the_band_centre():
    keys = taps("5M", 1_000_000) + [(2_000_000, 2_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys, rx_hz=432_100_000)
    assert sels(said) == ["440.0000"]


@need_clang
def test_gain_keys_fix_the_gain_and_8_gives_back_the_agc():
    # Jeff 2026-11-10: 7 decrease, 8 auto, 9 increase fixed gain
    keys = taps("9", 1_000_000) + taps("77", 2_000_000, gap=400_000) + taps("8", 3_000_000) + taps("7", 4_000_000) \
        + [(5_000_000, 5_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    assert writes_of(writes, 0x13)[:4] == [0x03FF, 0x03BE, 0x037E, 0x03BE]   # top, -7, -12, auto
    assert writes_of(writes, 0x7E)[:4] == [0xB02E, 0xB02E, 0xB02E, 0x302E]
    assert at(fr, 1_300_000)["text"][0] == title(S + "70cm 25k G0") and at(fr, 1_300_000)["text"][5] == "gain 0 dB"
    assert at(fr, 2_600_000)["text"][0] == title(S + "70cm 25k G-12")
    assert at(fr, 3_300_000)["text"][0] == title(S + "70cm 25k") and at(fr, 3_300_000)["text"][5] == "gain auto"
    assert at(fr, 4_300_000)["text"][0] == title(S + "70cm 25k G-7")      # 7 from auto: just under the top
    assert regs[0x13] == 0x03BE and regs[0x7E] == 0x302E        # put back at EXIT


@need_clang
def test_side_key_with_no_peak_stays():
    # no remembered peak that way: "no peak", and the middle never moves
    keys = taps("A", 2_000_000) + taps("B", 3_000_000) + [(5_000_000, 5_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys, rx_hz=448_000_000)
    fr = lcd["frames"]
    assert at(fr, 2_300_000)["text"][5] == "no peak" and at(fr, 3_300_000)["text"][5] == "no peak"
    assert all(f["text"][1].startswith("448.0000 ") for f in fr)
    assert not any(carets(f) for f in fr)


@need_clang
def test_a_transient_leaves_a_caret_the_side_key_jumps_to():
    # Jeff 2026-11-11: signals go away when people stop keying; a caret over each peak heard lately
    # floats up while it is heard and slowly falls; SIDE1 / SIDE2 jump to the carets, not to what
    # is on the air at the press. 441.200 keys up for 1.5 s; 440.850 is on all the time.
    sig = [(441_200_000, -90, 1_500_000, 3_000_000), (440_850_000, -80, 0, FOREVER)]
    keys = taps("AM", 6_000_000, gap=600_000) + taps("AM", 7_500_000, gap=600_000) + [(9_000_000, 9_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    b12, b85 = bin_for(441_200_000, 440_600_000), bin_for(440_850_000, 440_600_000)
    # (a sweep of +-1 MHz takes ~0.6 s here, each lifts a caret 8 px; at the start's fall, 1 min
    # for the whole 19 px, it falls 1 px in ~3 s)
    before, heard, later = (carets(at(fr, t)) for t in (1_400_000, 3_400_000, 5_700_000))
    assert b12 not in before and b85 in before
    assert heard[b12] >= 14                                   # lifted by every sweep it was in
    assert 0 < later[b12] < heard[b12]                        # falling since it stopped
    assert later[b85] >= 17                                   # still on the air: kept up
    # SIDE1 from 440.600: 440.850 (the nearest caret above), then 441.200, quiet for 3 s by then
    assert sels(said) == ["440.8500", "441.2000"]
    assert at(fr, 8_000_000)["text"][1].startswith("441.2000 ")
    assert "RX" not in at(fr, 8_000_000)["text"][1]           # (nothing there now: no audio)


@need_clang
def test_side_keys_hop_between_remembered_peaks_after_they_stop():
    # two short overs, both gone before the presses: SIDE1 to the one above, SIDE2 past the start
    # (no caret there) to the one below, SIDE2 again: none further down, SIDE1: the one above
    sig = [(441_200_000, -90, 500_000, 2_000_000), (440_400_000, -95, 500_000, 2_000_000)]
    keys = taps("AM", 4_000_000, gap=500_000) + taps("BM", 5_000_000, gap=500_000) \
        + taps("BM", 6_000_000, gap=500_000) + taps("AM", 7_000_000, gap=500_000) + [(8_000_000, 8_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    assert sels(said) == ["441.2000", "440.4000", "440.4000", "441.2000"]
    assert at(lcd["frames"], 6_200_000)["text"][5] == "no peak"
    # the state, the bitmap and the peaks live in the module store's free RAM, not on the stack:
    # the emulator counts only the module's own frames, and with 2,016 B of them the K6's 2,280 B
    # ran out under Aura's calls (stack_free=0, a reboot at EXIT, 2026-11-11 08:08Z)
    assert lcd["st"]["stack"] <= 600, lcd["st"]["stack"]


@need_clang
def test_keys_answer_at_once_even_during_a_refresh_sweep():
    # Jeff 2026-11-11: jumps and UP / DOWN took a long time. Parked on a carrier, a refresh sweep
    # (every 5 s, ~0.6 s here, 1-2 s on the radio) held the keys until it ended. Now a key cuts any
    # sweep short and the screen redraws at once: A/B presses every 0.7 s, some during refreshes
    sig = [(440_600_000, -80, 0, FOREVER)]
    t = [1_500_000 + 700_000 * n for n in range(14)]
    keys = [(a, a + 100_000, "W") for a in t] + [(12_000_000, 12_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    notes = ["fall 5m", "fall 20m", "fall 15s", "fall 1m"]
    for n, a in enumerate(t):
        f = next(f for f in fr if f["us"] >= a and f["text"][5] == notes[n % 4])
        assert f["us"] - a < 100_000, (n, f["us"] - a)
    assert "RX" in at(fr, 11_000_000)["text"][1]              # still parked on it


@need_clang
def test_a_jump_onto_a_live_signal_opens_the_audio_quickly():
    # the moved scale's lens only (17 reads) before the audio, not the whole sweep
    sig = [(440_850_000, -80, 0, FOREVER)]
    keys = taps("A", 3_000_000) + [(5_000_000, 5_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    spk = lcd["st"]["spk"]
    assert spk[1][1] == 4 and 3_000_000 < spk[1][0] < 3_200_000, spk
    on = at(lcd["frames"], 3_300_000)
    assert on["text"][1] == "440.8500 -80dBm RX"


@need_clang
def test_a_jump_to_the_weaker_of_two_close_stations_stays_there():
    # Jeff 2026-11-11 on the radio: with two peaks near each other "it jumps from one back to the
    # previous". The refine after a jump moved to the loudest channel anywhere in the lens
    # (+-20 kHz), so a jump to the weaker of two stations 25 kHz apart was pulled straight back.
    # Now a caret a fine bin heard is its channel (no refine); a coarse one refines within its
    # bin. (Parked on 440.850, 440.875's caret comes with the first refresh, ~5 s on.)
    sig = [(440_850_000, -70, 0, FOREVER), (440_875_000, -90, 0, FOREVER)]
    keys = taps("AM", 3_000_000, gap=700_000) + taps("AM", 10_000_000, gap=700_000) \
        + taps("BM", 12_000_000, gap=700_000) + taps("AM", 14_000_000, gap=700_000) + [(16_000_000, 16_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    assert sels(said) == ["440.8500", "440.8750", "440.8500", "440.8750"]
    assert at(lcd["frames"], 11_000_000)["text"][1] == "440.8750 -90dBm RX"


@need_clang
def test_far_out_stations_near_each_other_each_get_a_caret():
    # Jeff 2026-11-11 on GMRS (+-2.5 MHz): the side keys passed a -75 dBm station at 463.950 next
    # to one at 463.6375. A wide outer bin's peak matched any caret within half its width
    # (hundreds of kHz there); its place is known to SUB_HZ (20 kHz) from the reads across it
    sig = [(463_637_500, -84, 0, FOREVER), (463_950_000, -75, 0, FOREVER)]
    keys = taps("AM", 4_000_000, gap=700_000) + taps("AM", 6_000_000, gap=700_000) + [(8_000_000, 8_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys, rx_hz=463_000_000)
    assert sels(said) == ["463.6375", "463.9500"]


@need_clang
def test_a_peak_whose_check_failed_is_checked_again():
    # a station that was off at its settled read (here: quick-read noise there first, the station
    # keys up at 4 s) gets its caret after a few more sweeps hear it, not after the noise's
    # unconfirmed entry has fallen (up to 8.5 min at the slowest fall)
    sig = [(441_000_000, -85, 4_000_000, FOREVER)]
    keys = taps("WW", 1_000_000, gap=400_000) + [(12_000_000, 12_300_000, "X")]    # (fall 20 min)
    ret, said, regs, writes, lcd = go(sig, keys, bumps=[(441_000_000, -95)])
    fr = lcd["frames"]
    b = bin_for(441_000_000, 440_600_000)
    assert b not in carets(at(fr, 3_900_000))                 # the noise: no caret
    assert b in carets(at(fr, 11_000_000))


@need_clang
def test_a_station_that_opens_the_squelch_on_the_bar_gets_its_caret_at_once():
    # Jeff 2026-11-11: 464.500 played on the bar and its bar stood tall, but it never got a caret
    # (its one confirm read landed between overs). Quick-read noise on the bar's channel first
    # leaves an unconfirmed entry; when the station keys up there, the squelch opening confirms it
    # at once, not after NBAD more sweeps (while parked, a refresh sweep only every 5 s)
    sig = [(440_600_000, -85, 4_000_000, FOREVER)]
    ret, said, regs, writes, lcd = go(sig, [(7_000_000, 7_300_000, "X")], bumps=[(440_600_000, -95)])
    fr = lcd["frames"]
    assert C not in carets(at(fr, 3_900_000))
    spk = lcd["st"]["spk"]
    t_on = next(t for t, v in spk if v)
    assert 4_000_000 <= t_on < 4_300_000
    assert C in carets(at(fr, t_on + 200_000))


@need_clang
def test_a_station_that_pulses_gets_its_caret_from_the_sweep_that_heard_it():
    # Jeff 2026-11-12: an FSK station on 464.495 (0.3 s bursts about once a second; -87 dBm on a
    # burst, 38 dB over the floor) never got a caret. Its one settled read came after the sweep,
    # 0.1-2.5 s after the sweep heard it, between bursts every time. Now the sweep reads a rising
    # bin settled at once, while the burst is still on: a lens bin, and a wide bin at its first
    # sub-read that rises. Bursts one channel up (just past the lens) and 400 kHz up (a wide bin),
    # the middle quiet so surf sweeps on; then SIDE1 goes there (main's surf.c: "no peak")
    for f0 in (440_625_000, 441_000_000):
        sig = [(f0, -85, t, t + 300_000) for t in range(1_000_000, 12_000_000, 1_000_000)]
        keys = taps("AM", 10_000_000, gap=600_000) + [(12_000_000, 12_300_000, "X")]
        ret, said, regs, writes, lcd = go(sig, keys)
        assert bin_for(f0, 440_600_000) in carets(at(lcd["frames"], 9_500_000)), f0
        assert sels(said) == [f"{f0 / 1e6:.4f}"]
        assert lcd["st"]["stack"] <= 600, lcd["st"]["stack"]


@need_clang
def test_after_band_a_busy_centre_still_gets_the_other_stations_carets_at_once():
    # Jeff 2026-11-12: after BAND no carets came until UP / DOWN. With the new band's centre busy,
    # surf parked on it before any whole sweep, and the first refresh came 5 s on. Now a window
    # with no whole sweep yet sweeps at once (from 70 cm to GMRS; 466.000 is the other station)
    gmrs = (462_550_000, 467_725_000)
    sig = [(465_137_500, -80, 0, FOREVER), (466_000_000, -85, 0, FOREVER)]
    ret, said, regs, writes, lcd = go(sig, taps("N", 1_000_000) + [(5_000_000, 5_300_000, "X")])
    fr = lcd["frames"]
    assert at(fr, 2_500_000)["text"][1] == "465.1375 -80dBm RX"
    b = bin_for(466_000_000, 465_137_500, span=1000, band=gmrs)
    t = next(f["us"] for f in fr if f["us"] > 1_000_000 and b in carets(f))
    assert t - 1_000_000 < 2_500_000, t


@need_clang
def test_mar_wx_opens_on_the_weather_channels():
    # Jeff 2026-11-12: on MAR/WX peaks took a long time to show. Its centre, 159.275 at +-1 MHz,
    # had neither NOAA weather (162.400-162.550) nor most of marine on screen. BAND now opens it on
    # 162.475, where the weather stations' carets come in the first sweeps; 5 goes back there
    mar = (156_000_000, 162_550_000)
    sig = [(162_400_000, -100, 0, FOREVER), (162_550_000, -95, 0, FOREVER)]
    keys = taps("NN", 1_000_000, gap=400_000) + taps("DDD5", 6_000_000) + [(8_000_000, 8_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    assert at(fr, 2_000_000)["text"][0] == title(S + "MAR/WX 25k")
    assert at(fr, 2_000_000)["text"][1].startswith("162.4750 ")
    got = {}
    for f in fr:
        for hz in (162_400_000, 162_550_000):
            b = bin_for(hz, 162_475_000, band=mar)        # (a bar two bins wide: its caret on either)
            if hz not in got and f["us"] > 1_400_000 and {b - 1, b, b + 1} & set(carets(f)):
                got[hz] = f["us"] - 1_400_000
    assert set(got) == {162_400_000, 162_550_000} and max(got.values()) < 1_500_000, got
    assert at(fr, 7_500_000)["text"][1].startswith("162.4750 ")


@need_clang
def test_title_has_the_surfer_and_the_mode_always_at_the_right():
    # Jeff 2026-11-12: on airband 4 went "FM air", "DSB air", "SURF air": the band's own mode
    # showed as SURF. Now a surfer glyph (rider F) starts the title and FM / AM / DSB always sits
    # at the far right; MON is a speaker glyph (S2b). In the busiest title the gain drops its G
    keys = taps("N", 1_000_000) + taps("*", 1_500_000) + taps("977", 2_000_000, gap=400_000) \
        + taps("4", 3_400_000) + [(4_200_000, 4_500_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    assert at(fr, 500_000)["text"][0] == title(S + "70cm 25k")
    busy = at(fr, 3_800_000)
    assert busy["text"][0] == title(S + "GMRS 12.5k " + SPK + " -12", "DSB")
    assert len(busy["glyphs"]) == 3
    fb = k6_screen.render(busy)
    rider = ["...##.", "...##.", ".####.", "#..#.#", "...#..", "..#.#.", ".#..##", ".####.", "##...."]
    assert ["".join("#" if not fb[1 + r][x] else "." for x in range(6)) for r in range(9)] == rider
    assert all(fb[r][6] for r in range(11))          # a lit column between him and the band's name
    assert all(fb[r][x] for r in (0, 10) for x in range(6))    # the bar's own rows stay lit
    x = 6 * 12                                       # the speaker's cell (13th), from a pixel left
    spk = ["...#..", "...#.#", "..##..", "####.#", "####.#", "####.#", "..##..", "...#.#", "...#.."]
    assert ["".join("#" if not fb[1 + r][x + c] else "." for c in range(6)) for r in range(9)] == spk


@need_clang
def test_title_on_an_image_before_level_9_is_plain_text():
    # an image without lcd_glyphs (the emulator fails a call to it below level 9): '~' for the
    # surfer, '*' for MON, '=' for HLD
    keys = taps("*", 1_000_000) + taps("*0", 2_000_000) + [(3_000_000, 3_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys, level=8)
    fr = lcd["frames"]
    assert at(fr, 500_000)["text"][0] == title("~70cm 25k")
    assert at(fr, 1_500_000)["text"][0] == title("~70cm 25k *")
    assert at(fr, 2_700_000)["text"][0] == title("~70cm 25k =")
    assert all(not f["glyphs"] for f in fr)


@need_clang
def test_a_b_key_sets_the_fall_and_a_fallen_caret_is_not_hoppable():
    # A/B cycles the fall: 1 min (the start), 5 min, 20 min, 15 s. At 15 s a full caret is down in
    # ~15 s, and then SIDE1 finds nothing
    sig = [(441_200_000, -90, 500_000, 2_000_000)]
    keys = taps("WWW", 2_500_000, gap=400_000) + taps("A", 21_000_000) + [(22_000_000, 22_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    assert [at(fr, t)["text"][5] for t in (2_700_000, 3_100_000, 3_500_000)] == ["fall 5m", "fall 20m", "fall 15s"]
    b12 = bin_for(441_200_000, 440_600_000)
    # while it is on, its caret rides on top of its (full) bar: inside it the caret was a notch
    # Jeff couldn't see (2026-11-11); then it follows the bar down (3 dB a sweep) and falls on
    on = at(fr, 1_700_000)
    assert height(on, b12) == AX - 6 and split(on)[1][b12] == 4    # tip in row 4, over the bar
    h = [carets(at(fr, t)).get(b12, 0) for t in (5_600_000, 10_600_000, 12_900_000, 20_000_000)]
    assert h[0] > h[1] > h[2] > 0 and h[3] == 0, h            # 5 s: 50 x 1/8 px, about 6 px
    assert 5 <= h[0] - h[1] <= 7
    assert at(fr, 21_300_000)["text"][5] == "no peak"
    assert all(f["text"][1].startswith("440.6000 ") for f in fr)


@need_clang
def test_band_edge_leaves_the_bins_past_it_empty():
    keys = taps("DDDDM", 1_000_000) + [(3_000_000, 3_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys, rx_hz=430_100_000)
    assert sels(said) == ["430.0000"]                        # DOWN stops at the band's bottom
    f = at(fr := lcd["frames"], 2_500_000)
    assert f["text"][1].startswith("430.0000 ") and caret(f) == C
    assert all(height(f, i) == 0 for i in range(C))          # nothing below 430.000
    assert all(height(f, i) >= 1 for i in range(C + 1, NV))
    assert f["text"][5] == labels(400)
    assert not any(lit(f, AX, x) for x in range(60)) and lit(f, AX, 70)   # the axis stops there too


@need_clang
def test_monitor_opens_the_audio_without_a_signal():
    keys = taps("*", 1_000_000) + taps("*", 3_000_000) + taps("*", 3_500_000) + [(4_000_000, 4_300_000, "X")]
    sq = {0x4D: 0xA04A, 0x4E: 0x6C48, 0x4F: 0x2D2B, 0x78: 0x4A48}
    ret, said, regs, writes, lcd = go([], keys, regs=sq)
    # Jeff 2026-11-11: MON cut weak signals. The chip's squelch opens all the way (egzumer's
    # squelch 0) while MON is on, and goes back as Aura had it on leaving MON and at EXIT
    assert writes_of(writes, 0x78) == [0, 0x4A48, 0, 0x4A48]
    assert writes_of(writes, 0x4F) == [0x7F7F, 0x2D2B, 0x7F7F, 0x2D2B]
    assert writes_of(writes, 0x4D)[0] == 0xA0FF and writes_of(writes, 0x4E)[0] == 0x6CFF
    assert all(regs[r] == v for r, v in sq.items())
    spk = lcd["st"]["spk"]
    assert [v for _, v in spk][:3] == [0, 4, 0]
    assert 1_000_000 < spk[1][0] < 1_200_000 and 3_000_000 < spk[2][0] < 3_300_000
    fr = lcd["frames"]
    assert at(fr, 2_000_000)["text"][0] == title(S + "70cm 25k " + SPK)
    assert at(fr, 3_400_000)["text"][0] == title(S + "70cm 25k")


@need_clang
def test_squelch_opens_on_a_signal_and_closes_after_the_hang():
    sig = [(440_600_000, -100, 2_000_000, 3_000_000)]
    ret, said, regs, writes, lcd = go(sig, [(6_000_000, 6_300_000, "X")])
    spk = lcd["st"]["spk"]
    assert [v for _, v in spk] == [0, 4, 0]
    assert 2_000_000 < spk[1][0] < 2_150_000                 # a check every 16 bins (~70 ms here)
    assert 4_500_000 <= spk[2][0] < 4_700_000                 # 1.5 s after it dropped


@need_clang
def test_speaker_is_off_whenever_the_receiver_retunes():
    # Jeff 2026-11-10: a buzz from the speaker when it scanned with the audio open. Parked on a
    # long signal, the refresh sweeps (every 5 s), a side-key seek, and monitor with UP must not
    # tune with the amp on.
    sig = [(440_600_000, -90, 1_000_000, FOREVER), (440_850_000, -80, 0, FOREVER)]
    keys = taps("A", 9_000_000) + taps("*", 11_000_000) + taps("U", 12_000_000) + [(14_000_000, 14_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    spk, tunes = lcd["st"]["spk"], lcd["tunes"]
    on = [(a, b) for (a, va), (b, _) in zip(spk, spk[1:] + [(lcd["st"]["us"], 0)]) if va]
    assert len(on) >= 3                                      # opened, a refresh broke it, the jump
    assert not [t for t, hz in tunes if any(a <= t < b for a, b in on)]
    gaps = [b2 - b1 for (_, b1), (b2, _) in zip(on, on[1:]) if b2 - b1 < 1_000_000]
    assert gaps and max(gaps) < 600_000                      # a refresh mutes it for one sweep only


@need_clang
def test_exit_waits_for_the_key_release():
    ret, said, regs, writes, lcd = go([], [(1_000_000, 2_500_000, "X")])
    assert lcd["st"]["us"] >= 2_500_000 and said[-1].startswith("end sw=")


@need_clang
def test_refuses_an_image_without_a_screen():
    ret, said, regs, writes, lcd = go([], [], level=5)
    assert ret == -3 and said == [] and writes == []


def test_screen_renderer_lays_out_like_the_firmware():
    f = {"text": ["SURF", "1", "", "", "", ""], "bar": [(0, 0)] * 6, "wf": [bytes([0x80] + [0] * 15)] * 30}
    fb = k6_screen.render(f)
    assert all(fb[y][127] == 1 for y in range(11)) and fb[11][127] == 0   # inverted title bar
    assert fb[21][0] == 1 and fb[50][0] == 1 and fb[20][0] == 0 and fb[51][0] == 0
    assert sum(fb[y][x] for y in range(12, 20) for x in range(1, 7)) > 0  # the "1" on line 1


if __name__ == "__main__":
    # python tests/test_k6_surf.py OUT.png: the emulated screens of the side-key run, for docs
    sig = [(440_850_000, -70, 0, FOREVER), (441_200_000, -95, 0, FOREVER), (440_500_000, -105, 0, FOREVER),
           (442_900_000, -90, 0, FOREVER)]
    keys = [(3_000_000, 3_200_000, "A"), (4_000_000, 4_200_000, "A"), (5_500_000, 5_700_000, "3"),
            (8_500_000, 8_800_000, "X")]
    table = [rt_record(0, 440_850_000, b"AG7EW"), rt_record(1, 441_200_000, b"N0CALL", 5_000_000, 1035)]
    _, _, _, _, lcd = go(sig, keys, table=table)
    fr = lcd["frames"]
    q = at(fr, 2_000_000)
    k6_screen.png([q, at(fr, 3_700_000), at(fr, 4_700_000), at(fr, 8_000_000)],
                  sys.argv[1] if len(sys.argv) > 1 else "surf.png",
                  captions=["440.600 in the middle, +-1 MHz", "SIDE1: 440.850 moves to the middle",
                            "SIDE1: next peak, a known repeater", "3: zoomed out to +-2.5 MHz"])


@need_clang
def test_bench_build_presses_the_new_keys_and_says_each_result():
    # surfkeys.c: 9, 7 x 7, 8, BAND x 3 (airband), #, 5, BAND x 4 (CUSTOM on the way), one every 3 s,
    # then it ends
    ret, said, regs, writes, lcd = go([(440_850_000, -70, 0, FOREVER)], [], rx_hz=440_850_000, src=KEYS)
    ks = [ln.split() for ln in said if ln.startswith("k")]
    assert [k[0] for k in ks] == ["k" + c for c in "97777777" "8" "NNN" "#5" "NNNN"]
    assert [int(k[4][1:]) for k in ks[:9]] == [1, 2, 3, 4, 5, 6, 7, 8, 0]
    assert ks[0][1] == "440.8500" and int(ks[0][2]) > -75       # parked on the carrier
    assert ks[10][5:] == ["MAR/WX", "25k"] and ks[11][5:] == ["AIR", "25k"]
    assert ks[12][5:] == ["AIR", "50k"] and ks[13][1] == "127.5000"
    assert ks[14][5:] == ["CUSTOM", "25k"] and ks[14][1] == "539.0000"        # the UHF TV band
    assert ks[-1][5:] == ["70cm", "25k"]
    assert said[-1].startswith("end sw=")
    assert all(regs[r] == v for r, v in AURA.items()) and regs[0x47] == 0x6040


@need_clang
def test_monitor_opens_the_audio_whenever_it_is_pressed_during_a_sweep():
    # Jeff 2026-11-13: '*' was hit-or-miss during a band scan: the icon showed but the speaker
    # never opened. A bar check due on the next pass (every CHK_MS while sweeping) took the
    # retune park_step needs to open the audio. Presses at many points of the sweep, each on
    # then off, must each open the speaker at once
    ons = [1_000_000 + i * 700_000 + i * 13_000 for i in range(12)]
    keys = []
    for t in ons:
        keys += taps("*", t) + taps("*", t + 400_000)
    keys.append((ons[-1] + 900_000, ons[-1] + 1_200_000, "X"))
    ret, said, regs, writes, lcd = go([], keys)
    spk = lcd["st"]["spk"]
    late = [t for t in ons if not any(v and t < u < t + 250_000 for u, v in spk)]
    assert not late, late


@need_clang
@pytest.mark.parametrize("key", ["0", "*"])
def test_carets_stop_falling_while_the_scan_is_paused(key):
    # Jeff 2026-11-13: when the band scan is paused, the carets stop falling too, and fall on from
    # there once the scan goes on (no catch-up). Hold (0) pauses it (Jeff 2026-11-24: no sweeps at
    # all); monitor (*) only opens the squelch now, so under it the carets fall as ever.
    # 441.200 keys up early; its bar is down by 8 s while its caret (fall 20 min) is still high;
    # the fall goes to 15 s at 9.2 s, 440.600 plays from 9 s, and the key is on 9.5-15.5 s
    sig = [(441_200_000, -90, 300_000, 1_000_000), (440_600_000, -80, 9_000_000, FOREVER)]
    keys = taps("WW", 1_200_000, gap=300_000) + taps("W", 9_200_000) + taps(key, 9_500_000) \
        + taps(key, 15_500_000) + [(21_000_000, 21_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    b12 = bin_for(441_200_000, 440_600_000)
    assert height(at(fr, 9_000_000), b12) <= 2                # (the bar is down: the caret shows its own height)
    h = [carets(at(fr, t)).get(b12, 0) for t in (9_900_000, 12_500_000, 15_400_000, 20_000_000)]
    if key == "*":                                            # monitor: falling all along
        assert h[0] > h[1] > h[2] > h[3], h
        return
    assert h[0] >= 12, h
    assert h[0] == h[1] == h[2], h                            # paused: no fall
    assert 3 <= h[2] - h[3] <= 8, h                           # then on at 15 s for the whole height


# ---- the custom range (Jeff, 2026-11-17): CUSTOM (USER until 11-24), set from the keypad ----

def test_wide_spans_sample_their_outer_bins_at_most_24_times():
    # +-10 and +-25 MHz (for a range as wide as the UHF TV band): bins wider than 64 reads of
    # 20 kHz get 24 reads spread across them; no bin of the spans to +-5 MHz is that wide, so
    # those sweep exactly as before
    for span in SPANS:
        steps = [500 * (b - a) for a, b in zip(lens(span), lens(span)[1:])]
        assert (max(steps) > 64 * 20_000) == (span > 2000)
    assert lens(10000)[C] * 500 == 25_000_000


@need_clang
def test_band_reaches_user_the_uhf_tv_band_by_default():
    # a TV station on RF 24 (530-536 MHz): its pilot 309.44 kHz over the edge, and its 8VSB data
    # (modelled as a carrier every 20 kHz) across the next 5.38 MHz, 15 dB under the pilot in
    # the receiver's filter. The +-25 MHz scale's outer bins (6.6 MHz) read 24 times each: the
    # data fills them, though a lone carrier there could fall between reads
    pilot = 530_309_440
    tv = [(pilot, -85, 0, FOREVER)] + [(pilot + 10_000 + 20_000 * k, -100, 0, FOREVER) for k in range(269)]
    keys = taps("NNNN", 1_000_000, gap=400_000) + [(9_000_000, 9_300_000, "X")]
    ret, said, regs, writes, lcd = go(tv, keys)   # 70cm, then GMRS MAR AIR CUSTOM
    fr = lcd["frames"]
    user = at(fr, 3_500_000)
    assert user["text"][0] == title(S + "CUSTOM 25k")
    assert user["text"][1].startswith("539.0000 ")          # the range's middle
    assert user["text"][5] == labels(10000) == "-25M  -20k +20k  +25M"   # the widest (138 MHz is wider)
    assert all(lcd["tunes"][-1])                            # (tuned up there)
    late = fr[-2]
    b = bin_for(pilot + 2_700_000, 539_000_000, 10000, (470_000_000, 608_000_000))
    assert height(late, b) > 5                              # the station stands up 6 MHz below
    assert height(late, b + 3) <= 2 and height(late, b - 2) <= 2
    assert ret >= 1


@need_clang
def test_v_is_tune_and_the_scale_fits_custom():
    # V is TUNE since 2026-11-24 (the UV-21's rules on every SURF): "V467#" centres CUSTOM on
    # 467.000, as wide as the band on screen (70 cm's 20 MHz: 16 kept), +-10 MHz showing it all
    keys = taps("V467#", 1_000_000) + [(8_000_000, 8_300_000, "X")]
    sig = [(470_000_000, -80, 0, FOREVER)]
    ret, said, regs, writes, lcd = go(sig, keys)
    fr = lcd["frames"]
    typing = [f for f in fr if 1_100_000 <= f["us"] < 1_800_000][-1]   # "V467", before #
    assert typing["text"][0] == "TUNE" and typing["text"][5] == "DN-DEL  EXIT-QUIT"
    assert "user 459.000 475.000" in said
    done = at(fr, 3_500_000)
    assert done["text"][0] == title(S + "CUSTOM 25k") and done["text"][1].startswith("467.0000 ")
    assert done["text"][5] == labels(4000)
    b = bin_for(470_000_000, 467_000_000, 4000, (459_000_000, 475_000_000))
    assert height(fr[-2], b) > 5
    late = [hz for us, hz in lcd["tunes"] if us > 4_000_000]
    assert late and all(459_000_000 - 30_000 <= f <= 475_000_000 + 30_000 for f in late)


@need_clang
def test_v_one_frequency_with_menu_is_a_vfo():
    # "V 162*55 MENU": MENU enters it as # does; a weather station there opens the audio
    keys = taps("V162*55M", 1_000_000) + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go([(162_550_000, -75, 0, FOREVER)], keys)
    assert "user 154.550 170.550" in said
    fr = lcd["frames"]
    on = at(fr, 5_000_000)
    assert on["text"][0] == title(S + "CUSTOM 25k")
    assert on["text"][1] == "162.5500 -75dBm RX"


@need_clang
def test_long_pound_is_tune_and_pound_finishes():
    # the UV-21's TUNE on the K6 too (Jeff, 2026-11-24: "In TUNE, make * enter a decimal and #
    # complete the entry ... so 446# goes to 446.000 MHz"; "Those rules should apply to other
    # firmware variants"): # held 1 s opens it, the typing large in the bitmap; # finishes, and
    # CUSTOM is centred there as wide as the band on screen (70 cm's 20 MHz: 16 kept)
    keys = [(1_000_000, 2_000_000, "#")] + taps("446", 2_500_000) + taps("#", 3_300_000) \
        + taps("#", 5_000_000) + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go([(446_000_000, -75, 0, FOREVER)], keys)
    fr = lcd["frames"]
    typing = [f for f in fr if 2_500_000 <= f["us"] < 3_300_000][-1]   # "446", before #
    assert typing["text"][0] == "TUNE" and typing["text"][1] == "*-POINT  #-ENTER"
    assert typing["text"][5] == "DN-DEL  EXIT-QUIT"
    big = {(x, r) for r in range(ROWS) for x in range(128) if lit(typing, r, x)}
    assert big and min(r for x, r in big) == 8 and max(r for x, r in big) == 21
    assert max(x for x, r in big) == 4 + 3 * 12 + 9                    # "446_": the cursor 4th
    assert "user 438.000 454.000" in said
    on = at(fr, 4_500_000)
    assert on["text"][0] == title(S + "CUSTOM 25k") and on["text"][1].startswith("446.0000 ")
    # a short # afterwards is the next channel step again, on release
    assert at(fr, 6_000_000)["text"][0] == title(S + "CUSTOM 50k")


@need_clang
def test_v_backspace_bad_freq_and_exit_drops_the_typing():
    # DOWN takes the last character back; a frequency the K6 can't receive says "bad freq" and
    # stays typing; EXIT then drops the typing (not SURF); a second EXIT leaves
    keys = taps("V7001D", 1_000_000) + taps("M", 3_000_000) + taps("X", 5_000_000) \
        + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    assert at(fr, 2_500_000)["text"][0] == "TUNE"
    assert at(fr, 3_500_000)["text"][5].startswith("bad freq")
    assert at(fr, 4_800_000)["text"][5] == "DN-DEL  EXIT-QUIT"
    after = at(fr, 6_000_000)
    assert after["text"][5] == labels(400) and after["text"][0] == title(S + "70cm 25k")
    assert lcd["st"]["us"] >= 7_000_000 and said[-1].startswith("end sw=")
    assert not any(ln.startswith("user ") for ln in said)


# ---- fine steps, AM FIX and CW (Jeff, 2026-12-06: "add 1-2, and #3 for our CW module") ----

@need_clang
def test_fine_steps_off_fm_and_fm_takes_them_back():
    # off FM # goes on past 100 kHz to 50, 100 and 500 Hz (DSB's pitch moves with the tuning);
    # back on FM a step under 1 kHz becomes 1 kHz
    keys = taps("4", 1_000_000) + taps("###", 1_600_000, gap=300_000) + taps("UM", 2_800_000) \
        + taps("444", 3_600_000, gap=300_000) + taps("UM", 4_800_000) + [(5_600_000, 5_900_000, "X")]
    ret, said, regs, writes, lcd = go([], keys)
    fr = lcd["frames"]
    assert at(fr, 2_400_000)["text"][0] == title(S + "70cm 50Hz", "DSB")
    assert at(fr, 2_300_000)["text"][5] == "step 50Hz"
    assert at(fr, 3_300_000)["text"][1].startswith("440.60005 ")      # 10 Hz digits on a 50 Hz step
    assert at(fr, 4_600_000)["text"][0] == title(S + "70cm 1k")        # FM: 1 kHz
    assert sels(said) == ["440.60005", "440.6010"]                   # (and onto FM's 1 kHz raster)


@need_clang
def test_am_fix_keeps_a_strong_carrier_under_the_knee_and_shows_its_level():
    # AIR (AM): a -60 dBm carrier would clip the AM path with the AGC on. AM FIX sets REG_13 from
    # its level (REG_7E bit 15: fixed), the read corrected back to -60; after it goes the gain
    # climbs a step every 300 ms, and the sweep after the hang reads with the AGC again
    sig = [(127_500_000, -60, 3_000_000, 5_000_000)]
    keys = taps("NNN", 1_000_000, gap=400_000) + taps("M", 4_000_000) + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    assert at(lcd["frames"], 4_200_000)["text"][1] == "127.5000 -60dBm RX"
    sel = [ln for ln in said if ln.startswith("sel ")]
    assert sel and sel[0].startswith("sel 127.5000 -60 ") and sel[0].endswith(" am-45"), sel
    g13 = writes_of(writes, 0x13)
    assert 0x031A in g13                                               # -45 dB: -60 - 38 <= -89
    i = len(g13) - 1 - g13[::-1].index(0x031A)                         # (each refresh sweep: the AGC)
    assert g13[i + 1:i + 3] == [0x031C, 0x031E]                        # then up a step at a time
    assert 0xB02E in writes_of(writes, 0x7E) and AURA[0x7E] in writes_of(writes, 0x7E)
    assert all(regs[r] == v for r, v in AURA.items())                  # all put back


@need_clang
def test_am_fix_off_on_fm_and_with_a_fixed_gain():
    sig = [(127_500_000, -60, 3_000_000, 6_000_000)]
    keys = taps("NNN", 1_000_000, gap=400_000) + taps("9", 2_500_000) + taps("M", 4_000_000) \
        + [(7_000_000, 7_300_000, "X")]
    ret, said, regs, writes, lcd = go(sig, keys)
    assert set(writes_of(writes, 0x13)) == {0x03FF, AURA[0x13]}       # only the key's gain
    assert [ln for ln in said if ln.startswith("sel ")][0].split()[-1] != "am-45"
    ret, said, regs, writes, lcd = go([(440_600_000, -60, 0, FOREVER)], [(3_000_000, 3_300_000, "X")])
    assert set(writes_of(writes, 0x13)) == {AURA[0x13]}               # FM: the AGC throughout


@need_clang
def test_cw_tunes_700_hz_under_opens_the_squelch_and_narrows_while_parked():
    # CW (key 4 three times): DSB with the receiver CW_HZ under the middle, so a carrier on the
    # middle plays as a 700 Hz tone; monitor on (the chip's squelch open), the narrow filter while
    # parked, wide again for each sweep read; leaving CW shuts the squelch it opened
    sq = {0x4D: 0xA04A, 0x4E: 0x6C48, 0x4F: 0x2D2B, 0x78: 0x4A48}
    keys = taps("444", 1_000_000, gap=300_000) + taps("4", 4_000_000) + [(5_000_000, 5_300_000, "X")]
    ret, said, regs, writes, lcd = go([], keys, regs=sq, rx_hz=440_600_000)
    fr = lcd["frames"]
    assert at(fr, 2_000_000)["text"][0] == title(S + "70cm 25k " + SPK, "CW")
    tunes = [hz for us, hz in lcd["tunes"]]
    cw = [hz for us, hz in lcd["tunes"] if 1_700_000 < us < 4_000_000]
    assert 440_600_000 - 700 in cw and 440_600_000 not in cw          # all CW_HZ under
    assert 440_600_000 in tunes[-20:]                                  # FM again: on the middle
    assert writes_of(writes, 0x4F) == [0x7F7F, 0x2D2B]                 # opened by CW, shut after
    assert 0x3658 in writes_of(writes, 0x43) and regs[0x43] == 0x3028
    spk = lcd["st"]["spk"]
    assert spk[1][1] == 4 and 1_600_000 < spk[1][0] < 1_900_000        # the speaker open, no signal
    assert all(regs[r] == v for r, v in sq.items())
