"""PigAlarm's per-owner settings block (c/common/pigcfg.h, modem/pigcfg.py; Jeff 2026-12-22, for the
release: "Move to settings first"). The header is built for the host and checked against the
Python side and against the Morse tables the relay used so far; the K6's receiver (pig16alrx) is
built, its block written as the installer does, and run on the emulated K6 to see it tune there.
SPDX-License-Identifier: MIT"""
import ctypes
import importlib.util
import os
import random
import shutil
import struct
import subprocess
import sys

import pytest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402

sys.path.insert(0, ROOT)
from modem import k6mod, pigcfg  # noqa: E402

HDR = os.path.join(ROOT, "c", "common", "pigcfg.h")
ALRX = os.path.join(ROOT, "c", "k6", "mod", "pig16alrx.c")
RX = os.path.join(ROOT, "c", "k6", "mod", "pig16rx.c")
HOST = r'''
#define PIGCFG_MORSE 1
#include "pigcfg.h"
unsigned morse(const char *call, unsigned *w, unsigned nw) { return pigcfg_morse(call, w, nw); }
unsigned sum(const unsigned char *b) { return pigcfg_sum(b); }
int load(const void *blk, void *out) { return pigcfg_load((const pigcfg_t *)blk, (pigcfg_t *)out); }
unsigned down(const void *blk, unsigned *set) { return pigcfg_down((const pigcfg_t *)blk, set); }
int size(void) { return (int)sizeof(pigcfg_t); }
'''


@pytest.fixture(scope="module")
def lib(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("no C compiler")
    d = tmp_path_factory.mktemp("pigcfg")
    src, so = d / "h.c", d / "h.so"
    src.write_text(HOST)
    subprocess.run([cc, "-std=c11", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-O1",
                    "-I", os.path.dirname(HDR), str(src), "-o", str(so)], check=True)
    lib = ctypes.CDLL(str(so))
    lib.morse.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_uint32), ctypes.c_uint]
    lib.sum.argtypes = [ctypes.c_char_p]
    lib.load.argtypes = [ctypes.c_char_p, ctypes.c_char_p]
    lib.down.argtypes = [ctypes.c_char_p, ctypes.POINTER(ctypes.c_uint32)]
    return lib


def morse(lib, call, nw=5):
    w = (ctypes.c_uint32 * nw)()
    n = lib.morse(call.encode(), w, nw)
    return n, list(w)


def block(call="AG7EW", up=440_850_000, down=145_750_000, pl=1000, s=0):
    return pigcfg.MAGIC + call.encode().ljust(8, b"\0") + struct.pack("<IIHH", up, down, pl, s)


def mini_mod():
    spec = importlib.util.spec_from_file_location(
        "mini_mod", os.path.join(ROOT, "radios", "uv5rmini", "tools", "mini_mod.py"))
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def test_the_block_is_28_bytes(lib):
    assert lib.size() == pigcfg.SIZE == 28


def test_the_morse_is_the_relays_ag7ew_table(lib):
    """pig16_tx.h's table, sent before and after every over until now"""
    n, w = morse(lib, "AG7EW")
    assert n == 52 and w[:2] == [0x5771771D, 0x0001DD11] and w[2:] == [0, 0, 0]


@pytest.mark.parametrize("call", ["KD7XY", "W1AW0", "N0CAL", "AB1CD", "K7ZZZ", "VE7QQ"])
def test_the_morse_is_mini_mods_for_five_letter_calls(lib, call):
    """tools/mini_mod.py build --callsign (pdxlocations, PR 592) makes the same units at build time"""
    d = {x.split("=", 1)[0]: x.split("=", 1)[1] for x in mini_mod().station_defines(call)}
    words = [int(v.rstrip("u"), 16) for v in d["P16_CW_WORDS"].strip("{}").split(",")]
    n, w = morse(lib, call)
    assert n == int(d["P16_CW_N"]) and w[:len(words)] == words


def test_the_longest_call_fits_and_a_bad_one_doesnt(lib):
    n, _ = morse(lib, "0000000")          # 7 of the longest character: 22 units each
    assert n == 154 and n <= 5 * 32
    assert morse(lib, "AG7EW", nw=1)[0] == 0
    assert morse(lib, "AG7EW!")[0] == 0
    assert morse(lib, "KD7/AB")[0] > 0


def test_the_sums_agree(lib):
    rnd = random.Random(7)
    for _ in range(200):
        b = bytes(rnd.randrange(256) for _ in range(28))
        assert lib.sum(b) == pigcfg.checksum(b) != 0


def test_an_unset_block_runs_the_defaults(lib):
    out = ctypes.create_string_buffer(28)
    assert lib.load(block(call="KD7ABC", up=442_100_000), out) == 0
    assert out.raw[8:13] == b"AG7EW" and struct.unpack_from("<IIH", out.raw, 16) == (440_850_000, 145_750_000, 1000)


