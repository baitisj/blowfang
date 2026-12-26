"""USB TRX's talk gate settings screen (c/k6/mod/gateui.h): its picture against what the gate really
did, its keys, what it saves and where, and that noting the levels leaves the voice as it was."""
import functools
import math
import os
import struct
import sys

import numpy as np
import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from test_k6_i2s import FL_LO, FL_READ_HI, START, need_clang, run  # noqa: E402
from test_k6_micprobe import build  # noqa: E402
from test_k6_usbtrx import LOW, SRC, TX_REGS  # noqa: E402
from test_k6_usbvfo import AURA, gpioa, taps  # noqa: E402

AT, RECS, SECTOR = 0x19FE60, 52, 0x19F000
T_KEYS = 9_000_000                   # after the bench build's over and its CW IDs
NOISE = np.random.default_rng(7).normal(0.0, 90.0, 40000).astype(int)


def rec(mute, win, up):
    a = 0x5447 | mute << 16 | win << 24
    return struct.pack("<II", a, up | ((~(a >> 16) & 0xFFFF) ^ (up << 16)) << 8)


def flash(*recs, at=AT):
    m = bytearray(b"\xff" * (FL_READ_HI - FL_LO))
    b = b"".join(recs)
    m[at - FL_LO:at - FL_LO + len(b)] = b
    return {"mem": m}


def saved(fl):
    b = bytes(fl["mem"][AT - FL_LO:AT - FL_LO + 8 * RECS])
    return [b[i:i + 8] for i in range(0, len(b), 8) if b[i:i + 8] != b"\xff" * 8]


def mic(k):
    """8 kHz: a thump, the settle and the CW ID over room noise, then from 20000: 200 ms of a vowel, a
    110 ms gap, a soft 100 ms word, a 400 ms pause, a vowel"""
    if k < 800:
        return 25000 if k & 4 else -25000
    n, t = int(NOISE[k % len(NOISE)]), k - 20000
    amp = 4000 if 0 <= t < 1600 or t >= 6480 else 215 if 2480 <= t < 3280 else 0
    return n + int(amp * math.sin(2.0 * math.pi * 1000.0 * k / 8000.0))


@functools.lru_cache(None)
def code(run_ms=14000, over=1, **defs):
    d = [("UV_RUN_MS", run_ms), *defs.items()]
    return build(SRC, ([("UV_TX_TEST", 1000), ("UV_TX_TEST_MIC", 1)] if over else []) + d)


def go(keys="", fl=None, core=None, ptt=(), over=1, t0=None, **defs):
    need_clang()
    pytest.importorskip("unicorn")
    r = {**START, **AURA, 0x36: LOW, 0x18: 0x4525, **{reg: 0x1000 + reg for reg in TX_REGS}}
    tx, lcd = {}, {}
    fl = {} if fl is None else fl
    ks = taps(keys, t0=t0 or (T_KEYS if over else 500_000))
    ret, said, regs, _ = run(r, code=code(14000 if over or ptt else 4000, over, **defs), level=21, lcd=lcd, flash=fl,
                             keypad=ks, keys=[(a, b) for a, b, _ in ks], tx=tx, spare=4500,
                             scratch_at=0x10000, count=900_000_000, mmio=[gpioa(ptt)], paint=True,
                             core={"mv": 7900, "mic_fn": mic, **(core or {})})
    assert ret == 0, said
    assert lcd["st"]["stack"] < 2600, lcd["st"]["stack"]   # the radio leaves a module 2,868 B
    return said, tx, lcd["frames"], fl


def gate_frames(frames):
    return [f for f in frames if f["text"][0].startswith("TALK GATE") and f["wf"]]


def bar(f):
    """the columns the picture says the transmitter was on"""
    return [bool(f["wf"][27][x >> 3] & 0x80 >> (x & 7)) for x in range(128)]


def test_the_voice_is_the_same_with_the_levels_noted():
    a, b = go()[1], go(UV_GATE_UI=0)[1]
    pa, pb = [(g, w) for _, g, w in a["ssb"]], [(g, w) for _, g, w in b["ssb"]]
    # the over ends by the clock, so the ends may differ by a block: every pair both sent is equal
    n = min(len(pa), len(pb)) - 62 * 320
    assert abs(len(pa) - len(pb)) <= 64 and n > 6000
    assert pa[:n] == pb[:n]


