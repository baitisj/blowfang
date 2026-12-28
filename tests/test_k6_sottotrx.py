"""K6 Sotto 1200 digital voice transceiver (c/k6/mod/sottotrx.c + c/k6/mod/sottogate.h):
  - arena & stack fit check (16,688 B level-21 arena, code + 24 B + slim_enc_t + mic[256] ring);
  - host DSP + Take 10 talk gate + Sotto Slim + SPI codebook/deck parity (-DST_HOST / -DST_SPI),
    including silence rejection, speech gate opening + leading/trailing trim, 16 kHz and 8 kHz
    paths, and clean decode via sotto_dec_fx (FX_FAST_SYNTH);
  - emulated Cortex-M0 tests (API level 22 & level 21):
      * startup on 440.850 MHz D/2400, big font, saved talk-gate load from 0x19FE60, keys (*, A/B,
        MENU, EXIT) and clean 12-register restore;
      * RX of minilink 'S' packets (ML_DATA + ML_WIDE, normal + byte-swapped) -> dropped-slot fill
        -> api->sotto_play(..., KM_SOTTO_1200, KM_PLAY_RERUN, from) with exact superframe bytes;
      * PTT TX (level 22 16 kHz GP0 mic & level 21 8 kHz fallback): outbox sector 0 erase (leaving
        0x19FE60 intact), PA-off recording, REG_18/REG_7D save/restore, Take 10 gate + Sotto Slim
        against real SPI codebook + slot-14 cell deck, clear-channel wait, D/2400 64 B preamble
        burst + AG7EW MCW ID;
      * silence-only PTT stays gated ("st tx empty", never keys RF PA on air);
      * out-of-band ST_HOME_HZ refused cleanly by tx_hz.
SPDX-License-Identifier: MIT"""
import os
import re
import struct
import subprocess
import sys

import numpy as np
import pytest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, ROOT)

import k6_fmsotto as F  # noqa: E402
from modem import k6mod  # noqa: E402
from test_k6_i2s import OB_LO, START, need_clang, run  # noqa: E402
from test_k6_minilink import (  # noqa: E402
    DATA, LISTEN, PRE, SEND, SYNC, LinkAir, frame, parse, pn9, crc16,
)
from test_k6_txrules import morse  # noqa: E402

SRC = os.path.join(ROOT, "c", "k6", "mod", "sottotrx.c")
FX = os.path.join(ROOT, "sotto", "c", "fixed")
SAVED_REGS = (0x2B, 0x3F, 0x58, 0x59, 0x5A, 0x5B, 0x5C, 0x5D, 0x5E, 0x70, 0x71, 0x72)
GATE_AT = 0x19FE60
CB_ADDR = 0x100020
DECK_SLOT = 14
DECK_ADDR = 0x110000 + DECK_SLOT * 0x4000
SLIM_ENC_BYTES = 3148
TX_SCRATCH_NEED = SLIM_ENC_BYTES + 256 * 2


def _build(extra=()):
    cflags = [*k6mod.CFLAGS, *(f"-D{k}={v}" for k, v in extra)]
    return k6mod.build(SRC, cflags=cflags)


def _host_bin(tmp_path, spi=False):
    exe = str(tmp_path / ("st_spi" if spi else "st_host"))
    cmd = ["cc", "-O2", "-std=c99", "-w", "-DST_HOST", "-DSOTTO_V36", "-DSOTTO_PITCH_THIRD",
           "-I" + os.path.join(ROOT, "c", "k6"), "-I" + os.path.join(ROOT, "c", "k6", "mod"),
           "-I" + FX, SRC, os.path.join(FX, "fx_tables.c"), "-o", exe]
    if spi:
        cmd.insert(1, "-DST_SPI")
    subprocess.run(cmd, check=True)
    return exe


