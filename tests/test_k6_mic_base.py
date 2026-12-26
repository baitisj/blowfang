"""The K6 base's mic input backend (c/k6/mic_k6.c on c/common/mic.c; docs/mic.md, Jeff 2026-12-23:
"Go ahead and add the mic input in the base firmware image") on an emulated Cortex-M0.

The image links c/k6/mic_k6.c and points TIM15's vector at mic_k6_isr while keyed. Here the same
source runs inside a test module (MIC_K6_NO_IMAGE: its state in the module's scratch, the M0's
missing divide supplied) that stands in for the image: it keys up with the PA off, sets the chip's
GP0 route as the image's adapter does (REG_34 = 12, REG_33 bit 8 clear, REG_30's mic bit), opens
the backend, and takes the interrupt itself by waiting on TIM15's compare flag. The world is
tests/test_k6_micgp0.py's (the comparator gating TIM3 with a modelled first-order stream, 1 kHz
in the room), with TIM15's compare 1 added: its flag sets once the counter passes CCR1.
SPDX-License-Identifier: MIT"""
import os
import sys

import pytest

np = pytest.importorskip("numpy")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import ROOT, need_clang  # noqa: E402
from test_k6_i2s import run as run_k6  # noqa: E402
from test_k6_micgp0 import TONE_A, TONE_HZ, gate_world, ideal_sinad  # noqa: E402
from test_k6_micprobe import build  # noqa: E402

sys.path.insert(0, os.path.join(ROOT, "tools"))
import k6_micprobe as mp  # noqa: E402

FS = 24000
N = 1024                       # samples kept
RING = 64

SRC = r'''
#define K6_MODULE_LEVEL 16
#include "k6_mod.h"
#define MIC_K6_NO_IMAGE
/* the image links compiler_builtins' divides; a module brings its own */
unsigned __aeabi_uidiv(unsigned n, unsigned d) {
  unsigned q = 0, bit = 1;
  if (!d) return 0;
  while (!(d & 0x80000000u) && d < n) { d <<= 1; bit <<= 1; }
  while (bit) { if (n >= d) { n -= d; q |= bit; } d >>= 1; bit >>= 1; }
  return q;
}
int __aeabi_idiv(int n, int d) {
  unsigned q = __aeabi_uidiv(n < 0 ? -(unsigned)n : (unsigned)n, d < 0 ? -(unsigned)d : (unsigned)d);
  return (n < 0) != (d < 0) ? -(int)q : (int)q;
}
#include "../common/mic.c"
#include "mic_k6.c"

static char *hex4(char *p, unsigned v) {
  int i;
  for (i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[(v >> i) & 15];
  return p;
}

int k6_main(const k6_api_t *api) {
  uint32_t bytes, got = 0, i, lost;
  uint8_t *sc = api->scratch(&bytes);
  mk_t *k = (mk_t *)sc;
  int16_t *ring = (int16_t *)(sc + ((sizeof(mk_t) + 7) & ~7u));
  int16_t *out = ring + RING;
  uint16_t r30, r33, r34;
  int ret;
  char line[64], *p;
  for (i = 0; i < sizeof(mk_t); i++) sc[i] = 0;
  if (api->tx_on(5000) != 0) return -3;
  api->tx_pa(0);
  r30 = api->fd_read(0x30), r33 = api->fd_read(0x33), r34 = api->fd_read(0x34);
  api->fd_write(0x34, (uint16_t)((r34 & 0xFFF0) | 12));
  api->fd_write(0x33, (uint16_t)(r33 & ~0x0100));
  api->fd_write(0x30, (uint16_t)(r30 | 4));
  api->delay_us(20000);
#ifdef USE_16K
  ret = mk_open_16k(k, ring, RING);
  if (ret == 0) {
    if (mk_open_16k(k, ring, RING) != -2) ret = -20;  /* open twice */
#else
  ret = mk_open(k, ring, RING);
  if (ret == 0) {
    if (mk_open(k, ring, RING) != -2) ret = -20;      /* open twice */
#endif
    while (got < NKEEP) {
      while (!(GG_R(GG_TIM15 + 0x10u) & 2u)) {}       /* the interrupt */
      mk_isr(k);
      got += mk_read(k, out + got, NKEEP - got);
    }
  }
  lost = mk_close(k);
  api->fd_write(0x30, r30);
  api->fd_write(0x33, r33);
  api->fd_write(0x34, r34);
  api->tx_off();
  for (i = 0; i < got; i += 12) {
    uint32_t j;
    p = line;
    *p++ = 'm', *p++ = 'b', *p++ = ' ';
    for (j = i; j < i + 12 && j < got; j++) p = hex4(p, (uint16_t)out[j]);
    *p = 0;
    api->say(line);
  }
  p = line;
  *p++ = 'm', *p++ = 'b', *p++ = ' ', *p++ = 'n', *p++ = '=';
  p = hex4(p, got);
  *p++ = ' ', *p++ = 'l', *p++ = '=';
  p = hex4(p, lost);
  *p++ = ' ', *p++ = 'f', *p++ = '=';
  p = hex4(p, k->m.fills);
  *p = 0;
  api->say(line);
  return ret;
}
'''