def test_the_picture_is_what_the_gate_did_and_the_values_change_it():
    said, tx, frames, fl = go("V" + "D" * 6 + "#" + "D" * 9 + "X")
    f = gate_frames(frames)
    assert f[0]["text"][0].endswith("SETTING 2") and f[-1]["text"][0].endswith("CUSTOM")
    assert f[0]["text"][1] == "MUTE AFTER 80 MS" and "#NEXT M:SAVE" in f[0]["text"][5]
    # the real gate over the voice: 0x0040 is the PA off. A column is 8 ms, 64 pairs
    voice = [w != 0x0040 for _, _, w in tx["ssb"][56 * 320:-(62 * 320)]]
    on = [sum(voice[i:i + 64]) > 32 for i in range(0, len(voice) - 63, 64)]
    pic = bar(f[0])
    used = max(i for i in range(128) if any(r[i >> 3] & 0x80 >> (i & 7) for r in f[0]["wf"][25:])) + 1
    best = max(sum(a == b for a, b in zip(pic[:used], on[k:k + used])) for k in range(len(on) - used + 1))
    assert best >= used - 6, (best, used)                 # the fade out and the 4 ms steps
    # 50 ms and no easy window: the soft word goes
    last = f[-1]["text"]
    assert last[1] == "NO EASY REOPENING"
    cut = int("".join(c for c in last[5].split()[1] if c.isdigit()))
    assert cut > int("".join(c for c in f[0]["text"][5].split()[1] if c.isdigit()))
    # EXIT: the old values, nothing written
    assert not saved(fl) and not fl.get("progs") and not fl.get("erases")
    assert all(len(t) <= 21 for g in f for t in g["text"])


def test_save_goes_in_the_next_blank_record_and_comes_back():
    said, _, frames, fl = go("VU#U##UM", over=0, t0=300_000)
    assert "usbvfo gate 80 250 +5" in said and any(s.startswith("usbvfo gate 90 275 +5 saved") for s in said), said
    assert saved(fl) == [rec(18, 55, 5)] and fl["progs"] == 1 and not fl["erases"]
    said, _, _, fl2 = go(fl=fl, over=0)
    assert "usbvfo gate 90 275 +5" in said
    # the same values again: no write
    before = fl2["progs"]
    said, _, _, _ = go("VM", fl=fl2, over=0)
    assert any(s.endswith(" saved") and " not " not in s for s in said) and fl2["progs"] == before


def test_a_torn_or_wrong_record_leaves_the_one_before():
    good, torn = rec(22, 22, 5), bytearray(rec(14, 40, 6))
    torn[5:] = b"\xff\xff\xff"
    said = go(fl=flash(good, bytes(torn)), over=0)[0]
    assert "usbvfo gate 110 0 +5" in said, said
    said = go(fl=flash(rec(200, 201, 5)), over=0)[0]      # out of range
    assert "usbvfo gate 80 250 +5" in said


def test_full_erases_only_its_own_sector_and_never_a_senders_payload():
    fl = flash(*[rec(14 + i % 2, 40, 6) for i in range(RECS)])
    fl["mem"][0x190000 - FL_LO] = 0x4B                    # a recording's header, another sector
    said = go("VUM", fl=fl, over=0)[0]
    assert any(s.endswith(" saved") and "not" not in s for s in said), said
    assert fl["erases"] == 1 and saved(fl) == [rec(16, 40, 6)] and fl["mem"][0x190000 - FL_LO] == 0x4B
    fl = flash(*[rec(14, 40, 6)] * RECS)
    fl["mem"][SECTOR + 100 - FL_LO] = 0x12
    said = go("VUM", fl=fl, over=0)[0]
    assert any("not saved" in s for s in said) and not fl["erases"] and len(saved(fl)) == RECS


def test_foreign_bytes_are_left_alone():
    fl = flash(b"K6XX1234")
    said = go("VUM", fl=fl, over=0)[0]
    assert "usbvfo gate 80 250 +5" in said and any("not saved" in s for s in said)
    assert not fl["erases"] and not fl["progs"] and saved(fl) == [b"K6XX1234"]


def test_the_values_reach_the_gate():
    def tail(fl):
        w = [w for _, _, w in go(fl=fl)[1]["ssb"][56 * 320:-(62 * 320)]]
        i = next(i for i, v in enumerate(w) if v != 0x0040)
        j = next(j for j in range(i + 1600, len(w)) if w[j] == 0x0040)
        return (j - i) / 8
    d = tail(flash(rec(20, 20, 5))) - tail(flash(rec(12, 12, 5)))
    assert 34 <= d <= 46, d                               # 100 ms against 60


def test_the_title_names_take_10s_settings():
    for n, g in enumerate(((14, 40, 5), (14, 40, 6), (16, 50, 5), (22, 22, 5))):
        f = gate_frames(go("V", fl=flash(rec(*g)), over=0)[2])
        assert f[0]["text"][0] == f"TALK GATE   SETTING {n}"


def screens(frames):
    """(title's last word, line 1) as they change"""
    out = []
    for f in gate_frames(frames):
        t = (f["text"][0].split()[-1], f["text"][1])
        if not out or out[-1] != t:
            out.append(t)
    return out


def test_star_steps_settings_1_2_3():
    said, _, frames, fl = go("V***M", over=0)              # from 2: 3, 1, 2
    assert screens(frames) == [("2", "MUTE AFTER 80 MS"), ("3", "MUTE AFTER 110 MS"), ("1", "MUTE AFTER 70 MS"),
                               ("2", "MUTE AFTER 80 MS")]
    said, _, frames, fl = go("VU*#*M", over=0)             # CUSTOM: 1, then 2 with the window shown
    assert screens(frames) == [("2", "MUTE AFTER 80 MS"), ("CUSTOM", "MUTE AFTER 85 MS"), ("1", "MUTE AFTER 70 MS"),
                               ("1", "EASY UNTIL 200 MS"), ("2", "EASY UNTIL 250 MS")]
    assert saved(fl) == [rec(16, 50, 5)]
    f = screens(go("V*", fl=flash(rec(14, 40, 5)), over=0)[2])
    assert [t for t, _ in f] == ["0", "1"]
    fl = go("V*X", over=0)[3]                              # EXIT still drops it
    assert not saved(fl)


