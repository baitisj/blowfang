"""The USB VFO's transmit half (c/k6/mod/usbtrx.c = usbvfo.c with usbtx.h; docs/k6-usbvfo.md) on
an emulated Cortex-M0 at API level 21 (tests/test_k6_i2s.py's model of tx_hz, the mic and the
SSB player): a bench build (-D UV_TX_TEST) keys by itself with its 1 kHz test tone. Checked:
it keys 1200 Hz under the dial, every pair the player plays passes the gate at the radio's low
power, AG7EW goes out in CW first and last (keyed by the envelope), everything is put back, and the
pairs, turned back into a carrier with our K6's measured gain table, put the tone where an
upper-sideband receiver at the dial hears it (1000 Hz), the lower sideband's image well down.
The voice path is Tyler F. Carr's live SSB DSP (c/k6/mod/ssb_live_dsp.h) on c/k6/mod/usbtx_tables.h.
SPDX-License-Identifier: MIT"""
import os
import re
import sys

import pytest

np = pytest.importorskip("numpy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from modem import k6mod  # noqa: E402
from test_k6_i2s import ROOT, START, mic_pa_ok, need_clang, run  # noqa: E402
from test_k6_micprobe import build  # noqa: E402
from test_k6_txrules import INV  # noqa: E402
from test_k6_usbvfo import AURA, BW_NARROWER, gpioa  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "usbtrx.c")
LOW = 0xAAD7
DIAL = 1200                     # usbtx.h UV_TX_DIAL_HZ: the carrier this far under the dial
# 2 m (144.200, the tests' dial): our PA model, one driver code, the APC up to the low word's own,
# quiet at SL_REST_APC 60, the CW at the voice's peaks (SL_HEAD 230 / 256 of 170)
APC_MAX = 0xAA
# 2 m's rest APC comes from our PA model (tools/k6_pa_models/2m.json, through the table tool)
with open(os.path.join(ROOT, "c/k6/mod/usbtx_tables.h")) as _f:
    REST = int(re.search(r"define SL_REST_APC \(s->vhf \? (\d+) :", _f.read()).group(1)) << 8 | 0xD7
CW_ON = (170 * 230 >> 8) << 8 | 0xD7
# 70 cm: Tyler's Orange tables, the APC no higher than 60 (our K6's loop swings at 70-100)
APC_MAX_70 = 60
REST_70 = 55 << 8 | 200
CW_ON_70 = 60 << 8 | 0xD7
# usbtx.h SL_HZ10: gain 0, 4 ... 96 -> Hz x 10 over the plain carrier (our K6, k6-fskhold-b)
HZ10 = [6280, 7064, 7847, 8638, 9429, 10196, 10963, 11747, 12530, 14092, 15654, 17227, 18800,
        20363, 21925, 23499, 25072, 28196, 31319, 34456, 37593, 40729, 43865, 47002, 50139]
TX_REGS = (0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x70, 0x71, 0x72)