def mic_world(tim3_busy=False):
    w, regs, mmio, gpiob, tune, gp0 = gate_world(tim3_busy=tim3_busy)
    w["sound_at"] = 0                                  # the room sounds from the start
    g = w["gate"]
    g["clr"] = 0
    i = next(k for k, m in enumerate(mmio) if m[0] == 0x40014000)
    _, size, t15_r, t15_w = mmio[i]

    def cnt(uc, st):
        return t15_r(uc, 0x24, 4, st)

    def r(uc, off, size, st):
        if off == 0x10:                                # SR: CC1IF once CNT passed CCR1 since the clear
            if not g["t15"].get(0x00, 0) & 1:
                return 0
            c, ccr, last = cnt(uc, st), g["t15"].get(0x34, 0), g["clr"]
            return 2 if (ccr - last) & 0xFFFF <= (c - last) & 0xFFFF else 0
        return t15_r(uc, off, size, st)

    def wr(uc, off, size, value, st):
        if off == 0x10:
            g["clr"] = cnt(uc, st)
            g.setdefault("isr", 0)
            g["isr"] += 1
        if off == 0x0C:
            g.setdefault("dier", []).append(value)
        t15_w(uc, off, size, value, st)
    mmio[i] = (0x40014000, size, r, wr)
    return w, regs, mmio, gpiob, tune, gp0


def go(n=N, use_16k=False, **kw):
    w, regs, mmio, gpiob, tune, gp0 = mic_world(**kw)
    lcd, tx = {}, {}
    ret, said, regs, writes = run_k6(regs, src=SRC, code=build_src(n, use_16k=use_16k), mmio=mmio, gpiob=gpiob,
                                     tune=tune, model=gp0, level=16, spare=8192, lcd=lcd, tx=tx, count=2_000_000_000)
    return w, ret, said, regs, tx


def build_src(n, use_16k=False):
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "mb.c")
        with open(p, "w") as f:
            hdr = f"#define NKEEP {n}u\n#define RING {RING}u\n"
            if use_16k:
                hdr += "#define USE_16K 1\n"
            f.write(hdr + SRC)
        return build(p)


def samples(said):
    x = []
    for s in said:
        if s.startswith("mb ") and "=" not in s:
            h = s[3:]
            x += [int(h[i:i + 4], 16) for i in range(0, len(h), 4)]
    return np.array([v - 65536 if v >= 32768 else v for v in x], float)


