"""The shared BK4819-family receiver (c/common/bk_rx.inc) on the host, under ASan and UBSan:
the frequency word for every trim against exact arithmetic, and each register function's reads
and writes in order (the radios' recorded streams hold them to that order: test_uv21_equiv)."""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SRC = os.path.join(ROOT, "c", "common", "bk_rx_host.c")
XTAL = [40, 35, 30, 25, 20, 15, 10, 5, 0, 5, 10, 15, 20, 25, 30, 35, 40]

CC = shutil.which("cc") or shutil.which("clang") or shutil.which("gcc")
need_cc = pytest.mark.skipif(not CC, reason="no host C compiler")


@pytest.fixture(scope="module")
def out(tmp_path_factory):
    exe = str(tmp_path_factory.mktemp("bkrx") / "bk_rx_host")
    subprocess.run([CC, "-std=c99", "-O1", "-g", "-Wall", "-Wextra", "-Werror", "-Wconversion",
                    "-Wno-sign-conversion", "-fsanitize=address,undefined",
                    "-fno-sanitize-recover=all", "-o", exe, SRC], check=True)
    return subprocess.run([exe], check=True, capture_output=True, text=True).stdout.splitlines()


def section(lines, name):
    i = lines.index(name)
    j = next((k for k in range(i + 1, len(lines)) if not lines[k][:2] in ("w ", "r ", "af")),
             len(lines))
    return lines[i + 1:j]


@need_cc
def test_word_is_exact_for_every_trim(out):
    words = [ln.split()[1:] for ln in out if ln.startswith("word ")]
    assert len(words) == 16 * 18
    for hz, idx, got in ((int(a), int(b), int(c)) for a, b, c in words):
        i = idx if idx <= 16 else 8                     # out of range: no correction
        w = hz // 10
        adj = w // 10_000_000 * XTAL[i] + w % 10_000_000 * XTAL[i] // 10_000_000
        want = (w + adj if i > 8 else w - adj) & 0xFFFFFFFF
        assert got == want, (hz, idx)
        # and within one count of the exact correction, everywhere in the chip's range
        if hz <= 1_300_000_000:
            exact = w * (1 + (XTAL[i] if i > 8 else -XTAL[i]) / 10_000_000)
            assert abs(got - exact) <= 1, (hz, idx)


@need_cc
def test_word_without_trim_is_hz_over_10(out):
    assert "word 440850000 8 44085000" in out
    assert "word 144390000 17 14439000" in out          # (17: out of range, none)


@need_cc
def test_freq_writes_low_then_high(out):
    assert section(out, "freq") == ["w 38 af08", "w 39 02a0"]   # 44085000 = 0x02A0AF08


@need_cc
def test_arm_writes_first_then_on(out):
    assert section(out, "arm") == ["w 30 0200", "w 30 bff1", "w 30 0000", "w 30 bff1",
                                   "w 30 02f0", "w 30 bff1"]   # (0x02FE: the TX bits dropped)


@need_cc
def test_no_function_writes_the_pa_the_gpio_or_transmit_bits(out):
    writes = [ln.split() for ln in out if ln.startswith("w ")]
    assert writes and all(r not in ("36", "33") for _, r, _ in writes)
    assert all(int(v, 16) & 0x000E == 0 for _, r, v in writes if r == "30")


@need_cc
def test_squelch_opens_all_the_way_and_puts_back(out):
    assert section(out, "squelch") == [
        "r 4d a012", "r 4e 5a21", "r 4f 2b2c", "r 78 3d3e",   # saved first
        "w 4d a0ff", "w 4e 5aff", "w 4f 7f7f", "w 78 0000",   # glitch 255, noise 127, RSSI 0
        "w 4d a012", "w 4e 5a21", "w 4f 2b2c", "w 78 3d3e"]   # back as it was


@need_cc
def test_gain_fixed_then_agc(out):
    assert section(out, "gain") == ["w 13 037e", "w 7e b432",  # GAINS[2], REG_7E bit 15 + 0x3000
                                    "w 13 0123", "w 7e 5432"]   # the AGC as it was


@need_cc
def test_demod_writes_the_if_only_once_zero_if_has_been_used(out):
    assert section(out, "demod") == [
        "w 73 ffef", "af 6140 zif 0",                          # FM: AFC as it was, no REG_3D
        "w 3d 0000", "w 73 0010", "af 6540 zif 1",             # DSB: zero IF, AFC off
        "w 3d 2aaa", "w 73 0010", "af 6740 zif 1",             # AM: the IF back, AFC off
        "w 3d 2aaa", "w 73 0000", "af 6140 zif 1"]             # FM: the IF back, AFC as it was


@need_cc
def test_the_chip_reaches_every_access(out):
    assert out[-1] == "chip 1"