def gain_hz(g):
    a = HZ10[g // 4]
    b = HZ10[min(g // 4 + 1, 24)]
    return (a + (b - a) * (g % 4) / 4) / 10


def go(test_ms=1500, run_ms=6000, extra=(), cut_us=None):
    code = build(SRC, [("UV_TX_TEST", test_ms), ("UV_RUN_MS", run_ms), *extra])
    tx = {} if cut_us is None else {"cut_us": cut_us}
    r = {**START, **AURA, 0x36: LOW, **{reg: 0x1000 + reg for reg in TX_REGS}}
    ret, said, regs, writes = run(r, code=code, level=21, lcd={}, flash={}, keypad=[], tx=tx, spare=12704, scratch_at=0x10000,
                                  count=600_000_000, mmio=[gpioa()], paint=True,
                                  core={"mv": 7900, "mic_fn": lambda k: 0})
    return ret, said, regs, writes, tx


@pytest.fixture(scope="module")
def trx():
    need_clang()
    return go()


def test_builds_inside_the_arena():
    need_clang()
    # the block of a level-21 base (16,688 B: no older image takes the module) holds the header, the
    # code, the tag and the scratch: the over's (3,156 B) and the gate screen's (516 + 480 B)
    code, _ = build(SRC)
    assert 16 + len(code) + 8 + 3300 + 996 <= k6mod.arena_bytes(21), len(code)


def test_keyed_with_the_pagers_own_filter_word(trx):
    # the narrowest filter (the receiver's, BW_NARROWER) halves the transmitter's deviation and so
    # every held-FSK offset (k6-ssbhold-b): keyed with the pager's own word, narrow again after
    ret, said, regs, writes, tx = trx
    on = [us for n, _, us in tx["log"] if n == "tx_on"][0]
    off = [us for n, _, us in tx["log"] if n == "tx_off"][-1]
    before = [v for r, v, us in tx["w"] if r == 0x43 and us <= on]
    during = [v for r, v, us in tx["w"] if r == 0x43 and on < us < off]
    after = [v for r, v, us in tx["w"] if r == 0x43 and us >= off]
    assert before[-1] == AURA[0x43] and not during, (before[-3:], during)
    assert after and after[0] == BW_NARROWER


def test_keys_1200_hz_under_the_dial_and_ends_clean(trx):
    ret, said, regs, writes, tx = trx
    assert ret == 0, said
    assert "usbvfo tx 144.20000 test" in said and "usbvfo tx end" in said, said
    assert said[-1] == "end"
    assert tx["hz"] == [144_200_000 - DIAL]
    assert [n for n, _, _ in tx["log"]][-1] == "tx_off"
    for reg in TX_REGS:
        assert regs[reg] == 0x1000 + reg, hex(reg)
    for reg in (0x47, 0x13, 0x73, 0x7E, 0x43, 0x3D, 0x4D, 0x4E, 0x4F, 0x78):
        assert regs[reg] == AURA[reg], hex(reg)


def test_every_pair_passes_the_gate(trx):
    ret, said, regs, writes, tx = trx
    pairs = tx["ssb"]
    assert len(pairs) > 8000 * 5                      # 1.5 s of tone and two IDs of 2.2-2.5 s
    assert all(r70 & 0xFF80 == 0x0080 and r70 & 0x7F <= 96 for _, r70, _ in pairs)
    assert all(mic_pa_ok(r36, LOW) and r36 >> 8 <= 0xAA for _, _, r36 in pairs)
    # the voice's words: the APC target no higher than where the 0x4819's loop is steady
    voice = pairs[56 * 320:-(62 * 320)]
    assert all(r36 >> 8 <= APC_MAX for _, _, r36 in voice), sorted({hex(r36) for _, _, r36 in voice})
    assert REST in {r36 for _, _, r36 in voice}                # before the tone, from sl_init
    assert {r36 & 0xFF for _, _, r36 in voice} == {0xD7}       # 2 m: one driver code
    t = [u for u, _, _ in pairs]
    assert all(b - a == 125 for a, b in zip(t, t[1:]))   # no tick lost: the ring never ran dry


def cw_text(pairs, on=CW_ON):
    """the envelope's units (320 samples, one gain) as Morse text"""
    env = [r36 for _, _, r36 in pairs]
    n = len(env) // 320
    units = [env[i * 320] for i in range(n)]
    assert all(env[i * 320:(i + 1) * 320] == [units[i]] * 320 for i in range(n))
    assert len({r70 for _, r70, _ in pairs}) == 1
    bits = "".join("1" if u == on else "0" for u in units)
    letters = [w.replace("111", "-").replace("1", ".") for w in bits.strip("0").split("000")]
    return "".join(INV[w.replace("0", "")] for w in letters)


def test_ag7ew_in_cw_first_and_last(trx):
    ret, said, regs, writes, tx = trx
    # first: 2 units off, 52 of AG7EW, 2 off; last: 8 off, 52, 2 off; 320 samples a unit
    assert cw_text(tx["ssb"][:56 * 320]) == "AG7EW"
    assert cw_text(tx["ssb"][-(62 * 320):]) == "AG7EW"


def test_the_tone_comes_out_upper_sideband(trx):
    ret, said, regs, writes, tx = trx
    pairs = tx["ssb"][56 * 320:-(62 * 320)]
    pairs = pairs[len(pairs) // 3:]                   # past the start, before the CW
    f = np.array([gain_hz(r70 & 0x7F) - DIAL for _, r70, _ in pairs])     # Hz over the dial
    x = np.exp(2j * np.pi * np.cumsum(f) / 8000)      # one tone: the envelope holds
    n = 1 << int(np.log2(len(x)))
    spec = np.abs(np.fft.fft(x[:n] * np.hanning(n))) ** 2
    hz = np.fft.fftfreq(n, 1 / 8000)

    def band(lo, hi):
        return spec[(hz >= lo) & (hz < hi)].sum()

    usb = band(300, 2700)
    assert band(970, 1030) > 0.95 * usb
    assert 10 * np.log10(band(970, 1030) / band(-1030, -970)) > 40
    # a steady tone, a steady envelope: one driver code, the APC target dithering by one step
    words = {r36 for _, _, r36 in pairs}
    assert len({w & 0xFF for w in words}) == 1 and max(words) - min(words) <= 0x100, sorted(map(hex, words))


def test_the_hold_probe_plays_each_held_pair_in_turn():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=14000, extra=[("UV_TX_HOLD", 1)])
    assert ret == 0, (ret, said)
    g = [r70 & 0x7F for _, r70, _ in tx["ssb"]]
    runs = []
    for v in g:
        if not runs or runs[-1][0] != v:
            runs.append([v, 0])
        runs[-1][1] += 1
    held = [(v, n) for v, n in runs if n >= 2400]
    assert [v for v, _ in held][1:8] == [0, 8, 16, 32, 64, 96, 32], held[:9]   # after the ID's gain
    envs = sorted({r36 for _, r70, r36 in tx["ssb"] if r70 & 0x7F == 32})
    assert len(envs) >= 2 and all(mic_pa_ok(e, LOW) for e in envs)   # the top code and the least
    alt8 = [n for v, n in runs if v in (16, 24) and n == 8]
    assert len(alt8) > 250
    assert {r: regs[r] for r in TX_REGS} == {r: 0x1000 + r for r in TX_REGS}


def test_a_tone_between_fft_bins_has_no_block_rate_sidebands():
    # 400 Hz is FFT bin 6.4: with the window after the FFT only, the blocks' joins made sidebands at
    # +-125 Hz (8000 / 64) 27 dB down, on the air too (k6-usbtrx-tx-e); SL_SQRT_WIN takes them
    need_clang()
    ret, said, regs, writes, tx = go(test_ms=3000, run_ms=9000, extra=[("UV_TX_TEST_HZ", 400)])
    pairs = tx["ssb"][56 * 320:-(62 * 320)]
    pairs = pairs[len(pairs) // 4:]
    f = np.array([gain_hz(r70 & 0x7F) - DIAL for _, r70, _ in pairs])
    x = np.exp(2j * np.pi * np.cumsum(f) / 8000)
    n = 1 << int(np.log2(len(x)))
    spec = 10 * np.log10(np.abs(np.fft.fft(x[:n] * np.hanning(n))) ** 2)
    hz = np.fft.fftfreq(n, 1 / 8000)
    spec -= spec.max()
    assert abs(hz[np.argmax(spec)] - 400) < 2
    for side in (275, 525):
        assert spec[np.abs(hz - side) < 8].max() < -40, side


def test_the_base_cutting_the_over_stops_the_player_and_the_module_carries_on():
    # the base's transmit timeout keys down mid-over: the player stops (the ring's bad = 2), the
    # module stops waiting for room, says so, and puts everything back
    need_clang()
    ret, said, regs, writes, tx = go(test_ms=4000, run_ms=9000, cut_us=4_500_000)
    assert ret == 0, said
    assert "TX: CUT (TIMEOUT)" in said, said
    cut = [us for n, a, us in tx["log"] if a == "cut"]
    assert len(cut) == 1
    assert all(us <= cut[0] for us, _, _ in tx["ssb"])
    for reg in TX_REGS:
        assert regs[reg] == 0x1000 + reg, hex(reg)


def test_the_ladder_probe_steps_every_allowed_envelope_code():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 1)])
    assert ret == 0, (ret, said)
    runs = []
    for _, r70, r36 in tx["ssb"]:
        if not runs or runs[-1][0] != (r70, r36):
            runs.append([(r70, r36), 0])
        runs[-1][1] += 1
    held = [k for k, n in runs if n >= 2400 and k[0] == 0x80 | 32]
    assert [r36 & 0xFF for _, r36 in held] == [0x40] + list(range(0xC0, 0xD8)) + [0x40], held
    assert all(mic_pa_ok(r36, LOW) for _, r36 in held)


def test_the_apc_ladder_probe_steps_the_apc_target_up_to_the_low_word():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 2)])
    assert ret == 0, (ret, said)
    runs = []
    for _, r70, r36 in tx["ssb"]:
        if not runs or runs[-1][0] != (r70, r36):
            runs.append([(r70, r36), 0])
        runs[-1][1] += 1
    held = [k[1] for k, n in runs if n >= 2400 and k[0] == 0x80 | 32]
    assert [h >> 8 for h in held[1:-1]] == list(range(0, 161, 10)) + [0xAA], [hex(h) for h in held]
    assert all(mic_pa_ok(h, LOW) for h in held)


