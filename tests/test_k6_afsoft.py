"""afsoft (c/k6/mod/afsoft.c): Bell 202 AFSK decoded in software from the K6's PA11 audio. The
integer core (c/k6/mod/afsoft_core.h) is built for the host and fed modem/aprs.py's packets at the
K6's own sample rates, with twist, a carrier offset's DC step and white noise; the module itself
runs on the emulated Cortex-M0 (tests/test_k6_i2s.py) long enough to start, tune and stop on a
key. Generated signals only.
SPDX-License-Identifier: MIT"""
import ctypes
import os
import re
import shutil
import subprocess
import sys

import pytest

np = pytest.importorskip("numpy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
import test_k6_micprobe as tm  # noqa: E402

from modem import aprs, k6mod  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "afsoft.c")
CORE = os.path.join(ROOT, "c", "k6", "mod", "afsoft_core.h")
MAXF = 120
HOST = r'''
#include "afsoft_core.h"
int afs_size(void) { return (int)sizeof(afs_t); }
void afs_init_w(void *s, unsigned fs) { afs_init((afs_t *)s, fs); }
/* every frame: its last sample, length and flips; its bytes in out (AFS_MAXF each) */
int afs_run(void *sv, const int *x, int n, int *ev, unsigned char *out, int maxev) {
  afs_t *s = (afs_t *)sv;
  int i, k = 0, j;
  for (i = 0; i < n; i++)
    if (afs_push(s, x[i]) && k < maxev) {
      ev[3 * k] = i;
      ev[3 * k + 1] = s->len;
      ev[3 * k + 2] = s->fix;
      for (j = 0; j < s->len; j++) out[k * AFS_MAXF + j] = s->fr[j];
      k++;
    }
  return k;
}
void afs_counts(void *sv, unsigned *o) {
  afs_t *s = (afs_t *)sv;
  o[0] = s->ok;
  o[1] = s->fixed;
  o[2] = s->bad;
  o[3] = s->flags;
}
'''


@pytest.fixture(scope="module")
def lib(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("no host C compiler")
    d = tmp_path_factory.mktemp("afsoft")
    (d / "host.c").write_text(HOST)
    so = d / "libafsoft.so"
    subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-I", os.path.dirname(CORE),
                    str(d / "host.c"), "-o", str(so)], check=True)
    return ctypes.CDLL(str(so))


def receive(lib, x, fs):
    """-> ([(sample, frame bytes with FCS, flips)], [ok, fixed, bad, flags])"""
    buf = ctypes.create_string_buffer(lib.afs_size())
    lib.afs_init_w(buf, int(round(fs)))
    xi = np.ascontiguousarray(np.clip(np.round(x), -2047, 2047).astype(np.int32))
    ev = (ctypes.c_int * 300)()
    out = ctypes.create_string_buffer(MAXF * 100)
    k = lib.afs_run(buf, xi.ctypes.data_as(ctypes.POINTER(ctypes.c_int)), len(xi), ev, out, 100)
    counts = (ctypes.c_uint * 4)()
    lib.afs_counts(buf, counts)
    return [(ev[3 * i], bytes(out.raw[i * MAXF:i * MAXF + ev[3 * i + 1]]), ev[3 * i + 2]) for i in range(k)], list(counts)


def frames(n):
    """n PIG beats, each with its FCS (aprs.frame adds it)"""
    return [aprs.frame("AG7EW", "PIG-1", f"PIG BEAT TEMP=1.{i:02d} U=F B=NA") for i in range(n)]


def heard(frs, fs, twist_db=0.0, amp=600.0, gap_s=0.3):
    """the frames as the K6 hears them at fs: each its own packet (40 flags first), silence
    between, resampled from 48 kHz by interpolation (fs need not divide it)"""
    parts = [np.zeros(int(gap_s * aprs.FS))]
    for fr in frs:
        x, _ = aprs.packet_audio([fr], fs=aprs.FS, twist_db=twist_db)
        parts += [x, np.zeros(int(gap_s * aprs.FS))]
    x = np.concatenate(parts)
    t = np.arange(int(len(x) * fs / aprs.FS)) / fs
    y = np.interp(t, np.arange(len(x)) / aprs.FS, x)
    return y / np.max(np.abs(y)) * amp


@pytest.mark.parametrize("fs", [6500.0, 7431.0, 7964.2, 8800.0])
def test_the_core_decodes_frames_at_the_k6s_rates(lib, fs):
    frs = frames(3)
    got, counts = receive(lib, heard(frs, fs), fs)
    assert [f for _, f, _ in got] == [bytes(fr) for fr in frs]
    assert counts[:2] == [3, 0]