def test_setting_3_has_no_easy_window():
    f = screens(go("V*##M", over=0, t0=200_000)[2])
    assert f[-2:] == [("3", "NO EASY REOPENING"), ("3", "REOPEN AT +5 DB")]
    f = screens(go("V*#UD", over=0, t0=200_000)[2])
    assert f[-2:] == [("CUSTOM", "EASY UNTIL 125 MS"), ("3", "NO EASY REOPENING")]


def test_star_redraws_the_last_words():
    f = gate_frames(go("V*")[2])
    assert f[0]["text"][0].endswith("2") and f[-1]["text"][0].endswith("3") and f[-1]["text"][5].startswith("CUT ")
    assert bar(f[0]) != bar(f[-1])


def held(star, locked=()):
    """the screen's frames with * held over star (us) and the keypad locked over a span, as the core
    has it: a locked keypad reads as no key, so an unlocking hold shows up as a press at its end"""
    ks, (a, b) = [(300_000, 400_000, "V")], star
    lo, hi = locked or (b, b)
    ks += [(x, y, "*") for x, y in ((a, min(b, lo)), (max(a, hi), b)) if x < y]
    lcd = {}
    r = {**START, **AURA, 0x36: LOW, **{reg: 0x1000 + reg for reg in TX_REGS}}
    core = {"mv": 7900, "mic_fn": mic, "locked": lambda us: lo <= us < hi}
    ret, _, _, _ = run(r, code=code(8000, 0), level=21, lcd=lcd, flash={}, keypad=ks, keys=[(a, b) for a, b, _ in ks],
                       tx={}, spare=4500, scratch_at=0x10000, count=900_000_000, mmio=[gpioa()], core=core)
    assert ret == 0
    return gate_frames(lcd["frames"])


def test_holding_star_is_the_keypad_lock_and_steps_nothing():
    assert screens(held((1_000_000, 1_300_000)))[-1][0] == "3"        # the harness: a press does
    f = held((1_000_000, 4_600_000), (4_000_000, 99_000_000))         # 3 s: locked, let go 0.6 s on
    assert [t for t, _ in screens(f)] == ["2"] and f[-1]["text"][5] == "LOCKED: HOLD * 3S"
    # locked before the hold: 3 s unlocks it, and the rest of that hold isn't a press
    f = held((2_000_000, 5_400_000), (1_000_000, 5_000_000))
    assert [t for t, _ in screens(f)] == ["2"]
    assert any(x["text"][5].startswith("LOCKED") for x in f) and not f[-1]["text"][5].startswith("LOCKED")
    assert [t for t, _ in screens(held((1_000_000, 2_500_000)))] == ["2"]   # let go before the lock


def test_limits():
    f = gate_frames(go("VDDDDDDDDDDDX", over=0, t0=200_000)[2])
    assert f[-1]["text"][1] == "MUTE AFTER 40 MS"
    f = gate_frames(go("V##UUUUUX", over=0)[2])
    assert f[-1]["text"][1] == "REOPEN AT +8 DB"
    assert f[-1]["text"][5].startswith("PTT: TALK")       # no over yet: no words to show


def test_ptt_from_the_screen_sends_and_shows_the_new_words():
    said, tx, frames, _ = go("V", ptt=[(1_500_000, 6_500_000)], over=0)
    assert [n for n, _, _ in tx["log"]].count("tx_on") == 1 and "usbvfo tx end" in said
    f = gate_frames(frames)
    assert f[0]["text"][5].startswith("PTT: TALK") and f[-1]["text"][5].startswith("CUT ")


def test_a_locked_keypad_says_so():
    core = {"locked": False}
    f = gate_frames(go("V", over=0, core=core)[2])
    assert f and "LOCKED" not in f[0]["text"][5]

    class Later(dict):                                    # it locks by itself while the screen is up
        def get(self, k, d=None):
            if k == "locked":
                self["asked"] = dict.get(self, "asked", 0) + 1
                return self["asked"] > 60
            return dict.get(self, k, d)
    need = Later({"mv": 7900, "mic_fn": mic})
    ks = taps("V", t0=300_000)
    lcd = {}
    r = {**START, **AURA, 0x36: LOW, **{reg: 0x1000 + reg for reg in TX_REGS}}
    ret, _, _, _ = run(r, code=code(4000, 0), level=21, lcd=lcd, flash={}, keypad=ks, keys=[(a, b) for a, b, _ in ks],
                       tx={}, spare=4500, scratch_at=0x10000, count=900_000_000, mmio=[gpioa()], core=need)
    assert ret == 0 and gate_frames(lcd["frames"])[-1]["text"][5] == "LOCKED: HOLD * 3S"