def test_the_2d_ladder_probe_steps_apc_and_driver_codes():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 3)])
    assert ret == 0, (ret, said)
    runs = []
    for _, r70, r36 in tx["ssb"]:
        if not runs or runs[-1][0] != (r70, r36):
            runs.append([(r70, r36), 0])
        runs[-1][1] += 1
    held = [k[1] for k, n in runs if n >= 1600 and k[0] == 0x80 | 32]
    assert len(held) == 38 and held[0] == held[-1] == 0x0040, [hex(h) for h in held]
    assert held[1] == 0x3CC0 and held[36] == 0xAAD6
    assert all(mic_pa_ok(h, LOW) for h in held)


def test_the_tables_are_what_the_tool_writes():
    # c/k6/mod/usbtx_tables.h: Tyler's 0x4819 tables with our held-FSK steps (tools/k6_usbtx_tables.py)
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import k6_usbtx_tables as kt
    with open(os.path.join(ROOT, "c", "k6", "mod", "usbtx_tables.h")) as f:
        assert f.read() == kt.header()
    # the steps follow this file's table of our K6 to a Hz
    adv = kt.adv()
    for g in range(97):
        assert abs(adv[g] * 2 * 4000 / 65536 - (gain_hz(g) - DIAL)) < 1.0, g