@need_clang
def test_the_backend_samples_the_stream_at_8khz_and_puts_everything_back():
    w, ret, said, regs, tx = go()
    g = w["gate"]
    assert ret == 0, said[-3:]
    tail = said[-1].split()
    assert tail[1] == f"n={N:04x}" and tail[2] == "l=0000", said[-1]
    x = samples(said)
    assert len(x) == N
    # the level: the stream's offset (density 0.51 -> 0.02 of full scale) and the tone at 2 x 5 %
    assert abs(x[64:].mean() / FS - 0.02) < 0.004, x[64:].mean() / FS
    f0, amp, sinad = mp.peak_tone(x[64:] / FS, 8000.0)
    assert abs(f0 - TONE_HZ) < 10 and abs(amp - 2 * TONE_A) < 0.1 * 2 * TONE_A, (f0, amp)
    assert sinad > ideal_sinad(N - 64) - 4, (sinad, ideal_sinad(N - 64))
    # one interrupt a sample, the compare interrupt on while open, off at the close
    assert g["isr"] >= N and g["dier"][0] == 2 and g["dier"][-1] == 0
    # the parts as found: comparator off, timers reset and unclocked, PB1's mode and pull back
    assert g["comp"] == {0: 0, 4: 0, 8: 0} and g["rcc"][0x18] == 0 and g["rcc"][0x1C] == 0
    assert (0x10, 2) in g["resets"] and (0x0C, 1 << 16) in g["resets"]
    assert g["moder"] == 0 and g["pupdr"] == 0 and ("moder", 0x0000000C) in g["pb"]
    assert [regs[r] for r in (0x30, 0x33, 0x34)] == [0xBFF1, 0x9100, 0x0007]


@need_clang
def test_the_backend_samples_at_16khz_with_dc_removed_and_puts_everything_back():
    n16 = 2048
    w, ret, said, regs, tx = go(n=n16, use_16k=True)
    g = w["gate"]
    assert ret == 0, said[-3:]
    tail = said[-1].split()
    assert tail[1] == f"n={n16:04x}" and tail[2] == "l=0000", said[-1]
    x = samples(said)
    assert len(x) == n16
    # running 1-pole DC blocker (alpha=1/512, tau~32 ms) knocks the +0.02 stream offset down to ~0
    assert abs(x[1536:].mean() / FS) < 0.004, x[1536:].mean() / FS
    f0, amp, sinad = mp.peak_tone(x[512:] / FS, 16000.0)
    assert abs(f0 - TONE_HZ) < 15 and abs(amp - 2 * TONE_A) < 0.12 * 2 * TONE_A, (f0, amp)
    assert sinad > 20, sinad
    assert g["isr"] >= n16 and g["dier"][0] == 2 and g["dier"][-1] == 0
    assert g["comp"] == {0: 0, 4: 0, 8: 0} and g["rcc"][0x18] == 0 and g["rcc"][0x1C] == 0
    assert [regs[r] for r in (0x30, 0x33, 0x34)] == [0xBFF1, 0x9100, 0x0007]


@need_clang
def test_a_module_holding_tim3_keeps_it():
    w, ret, said, regs, tx = go(n=16, tim3_busy=True)
    assert ret == -2, said[-2:]
    g = w["gate"]
    assert g["comp"] == {0: 0, 4: 0, 8: 0} and g["rcc"][0x1C] == 2 and "dier" not in g


# ---- level 20 from a module: the API as the image offers it (tests/test_k6_i2s.py's model) ----

API_SRC = r'''
#define K6_MODULE_LEVEL 20
#include "k6_mod.h"
#ifndef PA
#define PA 1
#endif
int k6_main(const k6_api_t *api) {
  uint32_t bytes;
  int16_t *ring = (int16_t *)api->scratch(&bytes), *out = ring + 256;
  int got = 0, r, w30, lost;
  int32_t sum = 0;
  if (api->tx_on(5000) != 0) return -100;
  api->tx_pa(PA);
  w30 = api->fd_write(0x30, (uint16_t)(api->fd_read(0x30) | 4)); /* the mic bit, as the PA is */
  r = api->mic(KM_MIC_OPEN, ring, 256);
  if (r == KM_MIC_GP0) {
    if (api->mic(KM_MIC_OPEN, ring, 256) != -1) return -101;
    while (got < 800) {
      int n = api->mic(KM_MIC_READ, out, 64), i;
      for (i = 0; i < n; i++) sum += out[i];
      got += n;
      api->delay_us(2000);
    }
  }
  lost = api->mic(KM_MIC_CLOSE, 0, 0);
  {
    /* still keyed: the close puts back only the mic bit (a whole-word REG_30 would drop the carrier) */
    static const char hx[] = "0123456789abcdef";
    char line[12] = "r30=";
    uint16_t v = api->fd_read(0x30);
    int i;
    for (i = 0; i < 4; i++) line[4 + i] = hx[(v >> (12 - 4 * i)) & 15];
    line[8] = 0;
    api->say(line);
  }
  api->tx_off();
  return r * 1000000 + (w30 + 1) * 100000 + lost * 10 + (got >= 800 && sum == 1000 * got);
}
'''