@pytest.mark.parametrize("twist_db", [-9.0, 9.0])
def test_the_core_does_not_mind_twist(lib, twist_db):
    """de-emphasis and senders tilt the tones by several dB: each tone is scaled to its own range"""
    frs = frames(2)
    got, _ = receive(lib, heard(frs, 7431.0, twist_db=twist_db), 7431.0)
    assert [f for _, f, _ in got] == [bytes(fr) for fr in frs]


def test_the_core_does_not_mind_a_carrier_offset(lib):
    """a carrier 1 kHz off is a DC step in the discriminator's audio (the chip's slicer goes deaf
    past about 300 Hz); after the coupling capacitor's high-pass it is a slow drift"""
    fs = 7431.0
    frs = frames(2)
    y = heard(frs, fs)
    step = np.zeros(len(y))
    step[len(y) // 3:] = 400.0
    a = np.exp(-1.0 / (0.05 * fs))         # a 50 ms high-pass, as the 1 uF capacitor and the mean
    hp = np.empty(len(y))
    lo = 0.0
    for i, v in enumerate(step):
        lo = a * lo + (1 - a) * v
        hp[i] = v - lo
    got, _ = receive(lib, y + hp, fs)
    assert [f for _, f, _ in got] == [bytes(fr) for fr in frs]


def test_the_core_decodes_frames_in_noise_and_flips_weak_bits(lib):
    """white noise near the edge: most frames come, some of them only after flipping their weakest
    line bits, and none comes wrong (the FCS)"""
    fs = 7431.0
    frs = frames(4)
    want = {bytes(fr) for fr in frs}
    good = fixed = 0
    for seed in range(6):
        rng = np.random.default_rng(seed)
        y = heard(frs, fs, amp=300.0)
        got, _ = receive(lib, y + rng.standard_normal(len(y)) * 115.0, fs)
        assert all(f in want for _, f, _ in got)
        good += len(got)
        fixed += sum(1 for _, _, k in got if k)
    assert good >= 18, good
    assert fixed >= 2, fixed


def test_the_core_lets_no_frame_through_that_cannot_be_ax25(lib):
    """noise between two chance flags passes a 16-bit FCS 1 time in 65,536 (the flips try 37 a
    frame): what passes must also look like AX.25 (afsw1 on the bench, 12-17, said one such)"""
    rng = np.random.default_rng(5)
    body = bytes(rng.integers(0, 256, 30, dtype=np.uint8))
    c = aprs.crc16(body)
    junk = body + bytes([c & 0xFF, c >> 8])
    frs = [junk, bytes(frames(1)[0])]
    got, counts = receive(lib, heard(frs, 7431.0), 7431.0)
    assert [f for _, f, _ in got] == [frs[1]]
    assert counts[2] >= 1


def test_the_core_finds_nothing_in_noise(lib):
    rng = np.random.default_rng(4)
    got, counts = receive(lib, rng.standard_normal(8000 * 60) * 300, 8000)
    assert got == []


def test_the_module_fits():
    code = k6mod.build(SRC)[0]
    assert len(code) <= 7000, len(code)


def test_the_serial_lines_fit_say():
    """say keeps 60 characters: the ok line at its longest fits, the frame line is cut at 60"""
    longest = len("afs ok t=%d n=%d fix=%d q=%d r=%d" % (2 ** 32 // 1000, MAXF, 2, 255, -174))
    assert longest <= 60
    src = open(SRC).read()
    assert int(re.search(r"char line\[(\d+)\]", src).group(1)) >= 64


@need_clang
def test_the_module_tunes_listens_and_stops_on_a_key():
    tunes = []
    w, mmio = tm.af_world(carrier_after=0, tone_mv=60.0)
    amp, gpiob = tm.af_amp()
    regs = {**tm.AF_REGS, 0x30: 0xBFF1, 0x43: 0x3028, 0x36: 0x0000}
    ret, said, regs, writes = run_k6(regs, src=SRC, code=tm.build(SRC, [("RUN_S", "0u")]), mmio=mmio, gpiob=gpiob,
                                     level=4, spare=12288, scratch_at=0x10000, keys=((0, 10 ** 12),), count=400_000_000,
                                     tune=lambda hz, wide, us: tunes.append((hz, wide)))
    assert said[0] == "afs start hz=145750000", said[:2]
    assert tunes and tunes[0] == (145_750_000, 1)
    assert ret == 0 and said[-1] == "afs end ok=0 fixed=0 bad=0 flags=0", said[-3:]
    assert regs[0x47] == tm.AF_REGS.get(0x47, regs[0x47])


@need_clang
def test_the_module_says_no_room():
    w, mmio = tm.af_world()
    amp, gpiob = tm.af_amp()
    ret, said, regs, writes = run_k6({**tm.AF_REGS}, src=SRC, code=tm.build(SRC, []), mmio=mmio, gpiob=gpiob,
                                     level=4, spare=1024, count=50_000_000)
    assert ret == -8 and said == []