def test_the_steadiness_probe_holds_each_word_then_writes_them_itself():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 4)])
    assert ret == 0, (ret, said)
    runs = []
    for _, r70, r36 in tx["ssb"]:
        if not runs or runs[-1][0] != (r70, r36):
            runs.append([(r70, r36), 0])
        runs[-1][1] += 1
    held = [k for k, n in runs if n >= 3200]
    assert held[:6] == [(0x80 | 32, 0xAAD6), (0x80 | 32, 0x58D7), (0x80 | 32, 0x41D6), (0x80 | 32, 0x37C8),
                         (0x80, 0xAAD6), (0x80 | 96, 0xAAD6)], [(hex(a), hex(b)) for a, b in held]
    on = [us for n, _, us in tx["log"] if n == "tx_on"][0]
    own = [v for r, v, us in tx["w"] if r == 0x36 and us > on]
    assert [0xAAD6, 0x58D7, 0x41D6] == [v for v in own if v in (0xAAD6, 0x58D7, 0x41D6)][-3:]


def test_the_armed_voice_build_waits_for_a_key_then_runs():
    need_clang()
    code = build(SRC, [("UV_ARM", 600), ("UV_ARM_AFTER_MS", 1000), ("UV_TX_TEST", 6000), ("UV_RUN_MS", 13000)])
    r = {**START, **AURA, 0x36: LOW, **{reg: 0x1000 + reg for reg in TX_REGS}}
    tx = {}
    ret, said, regs, writes = run(r, code=code, level=21, lcd={}, flash={}, keypad=[], tx=tx, spare=12704, scratch_at=0x10000,
                                  count=600_000_000, mmio=[gpioa()], paint=True, keys=[(4_000_000, 4_200_000)],
                                  settings={}, core={"mv": 7900, "mic_fn": lambda k: 0})
    assert ret == 0, (ret, said)
    ready = [i for i, line in enumerate(said) if line.startswith("ARM ready name=USB_VOICE")]
    go = [i for i, line in enumerate(said) if line.startswith("ARM go via=key")]
    keyed = [i for i, line in enumerate(said) if line.startswith("usbvfo tx ")]
    assert ready and go and keyed and ready[0] < go[0] < keyed[0], said[:12]
    assert "dtmf=-1" in said[ready[0]]


def test_the_frequency_probe_plays_its_squares_and_pulses():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 6)])
    assert ret == 0, (ret, said)
    g = [r70 & 0x7F for _, r70, r36 in tx["ssb"] if r36 == 0x58D7]
    assert all(r70 & 0xFF80 == 0x0080 for _, r70, _ in tx["ssb"])
    hold = 2400
    assert g[:3 * hold] == [32] * hold + [0] * hold + [96] * hold
    sq = g[3 * hold:4 * hold]
    assert sq[:4] == [0, 96, 0, 96] and sum(sq) == 96 * hold // 2           # h = 1
    sq = g[5 * hold:6 * hold]
    assert sq[:9] == [0, 0, 0, 96, 96, 96, 0, 0, 0]                           # h = 3, a whole number of
    pu = g[13 * hold:14 * hold]                                                # periods not needed
    assert pu[:16] == [96] + [32] * 7 + [96] + [32] * 7
    assert g[-hold:] == [32] * hold


