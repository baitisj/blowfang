"""The base image's mic input (c/common/mic.h, docs/mic.md; Jeff 2026-12-23: "Go ahead and add the
mic input in the base firmware image"): the shared part on a PC (c/common/mic_host.c). The
transmit gate's rule (mic_air_ok: the mic converter on with the PA on only in 70 cm and on the
two standing test channels) and the sample feed (two 16-bit counter reads a sample, scaled,
late reads filled, a full ring counted, the 16-bit wraps). The K6's backend runs it in the
emulator in tests/test_k6_mic_base.py."""
import os
import shutil
import subprocess

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMMON = os.path.join(ROOT, "c", "common")
FS = 24000                       # mic.h MIC_FS
STEP = 12000                     # 96 MHz / 8 kHz


@pytest.fixture(scope="module")
def host(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("needs a C compiler")
    exe = str(tmp_path_factory.mktemp("mic") / "mic_host")
    subprocess.run([
        cc,
        "-std=c99",
        "-D_DEFAULT_SOURCE",
        "-O1",
        "-Wall",
        "-Wextra",
        "-Wconversion",
        "-Wno-sign-conversion",
        "-Werror",
        "-I" + COMMON,
        os.path.join(COMMON, "mic_host.c"),
        os.path.join(COMMON, "mic.c"),
        "-o",
        exe,
        "-lm",
    ], check=True)

    def go(*args):
        out = subprocess.run([exe, *map(str, args)], check=True, capture_output=True, text=True).stdout
        return out.splitlines()
    return go


def feed(host, ring, step, t0, h0, pairs):
    args = [
        "feed",
        ring,
        step,
        t0,
        h0,
    ]
    for t, h in pairs:
        args += [t & 0xFFFF, h & 0xFFFF]
    lines = host(*args)
    if lines[0] != "start 0":
        return lines[0], None, None
    slots = [int(x.split()[1]) for x in lines[1:-2]]
    lost, fills = (int(v) for v in lines[-2].split()[1::2])
    got = [int(v) for v in lines[-1].split()[2:]]
    return slots, (lost, fills), got


def test_the_gate_takes_70cm_and_the_two_test_channels_only(host):
    cases = {
        430_000_000: 0,           # the band edge itself: a signal would spill below it
        430_010_000: 1,
        440_850_000: 1,           # the bench channel
        446_000_000: 1,
        449_990_000: 1,
        450_000_000: 0,
        429_990_000: 0,
        425_000_000: 0,           # north of Line A: nothing at 420-430
        146_520_000: 0,           # 2 m calling: not a test channel
        145_750_000: 1,           # 2 m standing test channel
        145_747_500: 1,
        145_752_500: 1,
        145_740_000: 0,
        145_760_000: 0,
        223_440_000: 1,           # 1.25 m standing test channel
        223_450_000: 1,
        223_460_000: 0,
        223_420_000: 0,
        162_550_000: 0,
        121_500_000: 0,           # never airband
        0: 0,
        4_294_967_295: 0,
    }
    lines = host("gate", *cases)
    assert {int(a): int(b) for a, b in (ln.split() for ln in lines)} == cases


def test_a_sample_is_the_mean_density_at_full_scale(host):
    # all ones, all zeros, half, a quarter
    slots, (lost, fills), got = feed(host, 16, STEP, 0, 0, [
        (STEP, STEP),
        (2 * STEP, STEP),
        (3 * STEP, STEP + STEP // 2),
        (4 * STEP, STEP + STEP // 2 + STEP // 4),
    ])
    assert slots == [1, 1, 1, 1] and lost == 0 and fills == 0
    assert got == [FS, -FS, 0, -FS // 2]


def test_a_late_or_early_read_is_scaled_back_to_the_step(host):
    # +-3 % jitter: each read is still its own window's mean, at full scale
    slots, _, got = feed(host, 16, STEP, 100, 50, [
        (100 + STEP + 360, 50 + (STEP + 360) * 3 // 4),
        (100 + 2 * STEP, 50 + (STEP + 360) * 3 // 4 + (STEP - 360) * 3 // 4),
    ])
    assert slots == [1, 1] and all(abs(v - FS // 2) <= 2 for v in got), got


def test_a_read_past_one_and_a_half_steps_fills_the_steps_it_covered(host):
    slots, (lost, fills), got = feed(host, 16, STEP, 0, 0, [
        (3 * STEP + 100, 3 * STEP + 100),       # three steps' worth at all ones
        (3 * STEP + 100 + 5000, 3 * STEP + 100),  # under half a step: waits for the next
        (4 * STEP + 100, 3 * STEP + 100),       # then one step of all zeros
    ])
    assert slots == [3, 0, 1] and fills == 1 and lost == 0
    assert got == [FS, FS, FS, -FS]


def test_the_counters_wrap_at_16_bits(host):
    t0, h0 = 0xFFFF - 5000, 0xFFFF - 100
    pairs = [(t0 + k * STEP, h0 + k * STEP // 2 + (k * STEP // 4 if k % 2 else 0)) for k in range(1, 9)]
    slots, (lost, _), got = feed(host, 16, STEP, t0, h0, pairs)
    assert slots == [1] * 8 and lost == 0 and len(got) == 8
    assert all(abs(v) <= FS for v in got)
    assert got[0] == FS // 2 and got[1] == -FS // 2


def test_a_full_ring_drops_the_newest_and_counts_them(host):
    pairs = [(k * STEP, k * STEP) for k in range(1, 21)]
    slots, (lost, _), got = feed(host, 16, STEP, 0, 0, pairs)
    assert len(got) == 16 and lost == 4


def test_a_ring_it_cannot_use_is_refused(host):
    assert feed(host, 24, STEP, 0, 0, [])[0] == "start -1"      # not a power of two
    assert feed(host, 8, STEP, 0, 0, [])[0] == "start -1"       # too small
    assert feed(host, 0, STEP, 0, 0, [])[0] == "start -1"       # no ring
    assert feed(host, 16, 40000, 0, 0, [])[0] == "start -1"     # a step past half the counter


def tone(x, fs, f):
    x = np.asarray(x, float)
    x = x - x.mean()
    n = np.arange(len(x))
    w = np.hanning(len(x))
    c = np.exp(-2j * np.pi * f / fs * n)
    a = 2 * abs(np.sum(x * w * c)) / np.sum(w)
    spec = np.abs(np.fft.rfft(x * w)) ** 2
    k = int(round(f / fs * len(x)))
    sig = spec[k - 3:k + 4].sum()
    return a, 10 * np.log10(sig / (spec.sum() - sig - spec[:3].sum()))


def test_a_modelled_stream_reads_clean_through_jitter(host):
    """a first-order 1-bit stream (density 0.51 + a 1 kHz tone at 5 %), read with +-40 clocks of
    interrupt jitter: the level is right and the jitter costs little against reads on time"""
    def run(jit):
        lines = host("stream", 1024, STEP, 4000, 0.51, 1000.0, 0.05, jit)
        x = [int(ln.split()[1]) for ln in lines if ln.startswith("s ")]
        assert lines[-1] == "lost 0 fills 0"
        return np.array(x[100:])
    on_time, jittery = run(0), run(40)
    assert len(on_time) == len(jittery) == 3900
    assert abs(on_time.mean() / FS - 0.02) < 0.002
    a0, s0 = tone(on_time, 8000, 1000)
    a1, s1 = tone(jittery, 8000, 1000)
    assert abs(a0 / FS - 0.1) < 0.005 and abs(a1 / FS - 0.1) < 0.005
    assert s0 > 28 and s1 > s0 - 2, (s0, s1)
