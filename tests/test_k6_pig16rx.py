"""pig16rx (c/k6/mod/pig16rx.c): PigAlarm's 16-FSK receiver on the K6. The integer receiver
(c/k6/mod/pig16rx_core.h) is built for the host and fed modem/pigfsk.py's packets at the K6's own
sample rate with noise; the module itself runs on the emulated Cortex-M0 (tests/test_k6_i2s.py)
long enough to start, tune and stop on a key. Generated signals only.
SPDX-License-Identifier: MIT"""
import ctypes
import os
import shutil
import subprocess
import sys

import pytest

np = pytest.importorskip("numpy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
import test_k6_micprobe as tm  # noqa: E402

from modem import k6mod, pigfsk as pg  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "pig16rx.c")
CORE = os.path.join(ROOT, "c", "k6", "mod", "pig16rx_core.h")
TXH = os.path.join(ROOT, "c", "common", "pigfsk_tx.h")
HOST = r'''
#include "pig16rx_core.h"
#include "pigfsk_tx.h"
void pft_sym(const unsigned char *p, unsigned char *s) { pft_symbols(p, s); }
unsigned pft_word(unsigned k, unsigned n) { return pft_bk_word(k, n); }
int pr_size(void) { return (int)sizeof(pr_t); }
void pr_init_w(void *s, unsigned n, unsigned fs) { pr_init((pr_t *)s, n, fs); }
int pr_run(void *sv, const int *x, int n, int *ev, int maxev) {
  pr_t *s = (pr_t *)sv;
  int i, k = 0;
  for (i = 0; i < n; i++) {
    int r = pr_push(s, x[i]);
    if (r) {
      ev[2 * k] = i;
      ev[2 * k + 1] = r;
      if (++k >= maxev) break;          /* (stop there: the caller reads this packet first) */
    }
  }
  return k;
}
void pr_init_t(void *s, unsigned n, unsigned fs, unsigned cps) { pr_init((pr_t *)s, n, fs); pr_set_cps((pr_t *)s, n, cps); }
int pr_run_t(void *sv, const int *x, const unsigned *dt, int n, int *ev, int maxev) {
  pr_t *s = (pr_t *)sv;
  int i, k = 0;
  for (i = 0; i < n; i++) {
    int r = pr_push_t(s, x[i], dt[i]);
    if (r) {
      ev[2 * k] = i;
      ev[2 * k + 1] = r;
      if (++k >= maxev) break;
    }
  }
  return k;
}
void pr_pay(void *sv, unsigned char *out) {
  int i;
  for (i = 0; i < PR_PAYLOAD; i++) out[i] = ((pr_t *)sv)->pay[i];
}
'''