def pa_sequence(apcs, n=8000):
    """the probe's REG_36 steps (usbtx.h UV_TX_LADDER=5, Tyler's ssb_pa_dyn.c): (APC, code index) a step"""
    m, x, ha, hc, av, cc, out = 0xFFFFFFFF, 2463534242, 0, 0, 0, 0, []
    for _ in range(n):
        x ^= (x << 13) & m
        x ^= x >> 17
        x ^= (x << 5) & m
        if not ha:
            av, ha = apcs[x & 15], 8 + (x >> 4 & 31)
        if not hc:
            cc = x >> 12 & 15
            cc = cc - 11 if cc > 10 else cc
            hc = 1 + (x >> 16 & 7)
        ha, hc = ha - 1, hc - 1
        out.append((av, cc))
    return out


PA_APCS = [40, 48, 54, 58, 62, 66, 70, 76, 82, 90, 100, 112, 126, 140, 155, 170]
PA_CODES = [215, 214, 213, 207, 212, 206, 205, 211, 204, 210, 209]


def test_the_pa_probe_plays_tylers_sequence_between_two_marks():
    need_clang()
    ret, said, regs, writes, tx = go(run_ms=16000, extra=[("UV_TX_LADDER", 5)])
    assert ret == 0, (ret, said)
    w = [r36 for _, r70, r36 in tx["ssb"]][56 * 320:]
    assert all(r70 == 0x80 | 32 for _, r70, _ in tx["ssb"][56 * 320:-(62 * 320)])
    assert w[:2400] == [0x0040] * 2400 and w[2400:2560] == [0xAAD7] * 160 and w[2560:2800] == [0x0040] * 240
    steps = w[2800:2800 + 32000:4]
    want = [min(a, 0xAA) << 8 | PA_CODES[c] for a, c in pa_sequence(PA_APCS)]
    assert steps == want
    assert w[2800 + 32000:2800 + 32000 + 240] == [0x0040] * 240 and w[35040:35200] == [0xAAD7] * 160
    assert all(mic_pa_ok(v, LOW) for v in w)


def test_70_cm_keeps_the_apc_where_our_loop_is_steady():
    need_clang()
    ret, said, regs, writes, tx = go(extra=[("UV_HOME_HZ", 440_850_000)])
    assert ret == 0, said
    assert tx["hz"] == [440_850_000 - DIAL]
    pairs = tx["ssb"]
    assert cw_text(pairs[:56 * 320], CW_ON_70) == "AG7EW" and cw_text(pairs[-(62 * 320):], CW_ON_70) == "AG7EW"
    voice = pairs[56 * 320:-(62 * 320)]
    assert all(r36 >> 8 <= APC_MAX_70 and mic_pa_ok(r36, LOW) for _, _, r36 in voice), sorted({hex(r) for _, _, r in voice})
    assert REST_70 in {r36 for _, _, r36 in voice}
    assert len({r36 & 0xFF for _, _, r36 in voice}) > 1        # 70 cm: the driver codes too


def test_reg18_pga_reg7d_zero_reg50_untouched_and_fsk_hold_aligned():
    need_clang()
    code = build(SRC, [("UV_TX_TEST", 400), ("UV_RUN_MS", 5500)])
    r = {**START, **AURA, 0x36: LOW, 0x18: 0x4525, 0x50: 0x3B20, 0x7D: 0xE952,
         **{reg: 0x1000 + reg for reg in TX_REGS}}
    tx = {}
    ret, said, regs, writes = run(r, code=code, level=21, lcd={}, flash={}, keypad=[], tx=tx, spare=12704, scratch_at=0x10000,
                                  count=600_000_000, mmio=[gpioa()], paint=True,
                                  core={"mv": 7900, "mic_fn": lambda k: 0})
    assert ret == 0, said
    on = [us for n, _, us in tx["log"] if n == "tx_on"][0]
    off = [us for n, _, us in tx["log"] if n == "tx_off"][-1]
    w18 = [v for reg, v, us in tx["w"] if reg == 0x18 and on < us < off]
    w50 = [v for reg, v, us in tx["w"] if reg == 0x50 and on < us < off]
    w58 = [v for reg, v, us in tx["w"] if reg == 0x58 and on < us < off]
    w59 = [v for reg, v, us in tx["w"] if reg == 0x59 and on < us < off]
    w72 = [v for reg, v, us in tx["w"] if reg == 0x72 and on < us < off]
    w7d = [v for reg, v, us in tx["w"] if reg == 0x7D and on < us < off]
    assert w18 == [0x4525 | 0xF807], [hex(v) for v in w18]
    assert not w50, [hex(v) for v in w50]                # REG_50 bit 15 would also silence FSK
    assert w7d == [0xE952 & ~0x1F], [hex(v) for v in w7d]
    assert 0x00E1 in w58 and 0x0808 in w59 and 0x0020 in w72
    assert regs[0x18] == 0x4525 and regs[0x50] == 0x3B20 and regs[0x7D] == 0xE952
    assert any("r18=4525" in s for s in said), said
    assert any("usbvfo r18=4525->fd27 7d=18" in s for s in said), said