def api_go(rx_hz=440_850_000, pa=1, level=20):
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "api.c")
        with open(p, "w") as f:
            f.write(f"#define PA {pa}\n" + API_SRC)
        code = build(p)
    core, tx = {"mic_fn": lambda k: 1000}, {}
    regs = {0x30: 0xBFF1, 0x33: 0x9100, 0x34: 0x0007}
    ret, said, regs, writes = run_k6(regs, src=API_SRC, code=code, level=level, tx=tx, core=core, rx_hz=rx_hz,
                                     spare=4096)
    core["said"] = said
    return ret, core, regs, tx


@need_clang
def test_level_20_mic_in_70cm_with_the_pa_on():
    ret, core, regs, tx = api_go()
    # open -> the GP0 source; the mic bit took with the PA on; nothing lost; every sample read
    assert ret == 1 * 1000000 + 1 * 100000 + 0 + 1, ret
    assert [e[0] for e in core["mic_log"]] == ["open", "open", "close"]
    # the close, still keyed: the keyed word with only the mic bit as before the open (it was set
    # by the module's own write just before, so it stays): TX bits untouched
    assert "r30=c1fe" in core["said"], core["said"]
    assert [regs[r] for r in (0x30, 0x33, 0x34)] == [0xBFF1, 0x9100, 0x0007]


@need_clang
def test_level_20_mic_outside_the_gate_only_with_the_pa_off():
    # 425 MHz: inside the module band lock (70 cm from 420), outside the gate (from 430, Line A)
    ret, core, regs, tx = api_go(rx_hz=425_000_000, pa=1)
    assert ret == -4 * 1000000 + 0 * 100000, ret                 # refused, and so was the mic bit
    ret, core, regs, tx = api_go(rx_hz=425_000_000, pa=0)
    assert ret == 1 * 1000000 + 1 * 100000 + 1, ret              # the old rule: PA off, fine


# ---- level 21: tx_hz and the envelope (REG_36), the USB transceiver's calls (docs/k6-usbvfo.md) ----

TXHZ_SRC = r'''
#define K6_MODULE_LEVEL 21
#include "k6_mod.h"
#ifndef HZ
#define HZ 0
#endif
int k6_main(const k6_api_t *api) {
  int r = 0, set = HZ ? api->tx_hz(HZ) : 0;
  if (api->tx_hz(30000000u) != -1) return -100;           /* outside the band lock */
  if (set) return -200 + set;
  if (api->tx_on(3000) != 0) return -300;
  if (api->tx_hz(146520000u) != -2) r -= 1000;            /* not while keyed */
  api->tx_pa(1);
  r += (api->fd_write(0x36, 0x40D7) == 0) * 1;            /* under low power */
  r += (api->fd_write(0x36, 0xAAD7) == 0) * 10;           /* low power itself */
  r += (api->fd_write(0x36, 0xABD7) == 0) * 100;          /* APC over */
  r += (api->fd_write(0x36, 0xAADF) == 0) * 1000;         /* PA gain over */
  r += (api->fd_write(0x37, 0x0000) == 0) * 10000;        /* REG_37: never */
  api->tx_off();
  if (api->fd_write(0x36, 0x40D7) == 0) r += 100000;      /* unkeyed: never */
  return r;
}
'''


def txhz_go(hz=0, rx_hz=440_850_000):
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "txhz.c")
        with open(p, "w") as f:
            f.write(f"#define HZ {hz}u\n" + TXHZ_SRC)
        code = build(p)
    tx, regs = {}, {0x30: 0xBFF1, 0x33: 0x9100, 0x36: 0x0000}
    ret, said, regs, writes = run_k6(regs, src=TXHZ_SRC, code=code, level=21, tx=tx, rx_hz=rx_hz)
    return ret, regs, tx