def _voice_pcm(fs=16000, seconds=1.2):
    import soundfile as sf
    from scipy import signal as sps
    x, r = sf.read(os.path.join(ROOT, "sotto", "docs", "samples", "v38", "librispeech_3536_f__original16.flac"))
    if r != fs:
        x = sps.resample_poly(x, fs, r)
    x = x[:int(seconds * fs)]
    x = x / (np.max(np.abs(x)) + 1e-9)
    return np.clip(x * 14000.0, -32767, 32767).astype(np.int16)


import tempfile
from test_k6_i2s import FL_LO, FL_READ_HI  # noqa: E402


def _spi_cb_bytes():
    """Exact 30,720-byte SPI shape codebook (fx_cb0..3) at CB_ADDR."""
    with tempfile.NamedTemporaryFile(suffix=".bin") as f:
        subprocess.run([os.path.join(ROOT, "c", "k6", "cb_image"), f.name], check=True, stdout=subprocess.DEVNULL)
        out = open(f.name, "rb").read()
    assert len(out) >= 32 + 30720
    return out[32:32 + 30720]


def _spi_deck_slot():
    """Slot-14 K6M card-deck image wrapping k6_fmsotto.deck()."""
    d = F.deck()
    hdr = bytearray(16)
    hdr[0:4] = b"K6M\x01"
    hdr[4:6] = len(d).to_bytes(2, "little")
    hdr[13] = 0x05  # LIB_FLAG | CARDS_FLAG
    return bytes(hdr) + d


def _gate_record(mute, win, open_db):
    r0 = 0x5447 | (mute << 16) | (win << 24)
    chk = ((~(r0 >> 16)) & 0xFFFF) ^ (open_db << 16)
    r1 = open_db | (chk << 8)
    return struct.pack("<II", r0, r1)


def _gpioa_ptt(spans=()):
    """GPIOA MMIO: PA10=0 (active low) while PTT is held inside any (start_us, end_us) span."""
    def rd(uc, off, size, st):
        if off == 0x10:
            held = any(a <= st["us"] < b for a, b in spans)
            return 0 if held else (1 << 10)
        return 0
    return (0x48000000, 0x400, rd, lambda uc, off, size, v, st: None)


def _ml_wide_frame(seq, data):
    p = bytearray(64)
    p[0], p[1], p[2], p[3] = 0xAB, 3, seq, len(data)
    p[4:4 + len(data)] = data
    p[62:64] = crc16(p[:62]).to_bytes(2, "big")
    return pn9(p)


def _make_flash_dict(gate_rec=None):
    """Build test_k6_i2s flash dict with SPI codebook, slot-14 deck, and optional gate record."""
    mem = bytearray(b"\xff" * (FL_READ_HI - FL_LO))
    for base, blob in [(CB_ADDR, _spi_cb_bytes()), (DECK_ADDR, _spi_deck_slot())]:
        mem[base - FL_LO:base - FL_LO + len(blob)] = blob
    if gate_rec is not None:
        mem[GATE_AT - FL_LO:GATE_AT - FL_LO + len(gate_rec)] = gate_rec
    return {"mem": mem}


# ---- 1. Arena fit ----

@need_clang
def test_builds_inside_arena():
    code, entry = _build()
    assert entry == 16
    assert k6mod.module_name(code) == "SOTTO TRX"
    room = k6mod.arena_bytes(21) - 16 - 8 - len(code)
    assert room >= TX_SCRATCH_NEED, f"code={len(code)} leaves {room} B < {TX_SCRATCH_NEED} B"


# ---- 2. Host DSP, Take 10 gate, Sotto Slim & SPI parity ----