def test_2400_hz_consonant_band_passes_cleanly():
    # With the old 300-2100 Hz (4819) FIR, 2400 Hz was down -57 dB and dropped to the APC floor.
    # With the 300-2800 Hz FIR (SL_WINDOW=7373), 2400 Hz must track cleanly at full PA envelope.
    need_clang()
    ret, said, regs, writes, tx = go(test_ms=1000, run_ms=5500, extra=[("UV_TX_TEST_HZ", 2400)])
    assert ret == 0, said
    pairs = tx["ssb"][56 * 320:-(62 * 320)]
    pairs = pairs[len(pairs) // 3:]
    f = np.array([gain_hz(r70 & 0x7F) - DIAL for _, r70, _ in pairs])
    x = np.exp(2j * np.pi * np.cumsum(f) / 8000)
    n = 1 << int(np.log2(len(x)))
    spec = np.abs(np.fft.fft(x[:n] * np.hanning(n))) ** 2
    hz = np.fft.fftfreq(n, 1 / 8000)
    p_want = spec[(hz >= 2370) & (hz <= 2430)].sum()
    p_usb = spec[(hz >= 300) & (hz <= 2900)].sum()
    p_lsb = spec[(hz >= -2430) & (hz <= -2370)].sum()
    assert p_want > 0.90 * p_usb
    assert 10 * np.log10(p_want / p_lsb) > 40
    # PA envelope must be near peak (well above REST=54), not collapsed to the floor
    apcs = [r36 >> 8 for _, _, r36 in pairs]
    assert min(apcs) > 120, (min(apcs), max(apcs))


def test_mic_settle_soft_gate_rides_consonants_and_fades_clicklessly():
    # First 100 ms of live mic has a giant -2 dBFS bias turn-on thump (must be discarded by 150 ms
    # settle), followed by:
    #   - 120 ms silence -> 200 ms loud vowel -> 60 ms stop-consonant dip (must NOT drop to 0x0040!)
    #   - 150 ms vowel + 150 ms soft -22 dB word ending (must stay 100% un-hushed!)
    #   - 400 ms noisy pause (must close in <= 140 ms despite Rayleigh spikes, zero REG_70 chirp)
    #   - 200 ms tone (must wake with clickless soft attack).
    need_clang()
    code = build(SRC, [("UV_TX_TEST", 1500), ("UV_RUN_MS", 7600), ("UV_TX_TEST_MIC", 1), ("UV_PREEMPH", 2)])
    r = {**START, **AURA, 0x36: LOW, 0x18: 0x4525, **{reg: 0x1000 + reg for reg in TX_REGS}}
    tx = {}
    import math
    rng = np.random.default_rng(7)
    noise = (rng.normal(0.0, 90.0, 40000)).astype(int)    # ~-33 dB below 4000 sine (~-55 dBFS room floor)

    def mic_seq(k):
        # k is 8 kHz sample index from KM_MIC_OPEN.
        if k < 800:
            return 25000 if (k & 4) else -25000
        # 800..20000: settle tail + 2.24 s leading CW ID + ~110 ms initial voice silence
        if k < 20000:
            return int(noise[k % len(noise)])
        # t_rel = samples since voice start (8 samples/ms):
        #   0..1600 (200 ms): loud vowel (amp 4000)
        #   1600..2080 (60 ms): mid-word stop consonant silence -> must stay un-hushed!
        #   2080..3280 (150 ms): loud vowel (amp 4000)
        #   3280..4480 (150 ms): soft -22 dB trailing syllable (amp 320) -> must stay un-hushed!
        #   4480..7680 (400 ms): noisy phrase pause -> must close cleanly in <= 140 ms!
        #   7680..10000: tone -> must wake with clickless soft attack!
        t_rel = k - 20000
        n0 = int(noise[k % len(noise)])
        if (0 <= t_rel < 1600) or (2080 <= t_rel < 3280) or (t_rel >= 7680):
            return n0 + int(4000 * math.sin(2.0 * math.pi * 1000.0 * k / 8000.0))
        if 3280 <= t_rel < 4480:
            return n0 + int(320 * math.sin(2.0 * math.pi * 1000.0 * k / 8000.0))
        return n0

    ret, said, regs, writes = run(r, code=code, level=21, lcd={}, flash={}, keypad=[], tx=tx, spare=12704, scratch_at=0x10000,
                                  count=750_000_000, mmio=[gpioa()], paint=True,
                                  core={"mv": 7900, "mic_fn": mic_seq})
    assert ret == 0, said
    voice = tx["ssb"][56 * 320:-(62 * 320)]
    assert all(mic_pa_ok(r36, LOW) for _, _, r36 in voice)
    # 1. Startup begins silently hushed (thump discarded; first 75 ms all 0x0040)
    assert all(r36 == 0x0040 for _, _, r36 in voice[:600]), sorted({hex(r36) for _, _, r36 in voice[:600]})
    # 2. Metered raw mic top must NOT see the -2 dBFS thump
    mic_lines = [s for s in said if s.startswith("usbvfo mic ")]
    assert mic_lines, said
    top_db = int(re.search(r"top=-(\d+)", mic_lines[-1]).group(1))
    assert 18 <= top_db <= 28, mic_lines[-1]
    # 3. 60 ms stop consonant AND 150 ms soft -22 dB trailing syllable must stay 100% un-hushed!
    first_wake = next(i for i, (_, _, r36) in enumerate(voice) if r36 != 0x0040)
    assert all(r36 != 0x0040 for _, _, r36 in voice[first_wake:first_wake + 4400]), "hush chopped stop consonant or soft word ending!"
    # 4. 400 ms NOISY pause after soft word ending MUST taper silently (APC <= 48 in <= 65 ms),
    #    close deterministically to 0x0040 in 60..95 ms (beating RX AGC hiss climb), and stay
    #    chatter-free across the 250 ms warm-muted -> cold-muted pause!
    after_word = voice[first_wake + 4400:]
    hushed_pause = [i for i, (_, r70, r36) in enumerate(after_word) if r36 == 0x0040 and (r70 & 0x7F) == 0]
    assert len(hushed_pause) > 1600, len(hushed_pause)
    tail_ms = hushed_pause[0] / 8.0
    assert 60.0 <= tail_ms <= 95.0, f"post-speech 0x0040 tail was {tail_ms:.1f} ms (expected 60..95 ms)"
    # Progressive hang taper must silence APC to <= 48 within 65 ms so hiss stays ~5 ms
    rel_window = after_word[:hushed_pause[0]]
    silent_idx = next((i for i, (_, _, r36) in enumerate(rel_window) if (r36 >> 8) <= 48), None)
    assert silent_idx is not None and silent_idx / 8.0 <= 65.0, silent_idx
    rel_apcs = [r36 >> 8 for _, _, r36 in rel_window if (r36 & 0xFF) == 0xD7 and 44 <= (r36 >> 8) < (REST >> 8)]
    assert len(set(rel_apcs)) >= 6, rel_apcs[:20]
    # Second half of tail must hold quietly below REST (no APC 64-80 room-noise surge during hang)
    late_apcs = [r36 >> 8 for _, _, r36 in rel_window[len(rel_window) // 2:] if r36 != 0x0040]
    assert late_apcs and float(np.median(late_apcs)) <= 48.0, late_apcs[:20]
    # Zero carrier chirp: during release ramp (r36 != 0x0040), REG_70 must NOT be parked at gain 0!
    assert not any((r70 & 0x7F) == 0 for _, r70, r36 in rel_window if r36 != 0x0040)
    # 5. Soft attack on wake-up after pause: APC glides smoothly from ~44 up rather than slamming to >120
    #    and zero chatter during the noisy pause between hushed_pause[0] and wake2!
    wake2 = next(i for i in range(hushed_pause[-1], len(after_word)) if after_word[i][2] != 0x0040)
    assert all(r36 == 0x0040 for _, _, r36 in after_word[hushed_pause[0]:wake2]), "warm/cold pause chattered!"
    atk_apcs = [after_word[wake2 + j][2] >> 8 for j in range(0, 50, 2)]
    assert atk_apcs[0] < 70 and atk_apcs[-1] > 100 and atk_apcs[-1] > atk_apcs[0] + 30, atk_apcs[:15]
    # Every fully hushed slot parks REG_70 at gain 0 (-572 Hz), except at most the single 125 us wake half-slot.
    unparked = [i for i, (_, r70, r36) in enumerate(voice) if r36 == 0x0040 and (r70 & 0x7F) != 0]
    assert all(i + 1 < len(voice) and voice[i + 1][2] != 0x0040 for i in unparked), unparked


def test_level_22_uses_16khz_mic_and_passes_2400hz_cleanly():
    # On API level 22, usbtrx opens KM_MIC_OPEN_16K (true 16 kHz samples into sl_step, zero ZOH
    # doubling), reports "16k" in uv_mic_say, and passes a 2400 Hz live-mic tone cleanly (>40 dB
    # sideband suppression, peak PA envelope) while still falling back to 8 kHz on level 21.
    need_clang()
    code = build(SRC, [("UV_TX_TEST", 1000), ("UV_RUN_MS", 7000), ("UV_TX_TEST_MIC", 1), ("UV_PREEMPH", 1)])
    r = {**START, **AURA, 0x36: LOW, 0x18: 0x4525, **{reg: 0x1000 + reg for reg in TX_REGS}}
    tx, core = {}, {"mv": 7900}
    import math

    def mic_16k(k):
        # k is 16 kHz sample index from KM_MIC_OPEN_16K: 100 ms thump, then steady 2400 Hz tone
        if k < 1600:
            return 25000 if (k & 8) else -25000
        return int(6000 * math.sin(2.0 * math.pi * 2400.0 * k / 16000.0))

    core["mic_fn"] = mic_16k
    ret, said, regs, writes = run(r, code=code, level=22, lcd={}, flash={}, keypad=[], tx=tx, spare=12704, scratch_at=0x10000,
                                  count=600_000_000, mmio=[gpioa()], paint=True, core=core)
    assert ret == 0, said
    assert any(e[0] == "open_16k" and e[2] == 1 for e in core["mic_log"]), core["mic_log"]
    assert any(s.startswith("usbvfo r18=") and s.endswith(" 16k") for s in said), said
    pairs = tx["ssb"][56 * 320:-(62 * 320)]
    pairs = pairs[len(pairs) // 3:]
    f = np.array([gain_hz(r70 & 0x7F) - DIAL for _, r70, _ in pairs])
    x = np.exp(2j * np.pi * np.cumsum(f) / 8000)
    n = 1 << int(np.log2(len(x)))
    spec = np.abs(np.fft.fft(x[:n] * np.hanning(n))) ** 2
    hz = np.fft.fftfreq(n, 1 / 8000)
    p_want = spec[(hz >= 2370) & (hz <= 2430)].sum()
    p_usb = spec[(hz >= 300) & (hz <= 2900)].sum()
    p_lsb = spec[(hz >= -2430) & (hz <= -2370)].sum()
    assert p_want > 0.90 * p_usb, (p_want, p_usb)
    assert 10 * np.log10(p_want / p_lsb) > 40
    assert min(r36 >> 8 for _, _, r36 in pairs) > 120

    # Same binary on a level 21 base must fall back cleanly to 8 kHz KM_MIC_OPEN and report "8k".
    tx2, core2 = {}, {"mv": 7900, "mic_fn": lambda k: int(6000 * math.sin(2.0 * math.pi * 1000.0 * k / 8000.0))}
    ret2, said2, _, _ = run(dict(r), code=code, level=21, lcd={}, flash={}, keypad=[], tx=tx2, spare=12704, scratch_at=0x10000,
                            count=600_000_000, mmio=[gpioa()], paint=True, core=core2)
    assert ret2 == 0, said2
    assert any(e[0] == "open" and e[2] == 1 for e in core2["mic_log"]), core2["mic_log"]
    assert any(s.startswith("usbvfo r18=") and s.endswith(" 8k") for s in said2), said2


def test_ladder_build_fits_inside_arena():
    need_clang()
    code, _ = build(SRC, [("UV_LADDER", 1)])
    assert len(code) < 11776