@need_clang
@pytest.mark.parametrize("hz", [
    144_200_000,
    223_440_000,
    432_100_000,
])
def test_level_21_tx_hz_keys_there_and_the_envelope_stays_at_low_power(hz):
    # the pager sits on 440.850; the VFO keys on its own dial, and REG_36 lands up to low power only
    ret, regs, tx = txhz_go(hz)
    assert tx["hz"] == [hz]
    assert ret == 11, ret
    assert regs[0x36] == 0xAAD7


@need_clang
def test_level_21_tx_hz_at_425_keys_but_the_gate_keeps_the_envelope_off():
    # 425 MHz: inside the band lock (70 cm from 420), outside the gate (from 430, Line A)
    ret, regs, tx = txhz_go(425_000_000)
    assert tx["hz"] == [425_000_000]
    assert ret == 0, ret


@need_clang
def test_level_21_tx_hz_refuses_6m():
    # 6 m is receive only until an outboard low-pass filter is fitted (Jeff 2026-12-25)
    ret, regs, tx = txhz_go(50_200_000)
    assert ret == -201, ret
    assert "hz" not in tx


@need_clang
def test_level_21_tx_hz_refused_outside_the_band_lock():
    ret, regs, tx = txhz_go(162_550_000)
    assert ret == -201, ret
    assert "hz" not in tx


@need_clang
def test_level_21_without_tx_hz_keys_on_the_pager_frequency():
    ret, regs, tx = txhz_go(0, rx_hz=440_850_000)
    assert tx["hz"] == [440_850_000]
    assert ret == 11, ret


# ---- level 21: the SSB player from a module (the image's model in tests/test_k6_i2s.py) ----

SSB_SRC = r'''
#define K6_MODULE_LEVEL 21
#include "k6_mod.h"
#ifndef HZ
#define HZ 145750000u
#endif
#ifndef PA
#define PA 1
#endif
int k6_main(const k6_api_t *api) {
  uint32_t bytes, i, got = 0;
  uint8_t *sc = api->scratch(&bytes);
  int16_t *mic = (int16_t *)sc, buf[64];
  ssbtx_ring_t *r = (ssbtx_ring_t *)(sc + 1024);
  int rc;
  if (api->tx_hz(HZ)) return -100;
  if (api->ssb(KM_SSB_OPEN, r, 64) != -1) return -101;    /* not keyed */
  if (api->tx_on(3000)) return -102;
  api->tx_pa(PA);
  if (api->ssb(KM_SSB_OPEN, r, 64) != -1) return -103;    /* the mic not open */
  if (api->mic(KM_MIC_OPEN, mic, 256) != KM_MIC_GP0) return -104;
  rc = api->ssb(KM_SSB_OPEN, r, 64);
  if (rc) {
    api->tx_off();
    return -200 + rc;                                       /* outside the gate: -201 */
  }
  if (api->ssb(KM_SSB_OPEN, r, 64) != -2) return -105;
  if (api->ssb(KM_SSB_OPEN, r, 48) != -2) return -106;
  for (i = 0; i < 40; i++) r->w[r->head++ & r->mask] = SSBTX_PAIR(0x80u | i, 0x00D7u + (i << 8));
  while (got < 64) {                                        /* 8 ms of mic: 64 ticks */
    got += (uint32_t)api->mic(KM_MIC_READ, buf, 64);
    api->delay_us(1000);
  }
  api->ssb(KM_SSB_CLOSE, r, 0);
  api->tx_off();
  return (int)(r->tail + 1000 * r->dry + 100000 * r->bad);
}
'''


def ssb_go(hz=145_750_000, pa=1):
    import tempfile
    with tempfile.TemporaryDirectory() as d:
        p = os.path.join(d, "ssb.c")
        with open(p, "w") as f:
            f.write(f"#define HZ {hz}u\n#define PA {pa}\n" + SSB_SRC)
        code = build(p)
    core, tx = {"mic_fn": lambda k: 0}, {}
    regs = {0x30: 0xBFF1, 0x33: 0x9100, 0x34: 0x0007}
    ret, said, regs, writes = run_k6(regs, src=SSB_SRC, code=code, level=21, tx=tx, core=core,
                                     spare=4096)
    return ret, regs, tx, writes