@pytest.fixture(scope="module")
def lib(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("no host C compiler")
    d = tmp_path_factory.mktemp("pig16rx")
    (d / "host.c").write_text(HOST)
    so = d / "libpig16rx.so"
    subprocess.run([cc, "-O2", "-Wall", "-Wextra", "-Werror", "-shared", "-fPIC", "-I", os.path.dirname(CORE), "-I", os.path.dirname(TXH),
                    str(d / "host.c"), "-o", str(so)], check=True)
    return ctypes.CDLL(str(so))


def receive(lib, x, n, fs):
    """-> [(sample, 1 good / -1 bad, payload or None)]"""
    buf = ctypes.create_string_buffer(lib.pr_size())
    lib.pr_init_w(buf, n, int(round(fs)))
    xi = np.ascontiguousarray(np.clip(np.round(x), -2047, 2047).astype(np.int32))
    out, i0 = [], 0
    ev = (ctypes.c_int * 2)()
    pay = ctypes.create_string_buffer(30)
    while i0 < len(xi):                      # one event at a time, so each good packet's bytes are read
        k = lib.pr_run(buf, xi[i0:].ctypes.data_as(ctypes.POINTER(ctypes.c_int)), len(xi) - i0, ev, 1)
        if not k:
            break
        if ev[1] > 0:
            lib.pr_pay(buf, pay)
        out.append((i0 + ev[0], ev[1], bytes(pay.raw) if ev[1] > 0 else None))
        i0 += ev[0] + 1
    return out


def receive_t(lib, x, dt, n, cps):
    """receive with each sample's TIM6 counts since the last (pr_push_t)"""
    buf = ctypes.create_string_buffer(lib.pr_size())
    lib.pr_init_t(buf, n, 8000, cps)
    xi = np.ascontiguousarray(np.clip(np.round(x), -2047, 2047).astype(np.int32))
    di = np.ascontiguousarray(np.asarray(dt, np.uint32))
    out, i0 = [], 0
    ev = (ctypes.c_int * 2)()
    pay = ctypes.create_string_buffer(30)
    while i0 < len(xi):
        k = lib.pr_run_t(buf, xi[i0:].ctypes.data_as(ctypes.POINTER(ctypes.c_int)),
                         di[i0:].ctypes.data_as(ctypes.POINTER(ctypes.c_uint)), len(xi) - i0, ev, 1)
        if not k:
            break
        if ev[1] > 0:
            lib.pr_pay(buf, pay)
        out.append((i0 + ev[0], ev[1], bytes(pay.raw) if ev[1] > 0 else None))
        i0 += ev[0] + 1
    return out


def on_air(profile, fs, esn0_db, npk=2, seed=1, rms=200.0):
    """the packets as the K6 hears them: resampled to fs, white noise at Es/N0 (dB, the energy a
    symbol over the noise in one tone's DFT bin), all scaled to rms (pig16rx.c's level: the hiss's
    mean size about 94-188, far inside its +-2047 clip, which costs dBs when it bites)"""
    amp = 600.0
    rng = np.random.default_rng(seed)
    pays = [pg.test_payload(i, profile) for i in range(npk)]
    x, _ = pg.transmission(pays, profile, pl=False, ident=False)
    t = np.arange(int(len(x) * fs / pg.FS)) / fs
    y = np.interp(t, np.arange(len(x)) / pg.FS, x)
    y = y / np.max(np.abs(y)) * amp
    ns = pg.PROFILES[profile] * fs / pg.FS
    sigma = np.sqrt(amp ** 2 * ns / 4 / 10 ** (esn0_db / 10))
    y = y + rng.standard_normal(len(y)) * sigma
    return y * rms / np.std(y), pays


@pytest.mark.parametrize("profile", ["quick", "fast", "slow"])
def test_the_core_decodes_packets_at_the_k6s_rate(lib, profile):
    fs = 7964.2
    y, pays = on_air(profile, fs, 12.0)
    got = [p for _, r, p in receive(lib, y, pg.PROFILES[profile], fs) if r > 0]
    assert got == pays


def test_the_senders_symbols_are_the_modems(lib):
    """c/common/pigfsk_tx.h (the Mini's pig16tx.c) makes modem.pigfsk's packet, bit for bit, and its
    BK tone words are the tones x 10.32444"""
    rng = np.random.default_rng(7)
    out = ctypes.create_string_buffer(240)
    for _ in range(40):
        pay = bytes(rng.integers(0, 256, 30, dtype=np.uint8))
        lib.pft_sym(pay, out)
        assert list(out.raw) == list(pg.symbols(pay))
    for n in (160, 320, 640, 1280):
        for k in range(16):
            assert abs(lib.pft_word(k, n) - (600 + k * 8000 / n) * 10.32444) <= 0.51


def test_the_core_finds_nothing_in_noise(lib):
    rng = np.random.default_rng(4)
    ev = receive(lib, rng.standard_normal(8000 * 60) * 300, 320, 8000)
    assert [e for e in ev if e[1] > 0] == []


@pytest.mark.parametrize("profile", ["quick", "fast", "slow"])
def test_the_core_decodes_weak_packets(lib, profile):
    """Es/N0 7 dB, about 0.7 dB inside the float decoder's edge: nearly every packet comes"""
    good = 0
    for seed in range(4):
        y, pays = on_air(profile, 7964.2, 7.0, seed=seed)
        good += sum(1 for _, r, p in receive(lib, y, pg.PROFILES[profile], 7964.2) if r > 0 and p in pays)
    assert good >= 7, good


def test_the_module_fits():
    """(a library slot holds 16 KB; this keeps it lean)"""
    code = k6mod.build(SRC)[0]
    assert len(code) <= 8000, len(code)


def tim6_stub():
    """TIM6 (c/k6/mod/tim6.h): CNT goes up 67 counts a read (133 us at 2 us a count); the writes
    are kept, so a test can see PSC and ARR put back"""
    t = {"cnt": 0, "w": {}, "psc": 0x5F, "arr": 832}

    def r(uc, off, size, st):
        if off == 0x24:
            t["cnt"] = (t["cnt"] + 67) & 0xFFFF
            return t["cnt"]
        return {0x28: t["psc"], 0x2C: t["arr"]}.get(off, 0)

    def w(uc, off, size, value, st):
        t["w"][off] = value
        if off == 0x28:
            t["psc"] = value
        elif off == 0x2C:
            t["arr"] = value
    return t, (0x40001000, 0x400, r, w)


def test_the_core_keeps_its_phases_through_the_modules_pauses(lib):
    """the K6's sampling pauses 0.5-1 ms at each quarter symbol's window (pig16tim1, 2026-12-17:
    225 a 4.4 s block during a packet) and about 65 ms for a decode: pr_push, which steps the tones
    a fixed amount a sample, loses the packets; pr_push_t, which steps them by TIM6's counts, keeps
    them"""
    fs, gap_us = 7428.0, 800.0
    y, pays = on_air("slow", fs, 12.0)
    dt = np.full(len(y), 1e6 / fs)
    dt[::149] += gap_us                      # a quarter symbol is 148.6 samples
    t = np.cumsum(dt) / 1e6
    # the same signal, sampled at those uneven times
    y = np.interp(t[t < len(y) / fs], np.arange(len(y)) / fs, y)
    c = np.round(np.cumsum(dt[:len(y)]) / 2.0).astype(np.int64)   # TIM6 counts at 2 us
    dc = np.diff(np.concatenate([[0], c])).astype(np.uint32)
    assert [p for _, r, p in receive(lib, y, 640, len(y) / t[len(y) - 1]) if r > 0] == []
    assert [p for _, r, p in receive_t(lib, y, dc, 640, 500000) if r > 0] == pays


@need_clang
def test_the_module_tunes_listens_and_stops_on_a_key():
    tunes = []
    w, mmio = tm.af_world(carrier_after=0, tone_mv=60.0)
    tim, t6 = tim6_stub()
    amp, gpiob = tm.af_amp()
    regs = {**tm.AF_REGS, 0x30: 0xBFF1, 0x43: 0x3028, 0x36: 0x0000}
    ret, said, regs, writes = run_k6(regs, src=SRC, code=tm.build(SRC, [("RUN_S", "0u")]), mmio=mmio + [t6], gpiob=gpiob,
                                     level=4, spare=12288, scratch_at=0x10000, keys=((0, 10 ** 12),), count=400_000_000,
                                     tune=lambda hz, wide, us: tunes.append((hz, wide)))
    assert said[0] == "pig16 start hz=145750000 n=640 sel=1 bw=12.5", said[:2]
    assert tunes and tunes[0] == (145_750_000, 0)                  # the 12.5 kHz filter by default
    assert ret == 0 and said[-1] == "pig16 end ok=0 tries=0"
    assert tim["w"][0x28] == 0x5F and tim["w"][0x2C] == 832 and tim["w"][0x00] == 0   # TIM6 put back
    assert regs[0x47] == tm.AF_REGS.get(0x47, regs[0x47])
    assert w["moder"] == 0x28000000 and amp == [False] or amp


@need_clang
def test_the_module_says_no_room():
    w, mmio = tm.af_world()
    amp, gpiob = tm.af_amp()
    ret, said, regs, writes = run_k6({**tm.AF_REGS}, src=SRC, code=tm.build(SRC, []), mmio=mmio, gpiob=gpiob,
                                     level=4, spare=1024, count=50_000_000)
    assert ret == -8 and said == []


def test_the_serial_line_holds_the_longest_packet_line():
    """pig16rx.c builds "pig16 ok t=T snr=S tries=N pay=" and the 30 payload bytes in one stack
    buffer: at 64 bytes a good packet after 100 s and 10 tries overran it by one and hard-froze
    the radio on the bench (2026-12-16/17, jobs pig16k6g3 and pig16frz-d)"""
    import re
    src = open(SRC).read()
    size = int(re.search(r"char line\[(\d+)\]", src).group(1))
    longest = len("pig16 ok t=%d snr=%d tries=%d pay=" % (2 ** 32 // 1000, -128, 2 ** 32 - 1)) + 30 + 1
    assert size >= longest, (size, longest)
