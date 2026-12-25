"""[S12] sotto 1200 receive and decode for the UV-21 Pro (radios/uv21/sotto): the K6 voice pager's
library built for the AT32F421's Cortex-M4, with the codebook read from (stand-in) SPI flash.
On the emulated M4 it must play exactly what the K6's host build (c/k6/pager_host_lr) plays from
the same 0xA9 packets, fit the flash the port has left, and keep up with 120 MHz. Needs
sh radios/uv21/sotto/build.sh (clang, ld.lld, a host cc), make -C c/k6 pager_host_lr, and
unicorn, capstone and numpy. SPDX-License-Identifier: MIT"""
import os
import subprocess
import sys
import tempfile

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, "radios", "uv21", "build", "sotto")
ELF = os.path.join(OUT, "bench.elf")
HOST_LR = os.path.join(ROOT, "c", "k6", "pager_host_lr")
sys.path.insert(0, os.path.join(ROOT, "radios", "uv21", "sotto"))

pytest.importorskip("unicorn")
pytest.importorskip("capstone")
pytestmark = pytest.mark.skipif(
    not (os.path.exists(ELF) and os.path.exists(HOST_LR)),
    reason="needs sh radios/uv21/sotto/build.sh and make -C c/k6 pager_host_lr")

import bench_uv21 as bench  # noqa: E402

# the flash the port pays for the library and its receiver and player (uv21_sotto.c), codebook in
# SPI: 16,787 B on 2026-11-28; port 21 was 26,104 B of the 61,440 B app area. Signed modules over
# the air (2026-11-30: c/common/mod_core's check, which the cable path shares, and mod_rx) took it
# from 17,905 to 19,668 B; the port is 47,188 B of the app area. sotto's fast synthesizer
# (FX_FAST_SYNTH, 2026-12-25, so the UV-21 keeps playing what the K6 plays): 19,751 -> 20,999 B;
# the base image is 46,560 B of the app area
FLASH_BUDGET = 21 * 1024


def host_pcm(packets, xl):
    with tempfile.TemporaryDirectory() as d:
        open(f"{d}/p.bin", "wb").write(b"".join(packets))
        args = [HOST_LR] + (["-x"] if xl else []) + ["-b", "6144", f"{d}/p.bin", f"{d}/o.raw"]
        out = subprocess.run(args, check=True, capture_output=True, text=True).stdout.split()
        return dict(kv.split("=", 1) for kv in out), np.fromfile(f"{d}/o.raw", "<i2")


@pytest.mark.parametrize("profile,frames,lose", [("XL", 70, []), ("XL", 70, [1]), ("L", 40, [2])])
def test_the_m4_plays_what_the_k6_plays(profile, frames, lose):
    """bit for bit, a lost packet concealed alike"""
    res, pcm = bench.run(ELF, frames=frames, profile=profile, lose=lose)
    sent = [p for i, p in enumerate(bench.packets_of(bench.frames_of(frames), profile)) if i not in lose]
    st, ref = host_pcm(sent, profile == "XL")
    m4 = np.frombuffer(pcm, "<i2")
    assert int(st["total"]) == frames
    assert len(m4) == len(ref) == frames * 320
    assert np.array_equal(m4, ref)


def test_it_keeps_up_at_120_mhz():
    """the worst 40 ms slot well inside the budget with the radio's measured flash timing (job
    s12ws1: the prefetch hides the fetch wait states). With no prefetch at all (--ws 3, which the
    radio disproved) the worst slot would be about the whole budget, so that bound isn't held."""
    res, _ = bench.run(ELF, frames=70, lose=[1])
    assert res["load_pct_worst"] < 60, res
    # the RF chip's FSK FIFO holds 8 words, 71 ms of air at 1800 baud: the firmware empties it
    # from the decoder's yield hook, so no stretch between yields may come near that, even at
    # the slow bound
    slow, _ = bench.run(ELF, frames=20, ws=3, data_ws=3)
    assert slow["yield_gap_us"] < 20_000, slow