@need_clang
def test_level_21_ssb_player_plays_the_ring_keyed_with_the_mic_open():
    ret, regs, tx, writes = ssb_go()
    tail, dry, bad = ret % 1000, ret // 1000 % 100, ret // 100000
    assert (tail, bad) == (40, 2), ret     # 2: closed by the module (ssbtx_stop), no bad word
    assert dry > 0                         # the ring ran out before the 64 ticks did
    assert [(a, b) for _, a, b in tx["ssb"]] == [(0x80 | i, 0x00D7 + (i << 8)) for i in range(40)]
    assert regs[0x36] == 0x27D7 and regs[0x70] == 0xA7
    assert not any(r in (0x36, 0x70) for r, _ in writes)   # the player's writes, not the module's
    t = [u for u, _, _ in tx["ssb"]]
    assert all(b - a == 125 for a, b in zip(t, t[1:]))      # one pair a sample, 8 kHz


@need_clang
def test_level_21_ssb_player_refused_outside_the_gate():
    # 425 MHz: keyed (inside the band lock), the mic open with the PA off (the old rule), but the
    # player needs the gate
    ret, regs, tx, writes = ssb_go(425_000_000, pa=0)
    assert ret == -201, ret
    assert "ssb" not in tx


SSB16_SRC = r'''
#define K6_MODULE_LEVEL 21
#include "k6_mod.h"
int k6_main(const k6_api_t *api) {
  uint32_t bytes, i, got = 0;
  uint8_t *sc = api->scratch(&bytes);
  int16_t *mic = (int16_t *)sc, buf[64];
  ssbtx_ring_t *r = (ssbtx_ring_t *)(sc + 1024);
  if (api->tx_hz(145750000u)) return -100;
  if (api->tx_on(3000)) return -101;
  api->tx_pa(1);
  if (api->mic(KM_MIC_OPEN_16K, mic, 512) != KM_MIC_GP0) {
    api->tx_off();
    return -102;
  }
  if (api->ssb(KM_SSB_OPEN, r, 64)) {
    api->tx_off();
    return -103;
  }
  for (i = 0; i < 40; i++) r->w[r->head++ & r->mask] = SSBTX_PAIR(0x80u | i, 0x00D7u + (i << 8));
  while (got < 128) {                                       /* 8 ms at 16 kHz = 128 samples */
    got += (uint32_t)api->mic(KM_MIC_READ, buf, 64);
    api->delay_us(1000);
  }
  api->ssb(KM_SSB_CLOSE, r, 0);
  api->tx_off();
  return (int)(r->tail + 1000 * got);
}
'''


@need_clang
def test_level_22_mic_open_16k_and_ssb_player_stays_at_8khz(tmp_path):
    p = tmp_path / "ssb16.c"
    p.write_text(SSB16_SRC)
    code = build(str(p))
    # Level 21 refuses KM_MIC_OPEN_16K (-1 -> module returns -102)
    core21, tx21 = {"mic_fn": lambda k: 0}, {}
    ret21, _, _, _ = run_k6({0x30: 0xBFF1, 0x33: 0x9100, 0x34: 0x0007}, src=SSB16_SRC, code=code,
                            level=21, tx=tx21, core=core21, spare=4096)
    assert ret21 == -102
    # Level 22 delivers 16 kHz mic samples while ssb player ticks stay at 8 kHz (125 us apart)
    core22, tx22 = {"mic_fn": lambda k: 0}, {}
    ret22, _, _, _ = run_k6({0x30: 0xBFF1, 0x33: 0x9100, 0x34: 0x0007}, src=SSB16_SRC, code=code,
                            level=22, tx=tx22, core=core22, spare=4096)
    tail, got = ret22 % 1000, ret22 // 1000
    assert tail == 40 and got >= 128, (tail, got)
    assert core22["mic_log"][0][0] == "open_16k" and core22["mic_log"][0][2] == 1
    t = [u for u, _, _ in tx22["ssb"]]
    assert len(t) == 40 and all(b - a == 125 for a, b in zip(t, t[1:]))
