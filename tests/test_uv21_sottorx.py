"""[S12] the UV-21 Pro port's built-in sotto 1200 receiver (radios/uv21/fw/src/sotto.rs,
radios/uv21/sotto/uv21_sotto.c) in the emulated radio of sim/uv21/board.py: `um s` (or a long 0)
leaves SURF, the receiver checks its codebook in the SPI flash at 0x1F0000 (the K6's image,
radios/uv21/build/sotto/sotto-cb.bin, as cbspi.c wrote it on the radio), arms the RF chip's FSK
receiver, listens, and SURF comes back. Without the codebook it plays nothing. Neither path writes
the SPI flash or a transmit register. SPDX-License-Identifier: MIT"""
import os
import re
import sys

import pytest

pytest.importorskip("unicorn")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from sim.uv21.board import KEY, Station, UV21Board, build  # noqa: E402
import test_uv21_bringup as bu  # noqa: E402
from test_uv21_surf import until, wait  # noqa: E402

CB = os.path.join(ROOT, "radios", "uv21", "build", "sotto", "sotto-cb.bin")
CB_SPI = 0x1F0000
HZ = 440_850_000
WRITES = (0x06, 0x02, 0x20, 0x52, 0xD8, 0xC7, 0x60, 0x01)   # write enable, program, erases, status


@pytest.fixture(scope="module", params=["rust", "c"])
def built(request):
    """each test on the Rust port and on the C base (radios/uv21/base, stage D on: modules on C)"""
    if request.param == "rust":
        return build()
    from sim.uv21 import equiv
    return equiv.image_c(key=KEY)


def radio(built, codebook):
    b = UV21Board(*built, band=[Station("a", 439_500_000, -70)])
    if codebook:
        img = open(CB, "rb").read()
        b.nor_mem[CB_SPI:CB_SPI + len(img)] = img
    b.run(until="boot done", limit=300_000_000)
    wait(b, 1)
    return b


def listen(b, seconds):
    b.serial_in(f"um s {HZ:08x} {seconds:04x}\n".encode())
    m, out = until(b, r"so ret r=[0-9a-f]{8} stk=[0-9a-f]{4}", seconds + 20)
    assert m, out[-600:]
    if "surf ram" not in out[out.index(m.group(0)):]:      # SURF starts again after the receiver
        m2, more = until(b, r"surf ram", 10)
        assert m2, more[-300:]
        out += more
    return out


@pytest.mark.skipif(not os.path.exists(CB), reason="needs sh radios/uv21/sotto/build.sh")
def test_listens_with_the_codebook_and_surf_comes_back(built):
    b = radio(built, True)
    out = listen(b, 2)
    assert "um ok s" in out and "so begin hz=1a46d650" in out
    assert "so start hz=440850000 cb=1" in out, out[-800:]         # the codebook checks
    assert "so end pk=0 good=0" in out and "so pcm=" in out and "so ret r=00000000 stk=" in out
    # it armed the FSK receiver as the K6 pager's D/2400 rung (direct 2-FSK, the one the BK4829
    # decodes on air: job s12rx3), with its sync words and XL length, then turned it off again;
    # the PA register only ever got its off value
    w = b.rf_writes()
    assert (0x58, 0x00E9) in w and (0x72, 0x60CB) in w and (0x5D, 0x7F00) in w and (0x5A, 0x076B) in w
    assert any(r == 0x2B and v & 0x0400 and not v & 0x4000 for r, v in w)   # RX HPF and DC cancel off
    assert (0x58, 0x0000) in w[[i for i, x in enumerate(w) if x == (0x58, 0x00E9)][-1]:]
    assert {v for r, v in b.tx_watch if r == 0x36} <= {0x0022}
    assert not [op for op in b.nor_ops if op[0] in WRITES]
    # the run's summary follows SURF's alive line from then on (a speaker check is made with the
    # cable out: the line is there to read once it's back)
    m, more = until(b, r"alive surf[^\n]* bat_adc=\d+ bars=\d\s+so last pk=0 g=0 f=0/0 late=0 pcm=[0-9a-f]{8}", 12)
    assert m, more[-300:]


def test_without_the_codebook_it_plays_nothing(built):
    b = radio(built, False)
    out = listen(b, 2)
    assert "so start hz=440850000 cb=-1" in out, out[-800:]
    assert "so ret r=ffffffff stk=" in out
    assert not [op for op in b.nor_ops if op[0] in WRITES]


def test_um_s_refuses_a_frequency_out_of_range(built):
    b = radio(built, False)
    b.serial_in(b"um s 00001000 0002\n")
    m, out = until(b, r"um (ok|bad)[^\r\n]*", 3)
    assert m and m.group(0).startswith("um bad sotto"), out[-300:]


def lit(b):
    return sum(1 for row in b.screen_rgb() for px in row if px != (0, 0, 0))


@pytest.mark.skipif(not os.path.exists(CB), reason="needs sh radios/uv21/sotto/build.sh")
def test_armed_it_waits_with_no_timeout_until_exit(built):
    """`um s HZ 0` (a bench check armed ahead of time, the cable then pulled): no timeout, the prompt
    on the screen, and EXIT, which the listen ignored until 2026-11-30, gives SURF back"""
    b = radio(built, True)
    b.serial_in(f"um s {HZ:08x} 0000\n".encode())
    m, out = until(b, r"so start [^\r\n]*cb=1", 20)
    assert m, out[-300:]
    out = ""
    end = b.seconds + 70                               # longer than a long 0's 60 s
    while b.seconds < end:
        out += b.step(2_000_000)
    assert "so end" not in out and "surf" not in out, out[-300:]
    assert re.search(r"alive sotto s=[0-9a-f]{4} bat_adc=\d+ bars=\d", out), out[-300:]
    assert lit(b) > 100                                 # (SOTTO RX, READY, the prompt, EXIT LEAVES)
    b.tap("EXIT", 0.15)
    m, out = until(b, r"surf ram", 10)
    assert m and "so end pk=0" in out, out[-300:]


@pytest.mark.skipif(not os.path.exists(CB), reason="needs sh radios/uv21/sotto/build.sh")
def test_the_power_switch_works_while_it_listens(built):
    """the receiver never looked at the power switch until 2026-11-30: the knob did nothing"""
    b = radio(built, True)
    b.serial_in(f"um s {HZ:08x} 0000\n".encode())
    m, out = until(b, r"so start [^\r\n]*cb=1", 20)
    assert m and b.pins.out(*bu.LATCH) == 1, out[-300:]
    b.ext[bu.SENSE] = 1                                 # the switch turned off
    for _ in range(200):                                # (off, it sleeps: no virtual time to wait on)
        b.step(200_000)
        if b.pins.out(*bu.LATCH) == 0:
            break
    assert b.pins.out(*bu.LATCH) == 0