def test_it_fits_and_reads_its_codebook_from_spi():
    size = dict(kv.split("=") for kv in open(os.path.join(OUT, "size.txt")).read().split())
    assert int(size["flash"]) <= FLASH_BUDGET, size
    # the K6's image format and table (c/common/sp_cb.h): the same bytes the K6 reads at 0x100000
    img = open(os.path.join(OUT, "sotto-cb.bin"), "rb").read()
    assert img[:4] == b"K6CB" and len(img) == 32 + 30720
    nm = subprocess.run(["llvm-nm", os.path.join(OUT, "fit.elf")], capture_output=True, text=True).stdout
    assert "fx_cb0" not in nm and "sp_flash_read" in nm
    assert "sp_flash_write" not in nm and "sp_flash_erase4k" not in nm   # (no install path linked)


def test_the_receivers_packet_check_reads_the_k6_pagers_packets(tmp_path):
    """sottorx_core.h's PN9 + CRC check (the sottorx module's and the port's) against modem/pager.py's
    0xA9 packets: good ones pass, a flipped bit fails, word-swapped bytes are found as such"""
    exe = tmp_path / "srx"
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-std=c99", "-Wall", "-Werror",
                    "-I" + os.path.join(ROOT, "radios", "uv21", "mod"),
                    os.path.join(ROOT, "radios", "uv21", "sotto", "srx_check_host.c"), "-o", str(exe)], check=True)
    pk = bench.packets_of(bench.frames_of(70), "XL")
    bad = bytearray(pk[1])
    bad[40] ^= 4
    sw = bytes(pk[0][i ^ 1] for i in range(len(pk[0])))
    out = subprocess.run([str(exe)], input=b"".join(pk) + bytes(bad) + sw, capture_output=True,
                         check=True).stdout.decode().split("\n")
    assert out[:len(pk)] == ["ok a9"] * len(pk)
    assert out[len(pk):len(pk) + 2] == ["bad", "swap a9"]


def test_the_compressor_holds_peaks_and_lifts_the_rest(tmp_path):
    """loud.h: quiet speech goes up 12 dB, no sample passes -1 dBFS, full scale in doesn't overflow"""
    exe = tmp_path / "loud"
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-std=c99", "-Wall", "-Werror",
                    os.path.join(ROOT, "radios", "uv21", "sotto", "loud_host.c"), "-o", str(exe)], check=True)

    def run(x):
        out = subprocess.run([str(exe)], input=np.asarray(x, "<i2").tobytes(), capture_output=True, check=True).stdout
        return np.frombuffer(out, "<i2").astype(int)
    rng = np.random.default_rng(3)
    quiet = rng.integers(-2000, 2000, 8000)
    assert np.abs(run(quiet) - quiet * 1020 // 256).max() <= 1
    for loudest in (12000, 32767):
        y = run(np.clip(rng.normal(0, loudest / 4, 16000), -loudest, loudest))
        assert np.abs(y).max() <= 29000 and np.sqrt((y ** 2.0).mean()) > 4000
    assert np.abs(run(np.array([32767, -32768] * 4000))).max() <= 29000


@pytest.mark.parametrize("guard,want", [(None, "good"), ("0", "bad")])
def test_a_spurious_almost_full_interrupt_does_not_empty_the_fifo(tmp_path, guard, want):
    """on the radio (jobs s12pkt18a-h): 552 of 552 packets with the guard, 26 of 368 bad without"""
    exe = tmp_path / "guard"
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-std=c99", "-Wall", "-Werror", "-DSR_BAUD=2400",
                    *(["-DSR_GUARD_MS=" + guard] if guard else []),
                    "-I" + os.path.join(ROOT, "radios", "uv21", "mod"),
                    os.path.join(ROOT, "radios", "uv21", "sotto", "srx_guard_host.c"), "-o", str(exe)], check=True)
    assert subprocess.run([str(exe)], capture_output=True, text=True, check=True, timeout=10).stdout.strip() == want