def test_a_set_block_is_taken_and_a_damaged_one_isnt(lib):
    b = bytearray(pigcfg.write(block(), "kd7abc", 442_100_000, 146_880_000, 1035))
    out = ctypes.create_string_buffer(28)
    assert lib.load(bytes(b), out) == 1
    assert out.raw[8:15] == b"KD7ABC\0" and struct.unpack_from("<IIH", out.raw, 16) == (442_100_000, 146_880_000, 1035)
    set_ = ctypes.c_uint32()
    assert lib.down(bytes(b), ctypes.byref(set_)) == 146_880_000 and set_.value == 1
    b[20] ^= 1                             # the output frequency, one bit: the sum fails
    assert lib.load(bytes(b), out) == 0 and lib.down(bytes(b), ctypes.byref(set_)) == 145_750_000 and set_.value == 0


@pytest.mark.parametrize("kw", [dict(up=144_390_000), dict(down=10_000_000), dict(pl=50), dict(call="AGEW"),
                                dict(call="ab"), dict(call="KD7ABCDE")])
def test_values_the_radios_cant_use_are_refused_and_not_taken(lib, kw):
    a = dict(call="KD7ABC", up=442_100_000, down=146_880_000, pl=1035)
    a.update(kw)
    with pytest.raises(pigcfg.PigCfgError):
        pigcfg.write(block(), a["call"], a["up"], a["down"], a["pl"])
    # written anyway with a good sum (a hand-made block): the radios still take the defaults
    raw = bytearray(block(a["call"][:7], a["up"], a["down"], a["pl"]))
    struct.pack_into("<H", raw, 26, pigcfg.checksum(raw))
    out = ctypes.create_string_buffer(28)
    if "down" not in kw and len(a["call"]) <= 7:     # (an 8-letter call can't be in a block at all)
        assert lib.load(bytes(raw), out) == 0


def test_no_pl_is_allowed():
    v = pigcfg.read(pigcfg.write(block(), "KD7ABC", 442_100_000, 146_880_000, 0))
    assert v["set"] and v["pl_dhz"] == 0


def test_the_receiver_carries_one_block_and_the_plain_one_none():
    code = k6mod.build(ALRX)[0]
    v = pigcfg.read(code)
    assert (v["call"], v["up_hz"], v["down_hz"], v["pl_dhz"], v["set"]) == ("AG7EW", 440_850_000, 145_750_000, 1000, False)
    with pytest.raises(pigcfg.PigCfgError):
        pigcfg.find(k6mod.build(RX)[0])


def test_the_command_line_writes_and_reads(tmp_path, capsys):
    src, out = tmp_path / "m.bin", tmp_path / "o.bin"
    src.write_bytes(b"\xAA" * 12 + block() + b"\x55" * 8)
    assert pigcfg.main(["show", str(src)]) == 0
    assert "unset" in capsys.readouterr().out
    assert pigcfg.main(["set", str(src), str(out), "--call", "kd7abc", "--up", "442.100", "--down", "146.88",
                        "--pl", "103.5"]) == 0
    assert capsys.readouterr().out.strip() == "call=KD7ABC up=442100000 down=146880000 pl=103.5 set"
    assert out.read_bytes()[:12] == src.read_bytes()[:12] and out.read_bytes()[-8:] == b"\x55" * 8
    assert pigcfg.main(["set", str(src), str(out), "--call", "kd7abc", "--up", "146.52", "--down", "146.88",
                        "--pl", "0"]) == 1


@need_clang
@pytest.mark.parametrize("cfg,hz", [(None, 145_750_000), (("KD7ABC", 442_100_000, 146_880_000, 1035), 146_880_000)])
def test_the_alarm_receiver_tunes_to_the_owners_output(cfg, hz):
    from test_k6_i2s import run as run_k6
    from test_k6_pig16rx import tim6_stub
    import test_k6_micprobe as tm
    w, mmio = tm.af_world(carrier_after=0, tone_mv=60.0)
    tim, t6 = tim6_stub()
    amp, gpiob = tm.af_amp()
    code, entry = tm.build(ALRX, [("RUN_S", "0u")])
    if cfg:
        code = pigcfg.write(code, *cfg)
    code = (code, entry)
    tuned = []
    regs = {**tm.AF_REGS, 0x30: 0xBFF1, 0x43: 0x3028, 0x36: 0x0000}
    ret, said, regs, writes = run_k6(regs, src=ALRX, code=code, mmio=mmio + [t6], gpiob=gpiob, level=4, spare=12288,
                                     scratch_at=0x10000, keys=((0, 10 ** 12),), count=400_000_000,
                                     tune=lambda f, wide, us: tuned.append(f))
    assert said[0] == f"pig16 start hz={hz} n=160 sel=1 bw=12.5", said[:2]
    assert tuned and tuned[0] == hz
    assert ret == 0 and said[-1] == "pig16 end ok=0 tries=0"
