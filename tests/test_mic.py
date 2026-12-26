"""The base image's mic input (c/common/mic.h, docs/mic.md; Jeff 2026-12-23: "Go ahead and add the
mic input in the base firmware image"): the shared part on a PC (c/common/mic_host.c). The
transmit gate's rule (mic_air_ok: the mic converter on with the PA on only in 2 m, 1.25 m and
70 cm; mic_pa_ok: the PA's level never above the radio's low power) and the sample feed (two 16-bit counter reads a sample, scaled,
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
        os.path.join(COMMON, "ssbtx.c"),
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


def test_the_gate_takes_2m_125m_and_70cm_only(host):
    """Jeff's choice for the USB transceiver (2026-12-25): 144-148, 222-225 and 430-450 MHz, 10 kHz
    in from each edge; 6 m only after a harmonic check (MIC_AIR_6M, not in this build)"""
    cases = {
        430_000_000: 0,           # the band edge itself: a signal would spill below it
        430_010_000: 1,
        440_850_000: 1,           # the bench channel
        446_000_000: 1,
        449_990_000: 1,
        450_000_000: 0,
        429_990_000: 0,
        425_000_000: 0,           # north of Line A: nothing at 420-430
        144_000_000: 0,
        144_010_000: 1,
        144_200_000: 1,           # the SSB calling frequency (the USB VFO's start)
        146_520_000: 1,
        145_750_000: 1,           # 2 m standing test channel
        147_990_000: 1,
        148_000_000: 0,
        150_000_000: 0,
        222_000_000: 0,
        222_100_000: 1,
        223_440_000: 1,           # 1.25 m standing test channel
        224_990_000: 1,
        225_000_000: 0,
        50_125_000: 0,            # 6 m: not until the harmonic check
        52_525_000: 0,
        162_550_000: 0,
        121_500_000: 0,           # never airband
        0: 0,
        4_294_967_295: 0,
    }
    lines = host("gate", *cases)
    assert {int(a): int(b) for a, b in (ln.split() for ln in lines)} == cases


def test_the_pa_level_never_above_low_power(host):
    low = 0xAAD7                  # the K6's low power word: APC 0xAA, PACTL, driver 2, gain 7
    cases = {
        0xAAD7: 1,                # low power itself
        0x00D7: 1,                # APC down to nothing
        0x5590: 1,                # lower APC, driver 2, gain 0
        0xAA57: 1,                # PACTL off (the PA off)
        0xAA97: 1,                # bit 6 clear
        0xABD7: 0,                # APC one over
        0xAADF: 0,                # driver 3: over low's 2
        0xAAFF: 0,                # the high power word's gains
        0x10F7: 0,                # driver 6
        0x003F: 0,                # driver 7, whatever the APC
    }
    lines = host("pa", f"{low:04x}", *(f"{v:04x}" for v in cases))
    assert {int(a, 16): int(b) for a, b in (ln.split() for ln in lines)} == cases
    # a low word without bit 6 keeps it clear
    assert host("pa", "aa97", "aad7", "aa97") == ["aad7 0", "aa97 1"]


def test_the_ssb_player_plays_checked_pairs_and_stops_on_a_bad_one(host):
    # c/common/ssbtx.h: pairs (REG_70 << 16 | REG_36) out in order, then the ring dry
    assert host("ssb", "aad7", "16", "008040d7", "00a0aad7", "00ff0057") == [
        "start 0",
        "next 1 008040d7",
        "next 1 00a0aad7",
        "next 1 00ff0057",
        "next 0 00000000",
        "next 0 00000000",
        "dry 2 late 0 bad 0",
    ]
    # an envelope over low power stops it, and nothing after it plays
    assert host("ssb", "aad7", "16", "008040d7", "0080abd7", "008040d7") == [
        "start 0",
        "next 1 008040d7",
        "next -1 00000000",
        "next 0 00000000",
        "dry 0 late 0 bad 1",
    ]
    # REG_70 with tone 1's byte set: refused the same way
    assert host("ssb", "aad7", "16", "808040d7")[1:] == [
        "next -1 00000000",
        "next 0 00000000",
        "dry 0 late 0 bad 1",
    ]
    # a ring that isn't a power of two, or too small
    assert host("ssb", "aad7", "24") == ["start -3"]
    assert host("ssb", "aad7", "8") == ["start -3"]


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


def test_16khz_stream_with_dc_blocker_removes_offset_and_keeps_tone(host):
    """16 kHz capture (STEP/2 = 6000) with mic_dc_block(1): a large DC offset (density 0.55 -> +0.10
    of FS) settles to ~0 while a 1 kHz tone keeps its exact amplitude and clean SINAD through jitter"""
    step16 = STEP // 2

    def run(jit):
        lines = host("stream_dc", 1024, step16, 8000, 0.55, 1000.0, 0.05, jit)
        x = [int(ln.split()[1]) for ln in lines if ln.startswith("s ")]
        assert lines[-1] == "lost 0 fills 0"
        return np.array(x[3000:])
    on_time, jittery = run(0), run(40)
    assert len(on_time) == len(jittery) == 5000
    assert abs(on_time.mean() / FS) < 0.002, on_time.mean() / FS
    assert abs(jittery.mean() / FS) < 0.002, jittery.mean() / FS
    a0, s0 = tone(on_time, 16000, 1000)
    a1, s1 = tone(jittery, 16000, 1000)
    assert abs(a0 / FS - 0.1) < 0.005 and abs(a1 / FS - 0.1) < 0.005, (a0 / FS, a1 / FS)
    assert s0 > 24 and s1 > s0 - 2, (s0, s1)