def test_host_gate_silence_and_speech_spi_parity(tmp_path):
    """Silence stays gated; speech opens gate, trims dead air, matches SPI deck bit-for-bit,
    and decodes cleanly through sotto_dec_fx (FX_FAST_SYNTH)."""
    exe_direct = _host_bin(tmp_path, spi=False)
    exe_spi = _host_bin(tmp_path, spi=True)
    deck_p = tmp_path / "cells.bin"
    deck_p.write_bytes(F.deck())

    rng = np.random.default_rng(42)
    # 1) Pure room noise (~120 LSB RMS) stays gated (0 superframes)
    noise = rng.integers(-160, 160, size=16000, dtype=np.int16)
    nf, of = tmp_path / "noise.raw", tmp_path / "noise.bit"
    noise.tofile(nf)
    r = subprocess.run([exe_direct, str(nf), str(of), "16000", "0"], check=True, capture_output=True, text=True)
    assert of.read_bytes() == b"" and "sf=0 " in r.stderr

    # 2) Leading silence (0.4 s) + speech (1.0 s) + trailing silence (0.5 s) @ 16 kHz
    speech = _voice_pcm(16000, 1.0)
    lead = rng.integers(-120, 120, size=6400, dtype=np.int16)
    tail = rng.integers(-120, 120, size=8000, dtype=np.int16)
    clip = np.concatenate([lead, speech, tail])
    cf, bf_d, bf_s, bf_off = tmp_path / "c.raw", tmp_path / "d.bit", tmp_path / "s.bit", tmp_path / "off.bit"
    clip.tofile(cf)

    rd = subprocess.run([exe_direct, str(cf), str(bf_d), "16000", "0"], check=True, capture_output=True, text=True)
    rs = subprocess.run([exe_spi, str(cf), str(bf_s), "16000", "0", str(deck_p)], check=True, capture_output=True, text=True)
    ro = subprocess.run([exe_direct, str(cf), str(bf_off), "16000", "1"], check=True, capture_output=True, text=True)

    bd, bs, bo = bf_d.read_bytes(), bf_s.read_bytes(), bf_off.read_bytes()
    assert len(bd) > 0 and len(bd) % 6 == 0
    assert bd == bs, "SPI codebook + deck output must match direct tables bit-for-bit"
    # Gate trimmed leading & trailing dead air compared to gate_off=1
    assert len(bd) < len(bo) - 6 * 12, (len(bd), len(bo), rd.stderr, ro.stderr)

    # 3) 8 kHz fallback also produces valid superframes
    clip8 = clip[::2]
    c8, b8 = tmp_path / "c8.raw", tmp_path / "b8.bit"
    clip8.tofile(c8)
    subprocess.run([exe_direct, str(c8), str(b8), "8000", "0"], check=True, capture_output=True, text=True)
    assert len(b8.read_bytes()) >= 6 * 15

    # 4) Decodes cleanly through sotto_dec_fx -1200 (FX_FAST_SYNTH)
    dec_out = tmp_path / "dec.raw"
    subprocess.run([os.path.join(FX, "sotto_dec_fx"), "-1200", str(bf_s), str(dec_out)], check=True)
    pcm = np.fromfile(dec_out, np.int16)
    assert len(pcm) == (len(bs) // 6) * 320
    assert float(np.sqrt(np.mean(pcm.astype(float) ** 2))) > 500.0


# ---- 3. Emulated M0: startup, keys, gate load, register restore ----

@need_clang
def test_startup_keys_gate_load_and_restore():
    code, entry = _build([("ST_RUN_MS", 900)])
    spare = k6mod.arena_bytes(22) - 24 - len(code)
    fl = _make_flash_dict(gate_rec=_gate_record(14, 40, 6))  # Preset 1 saved by USB TRX
    air = LinkAir()
    regs_in = {**START, 0x2B: 0xC000, **{r: 0x1000 + r for r in SAVED_REGS if r != 0x2B}}
    lcd, led, core = {}, [], {"mv": 7900}
    # Short '*' cycles gate 1->2, 'W' (A/B) toggles 2X->1X, 'M' says status, 'X' exits
    keypad = [(120_000, 220_000, "*"), (320_000, 420_000, "W"), (520_000, 600_000, "M"), (700_000, 800_000, "X")]
    ret, said, regs, _ = run(
        regs_in, code=(code, entry), level=22, fsk=air, flash=fl, lcd=lcd, led=led,
        keypad=keypad, core=core, spare=spare, scratch_at=0x10000, count=80_000_000,
        mmio=[_gpioa_ptt()], paint=True,
    )
    assert ret == 0, said
    # Loaded saved preset 1 at startup, then '*' cycled to 2 and 'W' toggled to 1X
    assert any("st 440.850 g1 x2" in s for s in said), said
    assert any("st 440.850 g2 x1" in s for s in said), said
    assert said[-1] == "st end"
    assert lcd["frames"][1]["big"] == (1 << 1)
    assert any("SOTTO TRX 70cm" in f["text"][0] and "440.850.00" in f["text"][1] for f in lcd["frames"])
    # All 12 saved registers restored cleanly on exit
    for r in SAVED_REGS:
        assert regs[r] == regs_in[r], (hex(r), hex(regs[r]), hex(regs_in[r]))


# ---- 4. Emulated M0: RX ('S' ML_DATA + ML_WIDE, swapped, dropped slot -> sotto_play) ----

@need_clang
def test_rx_reassembles_and_calls_sotto_play():
    code, entry = _build([("ST_RUN_MS", 5500), ("ST_RX_END_SHORT_MS", 500), ("ST_RX_END_LONG_MS", 1500)])
    spare = k6mod.arena_bytes(22) - 24 - len(code)
    # 10 superframes: packet 0 (ML_DATA, sf 0..5, swapped like BK4829), packet 1 (ML_WIDE, sf 7..9 -> slot 6 dropped!)
    sfs = [bytes([0x10 + i, 0x20 + i, 0x30 + i, 0x40 + i, 0x50 + i, 0x60 + i]) for i in range(10)]
    p0 = frame(DATA, 1, b"S" + (0).to_bytes(2, "little") + bytes([6]) + b"".join(sfs[0:6]))
    p1 = _ml_wide_frame(2, b"S" + (7).to_bytes(2, "little") + bytes([3]) + b"".join(sfs[7:10]))
    air = LinkAir(sends=[(200_000, p0, True), (1_400_000, p1, False)])
    lcd, led, core = {}, [], {"mv": 7900}
    ret, said, _, _ = run(
        {**START, 0x2B: 0xC000}, code=(code, entry), level=22, fsk=air, flash={}, lcd=lcd, led=led,
        core=core, spare=spare, scratch_at=0x10000, count=120_000_000, mmio=[_gpioa_ptt()], paint=True,
    )
    assert ret == 10, (ret, said)
    assert "play" in core, said
    pl = core["play"]
    assert pl["n"] == 10 and pl["codec"] == 0xA9 and pl["flags"] == 1 and pl["from"] == "AG7EW"
    # Slot 6 was dropped -> concealed by repeating slot 5
    expected = b"".join(sfs[0:6] + [sfs[5]] + sfs[7:10])
    assert pl["sf"] == expected
    # Receiver armed D/2400 with 300 Hz HPF off (REG_2B bit 10)
    assert air.heard_with, "never received sync"
    for k, v in LISTEN.items():
        assert air.heard_with[0][k] == v, (hex(k), hex(air.heard_with[0][k]), hex(v))
    assert air.heard_with[0][0x2B] & 0x0400


# ---- 5. Emulated M0: PTT TX (16 kHz level 22 + 8 kHz level 21, SPI deck, burst + MCW) ----

@need_clang
@pytest.mark.parametrize("level,fs", [(22, 16000), (21, 8000)])
def test_ptt_tx_encodes_and_bursts(level, fs):
    code, entry = _build([("ST_RUN_MS", 8500), ("ST_CLEAR_MS", 50), ("ST_LEAD_MS", 40)])
    spare = k6mod.arena_bytes(level) - 24 - len(code)
    gate_rec = _gate_record(16, 50, 5)
    fl = _make_flash_dict(gate_rec=gate_rec)
    air = LinkAir(dbm=-110)
    tx, lcd, led = {}, {}, []

    # 150 ms settle (quiet) + 500 ms speech -> ~8-10 superframes
    voice = _voice_pcm(fs, 0.5)
    settle_n = int(0.16 * fs)
    pcm = np.concatenate([np.zeros(settle_n, dtype=np.int16), voice])

    def mic_fn(k):
        return int(pcm[k]) if k < len(pcm) else 0

    core = {"mv": 7900, "mic_fn": mic_fn}
    regs_in = {**START, 0x18: 0x0000, 0x2B: 0xC000, 0x36: 0x007F, 0x7D: 0x0015}
    # LinkAir.key('tx_on') advances ~1.5 s; hold PTT to 2.3 s for ~150 ms settle + ~450 ms voice
    ret, said, regs, _ = run(
        regs_in, code=(code, entry), level=level, fsk=air, flash=fl, lcd=lcd, led=led,
        tx=tx, core=core, spare=spare, scratch_at=0x10000, count=400_000_000,
        mmio=[_gpioa_ptt([(100_000, 2_300_000)])], paint=True,
    )
    assert ret == 0, said
    assert core.get("mic_16k") == (level >= 22)
    assert any(s.startswith("st tx ") for s in said), said
    # Saved gate record at 0x19FE60 was NEVER touched by outbox erase at 0x190000
    assert bytes(fl["mem"][GATE_AT - FL_LO:GATE_AT - FL_LO + len(gate_rec)]) == gate_rec
    # REG_18 and REG_7D restored after recording
    assert regs[0x18] == regs_in[0x18] and regs[0x7D] == regs_in[0x7D]
    # Burst sent valid D/2400 minilink 'S' packets with 64 B preamble (44 FIFO + 20 chip)
    assert len(air.k6_pkts) >= 2, (len(air.k6_pkts), said)
    # 2x copies per packet -> pairs match, carry 'S' superframes + AG7EW
    p0_fifo, p0_regs = air.k6_air[0]
    assert p0_fifo[:PRE] == b"\x55" * PRE and p0_fifo[PRE:PRE + 4] == SYNC
    for k, v in SEND.items():
        assert p0_regs[k] == v, (hex(k), hex(p0_regs[k]), hex(v))
    parsed = [parse(p) for _, p in air.k6_pkts]
    assert all(x is not None and x[0] == DATA and x[2][0] == ord("S") for x in parsed)
    # Reassemble transmitted superframes and verify count matches "st tx N"
    got_sf = {}
    for _, _, d in parsed:
        f0 = int.from_bytes(d[1:3], "little")
        cnt = d[3]
        for j in range(cnt):
            got_sf[f0 + j] = d[4 + 6 * j:4 + 6 * (j + 1)]
    m = re.search(r"st tx (\d+)", " ".join(said))
    assert m and len(got_sf) == int(m.group(1)) >= 4
    # AG7EW MCW ID at end of burst over (same REG_70 bit-15 check as test_k6_minilink.py)
    t_on = [us for nm, _, us in tx["log"] if nm == "tx_on"][-1]
    t_off = [us for nm, _, us in tx["log"] if nm == "tx_off"][-1]
    ev = [(bool(v & 0x8000), us) for r, v, us in tx["w"] if r == 0x70 and t_on <= us <= t_off]
    ev = [e for i, e in enumerate(ev) if i == 0 or e[0] != ev[i - 1][0]] + [(False, t_off)]
    spans = [(on, ev[i + 1][1] - us) for i, (on, us) in enumerate(ev[:-1])]
    assert morse(spans).endswith("AG7EW"), morse(spans)
    # Stack painted comfortably below K6 ~2,136 B limit
    assert lcd["st"]["stack"] < 1900, lcd["st"]["stack"]


# ---- 6. Emulated M0: silence-only PTT stays gated and never transmits on air ----

@need_clang
def test_ptt_silence_does_not_transmit():
    code, entry = _build([("ST_RUN_MS", 3000)])
    spare = k6mod.arena_bytes(22) - 24 - len(code)
    fl = _make_flash_dict()
    air = LinkAir(dbm=-110)
    tx, lcd = {}, {}
    core = {"mv": 7900, "mic_fn": lambda k: (k * 37) % 120 - 60}
    ret, said, _, _ = run(
        {**START, 0x2B: 0xC000, 0x36: 0x007F}, code=(code, entry), level=22, fsk=air, flash=fl,
        lcd=lcd, tx=tx, core=core, spare=spare, scratch_at=0x10000, count=150_000_000,
        mmio=[_gpioa_ptt([(100_000, 2_200_000)])], paint=True,
    )
    assert ret == 0, said
    assert "st tx empty" in said, said
    assert not air.k6_pkts, "silence must not transmit packets"
    # Only the PA-off recording tx_on occurred (never keyed with PA on)
    pa_ons = [x for x in tx.get("log", []) if x[0] == "tx_on"]
    assert len(pa_ons) == 1


# ---- 7. Emulated M0: out-of-band home frequency refused by tx_hz ----

@need_clang
def test_out_of_band_tx_refused():
    code, entry = _build([("ST_HOME_HZ", 162550000), ("ST_RUN_MS", 1200)])
    spare = k6mod.arena_bytes(22) - 24 - len(code)
    fl = _make_flash_dict()
    air = LinkAir(dbm=-110)
    tx, lcd = {}, {}
    core = {"mv": 7900, "mic_fn": lambda k: 0}
    ret, said, _, _ = run(
        {**START, 0x2B: 0xC000, 0x36: 0x007F}, code=(code, entry), level=22, fsk=air, flash=fl,
        lcd=lcd, tx=tx, core=core, spare=spare, scratch_at=0x10000, count=80_000_000,
        mmio=[_gpioa_ptt([(100_000, 300_000)])], paint=True,
    )
    assert ret == 0, said
    assert not tx.get("log"), f"tx_on must not be called out of band: {tx}"
    assert any("TX BAND" in f["text"][5] for f in lcd["frames"])


# ---- 8. The transmit rules (tests/test_k6_txrules.py), with PTT held: recording keys with the PA off
# (the first tx_on), the burst is the second ----

def _ptt_over(tx, talk_s=0.5, busy=(), keys=(), regs=None, defs=(), count=400_000_000):
    ptt_us = int(1_800_000 + 1e6 * talk_s)               # (tx_on takes 1.5 s, then 150 ms of settling)
    code, entry = _build([("ST_RUN_MS", 8500), ("ST_CLEAR_MS", 50), ("ST_LEAD_MS", 40), *defs])
    fs = 16000
    pcm = np.concatenate([np.zeros(int(0.16 * fs), dtype=np.int16), np.resize(_voice_pcm(fs, 0.5), int(talk_s * fs))])
    air, lcd = LinkAir(busy=busy, dbm=-40 if busy else -110), {}
    ret, said, out, _ = run(
        {**START, 0x18: 0x0000, 0x2B: 0xC000, 0x36: 0x007F, 0x7D: 0x0015, **(regs or {})}, code=(code, entry),
        level=22, fsk=air, flash=_make_flash_dict(), lcd=lcd, tx=tx, keys=keys,
        core={"mv": 7900, "mic_fn": lambda k: int(pcm[k]) if k < len(pcm) else 0},
        spare=k6mod.arena_bytes(22) - 24 - len(code), scratch_at=0x10000, count=count,
        mmio=[_gpioa_ptt([(100_000, ptt_us)])], paint=True,
    )
    return ret, said, out, air, lcd


def _overs(tx):
    """[(asked ms, on us, off us)]: every tx_on with the tx_off that ends it"""
    ev = [(n, a, us) for n, a, us in tx.get("log", []) if n != "tx_pa"]
    assert [n for n, *_ in ev] == ["tx_on", "tx_off"] * (len(ev) // 2), ev
    return [(on[1], on[2], off[2]) for on, off in zip(ev[::2], ev[1::2])]


def _quiet_at_key_down(air):
    """the modem off and the tone oscillator off, in the last writes before tx_off"""
    last = {r: v for r, v, _ in air.keyed_writes}
    return all(last.get(r, 0) == 0 for r in (0x58, 0x70, 0x71))


@need_clang
@pytest.mark.parametrize("copies", [1, 2])
@pytest.mark.parametrize("talk_s", [0.5, 17.0])
def test_rules_an_over_fits_the_time_it_asks_for_and_identifies(talk_s, copies):
    # the core counts from the start of tx_on and keys down when the time is up: an over that asks for
    # too little loses its ID. 17 s of talk fills the outbox (ST_MAX_SF, 16 s)
    tx = {"model_ask": True}
    ret, said, regs, air, lcd = _ptt_over(tx, talk_s, defs=[("ST_COPIES", copies)], count=4_000_000_000)
    rec, burst = _overs(tx)
    n = int(re.search(r"st tx (\d+)", " ".join(said)).group(1))
    assert (n == 400) == (talk_s > 16), said
    assert len(air.k6_pkts) == -(-n // 6) * copies
    assert set(tx["hz"]) == {440_850_000}
    for asked, on, off in (rec, burst):
        assert 0 < asked <= 120_000 and (off - on) / 1000 < asked, (asked, on, off)
    # recording: the PA off right behind tx_on, no packet and no tone
    assert tx["log"][1][:2] == ("tx_pa", 0) and rec[1] <= tx["log"][1][2] < rec[2]
    assert all(us > burst[1] for us, _ in air.k6_pkts)
    assert not [v for r, v, us in tx["w"] if r == 0x70 and rec[1] <= us < rec[2] and v]
    # the burst: only the modem's registers and the tone oscillator, both off at the end
    keyed = {r for r, _, us in air.keyed_writes if us > burst[1]}
    assert keyed <= {0x02, 0x5F, *SAVED_REGS}, sorted(map(hex, keyed))
    assert _quiet_at_key_down(air)
    ev = [(bool(v & 0x8000), us) for r, v, us in tx["w"] if r == 0x70 and burst[1] <= us <= burst[2]]
    ev = [e for i, e in enumerate(ev) if i == 0 or e[0] != ev[i - 1][0]] + [(False, burst[2])]
    assert morse([(on, ev[i + 1][1] - us) for i, (on, us) in enumerate(ev[:-1])]).endswith("AG7EW")


@need_clang
def test_rules_never_on_a_busy_channel():
    tx = {}
    ret, said, regs, air, lcd = _ptt_over(tx, busy=[(0, 60_000_000)], defs=[("ST_CLEAR_WAIT_MS", 1500)])
    assert len(_overs(tx)) == 1 and not air.k6_pkts, said     # the recording, PA off, and no more
    assert any("BUSY" in " ".join(f["text"]) for f in lcd["frames"])


@need_clang
def test_rules_a_refused_tx_on_sends_nothing():
    tx = {"on_ret": -1}
    ret, said, regs, air, lcd = _ptt_over(tx)
    assert [n for n, *_ in tx["log"]] == ["tx_on"] and not air.k6_pkts
    assert any("TX REF" in " ".join(f["text"]) for f in lcd["frames"])


@need_clang
def test_rules_a_stuck_pa_ends_the_recording():
    # REG_36 bit 7 still set after tx_pa(0): keyed down at once, no mic and no burst
    tx = {}
    ret, said, regs, air, lcd = _ptt_over(tx, regs={0x36: 0x00FF})
    (_, on, off), = _overs(tx)
    assert off - on < 1_700_000 and not air.k6_pkts and not [s for s in said if s.startswith("st tx")]
    assert regs[0x18] == 0x0000 and regs[0x7D] == 0x0015
    assert any("PA ON" in " ".join(f["text"]) for f in lcd["frames"])


@need_clang
@pytest.mark.parametrize("after_us", [2_100_000, 5_000_000], ids=["packets", "id"])
def test_rules_a_key_ends_the_burst(after_us):
    tx = {}
    _ptt_over(tx)
    _, on0, off0 = _overs(tx)[1]
    t_key = on0 + after_us
    assert t_key < off0 - 1_000_000
    tx = {}
    ret, said, regs, air, lcd = _ptt_over(tx, keys=((t_key, t_key + 200_000),))
    _, on, off = _overs(tx)[1]
    assert on == on0 and t_key <= off < t_key + 100_000
    assert _quiet_at_key_down(air)
