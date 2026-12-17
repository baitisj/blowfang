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

from modem import aprs, k6mod, pigafsk2, pigfsk  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "afsoft.c")
CORE = os.path.join(ROOT, "c", "k6", "mod", "afsoft_core.h")
MAXF = 120
HOST = r'''
#include "afsoft_core.h"
int afs_size(void) { return (int)sizeof(afs_t); }
void afs_init_w(void *s, unsigned fs, unsigned baud) { afs_init_baud((afs_t *)s, fs, baud); }
/* every frame: its last sample, length (a PIGAFSK2 packet: -30) and flips; its bytes in out
   (AFS_MAXF each) */
int afs_run(void *sv, const int *x, int n, int *ev, unsigned char *out, int maxev) {
  afs_t *s = (afs_t *)sv;
  int i, k = 0, j, r;
  for (i = 0; i < n; i++)
    if ((r = afs_push(s, x[i])) && k < maxev) {
      ev[3 * k] = i;
      ev[3 * k + 1] = r == 2 ? -PV_PAYLOAD : s->len;
      ev[3 * k + 2] = r == 2 ? 0 : s->fix;
      for (j = 0; j < (r == 2 ? PV_PAYLOAD : s->len); j++) out[k * AFS_MAXF + j] = r == 2 ? s->pay[j] : s->fr[j];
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
  o[4] = s->k2ok;
  o[5] = s->k2bad;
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


def receive(lib, x, fs, baud=1200):
    """-> ([(sample, frame bytes with FCS or a PIGAFSK2 payload, flips)], [ok, fixed, bad, flags,
    k2ok, k2bad])"""
    buf = ctypes.create_string_buffer(lib.afs_size())
    lib.afs_init_w(buf, int(round(fs)), baud)
    xi = np.ascontiguousarray(np.clip(np.round(x), -2047, 2047).astype(np.int32))
    ev = (ctypes.c_int * 300)()
    out = ctypes.create_string_buffer(MAXF * 100)
    k = lib.afs_run(buf, xi.ctypes.data_as(ctypes.POINTER(ctypes.c_int)), len(xi), ev, out, 100)
    counts = (ctypes.c_uint * 6)()
    lib.afs_counts(buf, counts)
    return [(ev[3 * i], bytes(out.raw[i * MAXF:i * MAXF + abs(ev[3 * i + 1])]), ev[3 * i + 2]) for i in range(k)], list(counts)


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
    assert len(code) <= 9000, len(code)


def test_the_serial_lines_fit_say():
    """say keeps 60 characters: the ok line at its longest fits, the frame line is cut at 60"""
    longest = len("afs ok t=%d n=%d fix=%d q=%d r=%d" % (2 ** 32 // 1000, MAXF, 2, 255, -174))
    assert longest <= 60
    src = open(SRC).read()
    assert int(re.search(r"char line\[(\d+)\]", src).group(1)) >= 64


def resample(x, fs):
    t = np.arange(int(len(x) * fs / aprs.FS)) / fs
    return np.interp(t, np.arange(len(x)) / aprs.FS, x)


def k2_heard(n, fs, baud=1200, twist_db=0.0, amp=600.0, invert=False):
    """n PIGAFSK2 packets (modem/pigafsk2.py) as the K6 hears them at fs, silence between"""
    pays = [pigfsk.payload_of(f"AG7EW PIG AFSK2 TEST {i:02d}") for i in range(n)]
    parts = [np.zeros(int(0.3 * aprs.FS))]
    for p in pays:
        bits = pigafsk2.line_bits(p, baud)
        parts += [aprs.afsk(bits ^ 1 if invert else bits, aprs.FS, twist_db, baud), np.zeros(int(0.3 * aprs.FS))]
    y = resample(np.concatenate(parts), fs)
    return y / np.max(np.abs(y)) * amp, pays


@pytest.mark.parametrize("baud", [1200, 300])
@pytest.mark.parametrize("fs", [6500.0, 7431.0, 8800.0])
def test_the_core_decodes_pigafsk2(lib, baud, fs):
    y, pays = k2_heard(2, fs, baud)
    got, counts = receive(lib, y, fs, baud)
    assert [f for _, f, _ in got] == pays
    assert counts[4:] == [2, 0]


def test_pigafsk2_does_not_mind_twist_or_the_tones_swapped(lib):
    for twist, inv in ((-9.0, False), (9.0, True)):
        y, pays = k2_heard(2, 7431.0, twist_db=twist, invert=inv)
        got, _ = receive(lib, y, 7431.0)
        assert [f for _, f, _ in got] == pays, (twist, inv)


def test_pigafsk2_decodes_where_ax25_cannot(lib):
    """the same noise on both: the code carries PIGAFSK2 packets where AX.25 frames, one wrong
    bit each from loss, mostly die (white noise, 1200 baud)"""
    fs = 7431.0
    rng = np.random.default_rng(11)
    k2 = ax = 0
    frs = frames(4)
    for seed in range(4):
        y, pays = k2_heard(4, fs, amp=300.0)
        got, _ = receive(lib, y + rng.standard_normal(len(y)) * 190.0, fs)
        k2 += sum(1 for _, f, _ in got if f in pays)
        y = heard(frs, fs, amp=300.0)
        got, _ = receive(lib, y + rng.standard_normal(len(y)) * 190.0, fs)
        ax += sum(1 for _, f, _ in got if f in [bytes(fr) for fr in frs])
    assert k2 >= 14 and ax <= 4, (k2, ax)


def test_pigafsk2_finds_nothing_in_noise(lib):
    rng = np.random.default_rng(12)
    for baud in (1200, 300):
        got, counts = receive(lib, rng.standard_normal(8000 * 60) * 300, 8000, baud)
        assert got == [], baud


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
    assert ret == 0 and said[-1] == "afs end ok=0 fixed=0 bad=0 flags=0 k2ok=0 k2bad=0", said[-3:]
    assert regs[0x47] == tm.AF_REGS.get(0x47, regs[0x47])


@need_clang
def test_the_module_says_no_room():
    w, mmio = tm.af_world()
    amp, gpiob = tm.af_amp()
    ret, said, regs, writes = run_k6({**tm.AF_REGS}, src=SRC, code=tm.build(SRC, []), mmio=mmio, gpiob=gpiob,
                                     level=4, spare=1024, count=50_000_000)
    assert ret == -8 and said == []


CHILD = r'''
import ctypes, subprocess, sys, numpy as np
sys.path.insert(0, sys.argv[1])
import test_k6_afsoft as T
subprocess.run([sys.argv[2], "-O2", "-ftrivial-auto-var-init=pattern", "-shared", "-fPIC", "-I",
                T.os.path.dirname(T.CORE), sys.argv[3], "-o", sys.argv[4]], check=True)
lib = ctypes.CDLL(sys.argv[4])
fs = 7431.0
frs = T.frames(4)
for seed in range(4):
    rng = np.random.default_rng(seed)
    y = T.heard(frs, fs, amp=300.0)
    T.receive(lib, y + rng.standard_normal(len(y)) * 115.0, fs)
print("ok")
'''


def test_the_flips_read_no_slot_before_they_fill_it(tmp_path):
    """the 8 weakest bits' list (afs_close): its last slot was read on the very call that first
    filled the list, before it was written. On the K6 that slot held a PIGAFSK2 decode's leftovers,
    the read went past the end of RAM, and the radio froze (2026-12-17, afsw2b and afsw2c). Here
    every local starts as 0xFE bytes (-ftrivial-auto-var-init=pattern): such a read crashes"""
    cc = shutil.which("gcc") or shutil.which("clang") or shutil.which("cc")
    if not cc:
        pytest.skip("no host C compiler")
    probe = subprocess.run([cc, "-ftrivial-auto-var-init=pattern", "-x", "c", "-c", "-", "-o", os.devnull],
                           input=b"int x;\n", capture_output=True)
    if probe.returncode:
        pytest.skip("the compiler has no -ftrivial-auto-var-init")
    (tmp_path / "host.c").write_text(HOST)
    r = subprocess.run([sys.executable, "-c", CHILD, os.path.dirname(os.path.abspath(__file__)), cc,
                        str(tmp_path / "host.c"), str(tmp_path / "pattern.so")], capture_output=True, text=True,
                       timeout=600)
    assert r.returncode == 0 and r.stdout.strip() == "ok", (r.returncode, r.stdout[-500:], r.stderr[-2000:])
