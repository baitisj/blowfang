"""Sotto-Micro, the 8 KB neural voice, on the UV-21 Pro (radios/uv21/sotto/uv21_tts.c, base/sotto.c
tts_run): `um t HZ` (or a long VFO/MR) leaves SURF and the radio says the frequency through its PWM
path. The voice's token half (part A) is read from the SPI flash at 0x1F8000, where
radios/uv21/mod/ttsspi.c put it; the emulated radio must speak exactly what the same code built for
this machine (radios/uv21/sotto/tts_host.c) speaks, sample for sample, keep up (no late halves),
write no SPI flash and give SURF back. Without part A it says nothing. Needs make -C radios/uv21
base (clang, ld.lld), a host cc, and unicorn. SPDX-License-Identifier: MIT"""
import os
import re
import subprocess
import sys

import pytest

pytest.importorskip("unicorn")
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "radios", "uv21", "sotto"))
from sim.uv21.board import KEY, Station, UV21Board, build  # noqa: E402
from test_uv21_surf import until, wait  # noqa: E402
import tts_voice as V  # noqa: E402

TT_SPI = 0x1F8000
HZ = 440_850_000
WRITES = (0x06, 0x02, 0x20, 0x52, 0xD8, 0xC7, 0x60, 0x01)   # write enable, program, erases, status
UV21 = os.path.join(ROOT, "radios", "uv21")
STTS = ["-DSTTS_DMAX=24", "-DSTTS_EMAX=12", "-DSTTS_KMAX=5", "-DSTTS_BMAX=2"]
# the image's codec flags (radios/uv21/sotto/build.sh CFLAGS), less the target's
CODEC = [
    "-DSOTTO_V36",
    "-DSOTTO_PITCH_THIRD",
    "-DFX_CS512_CONST",
    "-DFX_MP_ROWGEN",
    "-DFX_SYNTH_STATE",
    "-DFX_FAST_SYNTH",
    "-DFX_YIELD_HOOK",
    "-DSP_LR",
    "-DSP_DEC_POOL",
    "-DFX_CB_SPI",
    "-DSP_CB_CRC=0",
    "-DFX_NO_ARM_DSP",
    "-DFX_WIDE_MUL",
]
SOURCES = [
    "radios/uv21/sotto/tts_host.c",
    "radios/uv21/sotto/uv21_tts.c",
    "sotto/c/tts/stts_net.c",
    "c/k6/sotto_pager.c",
    "c/fixed/fx_math.c",
    "c/fixed/fx_tables.c",
    "c/common/sp_cb.c",
]
POOLED = [
    "c/fixed/sotto_fx_dec.c",
    "c/fixed/sotto_fx_lr.c",
]


def part_a():
    return V.split(open(V.VOICE, "rb").read())[1]


@pytest.fixture(scope="module")
def host(tmp_path_factory):
    """tts_host built for this machine: HZ -> (its summary, the samples)"""
    d = tmp_path_factory.mktemp("tts")
    V_C = d / "voice.c"
    subprocess.run([sys.executable, os.path.join(UV21, "sotto", "tts_voice.py"), "base", str(V_C)], check=True)
    inc = ["-I" + os.path.join(ROOT, "c"), "-I" + os.path.join(ROOT, "sotto", "c"),
           "-I" + os.path.join(UV21, "sotto")]
    objs = []
    for i, (src, extra) in enumerate([(os.path.join(ROOT, s), []) for s in SOURCES] + [(str(V_C), [])] +
                                     [(os.path.join(ROOT, s), ["-Dcalloc=sp_calloc", "-Dfree=sp_free"])
                                      for s in POOLED]):
        o = str(d / f"{i}.o")
        subprocess.run(["cc", "-O1", "-std=c11", "-w", *CODEC, *STTS, *inc, *extra, "-c", src, "-o", o], check=True)
        objs.append(o)
    exe = str(d / "tts_host")
    subprocess.run(["cc", *objs, "-lm", "-o", exe], check=True)
    pa = d / "parta.bin"
    pa.write_bytes(part_a())

    def say(hz):
        raw = d / "out.raw"
        out = subprocess.run([exe, str(pa), str(hz), str(raw)], capture_output=True, text=True, check=True).stdout
        return dict(kv.split("=") for kv in out.split()), raw.read_bytes()
    return say


@pytest.fixture(scope="module")
def built():
    return build(key=KEY)


def radio(built, voice):
    b = UV21Board(*built, band=[Station("a", 439_500_000, -70)])
    if voice:
        a = part_a()
        b.nor_mem[TT_SPI:TT_SPI + len(a)] = a
    b.run(until="boot done", limit=300_000_000)
    wait(b, 1)
    return b


def say(b, hz, seconds=12):
    b.serial_in(f"um t {hz:08x}\n".encode())
    m, out = until(b, r"tt ret r=[0-9a-f]{8} stk=[0-9a-f]{4}", seconds)
    assert m, out[-800:]
    if "surf ram" not in out[out.index(m.group(0)):]:      # SURF starts again after it speaks
        m2, more = until(b, r"surf ram", 10)
        assert m2, more[-300:]
        out += more
    return out


def test_the_radio_says_what_the_host_build_says(built, host):
    st, pcm = host(HZ)
    assert int(st["frames"]) > 100 and int(st["n"]) == len(pcm) // 2
    b = radio(built, True)
    out = say(b, HZ)
    assert "um ok t" in out and f"tt begin hz={HZ:08x}" in out, out[-800:]
    m = re.search(r"tt start frames=(\d+) ids=(\d+)", out)
    assert m and m.group(1) == st["frames"] and m.group(2) == st["ids"], out[-800:]
    m = re.search(r"tt end played=(\d+) late=(\d+)", out)
    assert m and int(m.group(1)) * 160 == int(st["n"]) and m.group(2) == "0", out[-800:]   # kept up
    m = re.search(r"tt pcm=([0-9a-f]{8}) n=(\d+)", out)
    assert m and m.group(1) == st["pcm"] and m.group(2) == st["n"], (m and m.group(0), st)
    m = re.search(r"tt ret r=([0-9a-f]{8}) stk=([0-9a-f]{4})", out)
    assert int(m.group(1), 16) * 160 == int(st["n"]) and int(m.group(2), 16) > 256, m.group(0)
    assert not [op for op in b.nor_ops if op[0] in WRITES]
    assert {v for r, v in b.tx_watch if r == 0x36} <= {0x0022}           # never keyed
    # the PWM player moved every frame's samples (sim/uv21/board.py dma5), not silence
    duty = b.pwm
    assert len(duty) >= int(st["n"]) and max(duty) - min(duty) > 500, (len(duty), min(duty), max(duty))


def test_it_speaks_again_and_again(built, host):
    """each `um t` starts afresh: the decoder's pool is given back after playback (on the radio,
    12-25, the second `um t` of one boot failed with -2, the pool still holding the first's decoder)"""
    b = radio(built, True)
    for hz in (HZ, 146_520_000, HZ):
        st, _ = host(hz)
        out = say(b, hz)
        m = re.search(r"tt start frames=(-?\d+) ids=(\d+)", out)
        assert m and m.group(1) == st["frames"], out[-800:]
        m = re.search(r"tt pcm=([0-9a-f]{8})", out)
        assert m and m.group(1) == st["pcm"], (hz, m and m.group(0), st)


def test_the_receiver_is_off_while_it_speaks(built, host):
    """the RF chip's AF output loads the speaker amplifier's input even muted: with
    radios/uv21/mod/afload.c Jeff heard REG_30 = 0 louder than muted (12-26, "3=5 < 6=7"), so the
    receiver is off from before the PWM starts, and on again before SURF comes back"""
    b = radio(built, True)
    r30 = b.regs.get(0x30)
    assert r30 and r30 & 0x0001, hex(r30 or 0)                          # SURF was receiving
    n0 = len(b.tx_watch)
    say(b, HZ)
    assert b.dma5_r30 == [0x0000], b.dma5_r30
    w = [v for r, v in b.tx_watch[n0:] if r == 0x30]
    assert w[0] == 0x0000 and w[1] == r30, [hex(v) for v in w]          # off, then as it was
    assert b.regs.get(0x30) & 0x0001                                    # receiving again


def cut_model(pcm):
    """radios/uv21/sotto/tts_cut.h in Python: the duty values the player gives these samples"""
    x1 = x2 = y1 = y2 = env = 0
    apx, apy = [0] * 4, [0] * 4
    out = []
    for x in pcm:
        y = (13868 * x - 27737 * x1 + 13868 * x2 + 27348 * y1 - 11741 * y2) >> 14
        x2, x1, y2, y1 = x1, x, y1, y
        for k in range(4):
            ny = ((18022 * (apy[k] - y)) >> 15) + apx[k]
            apx[k], apy[k], y = y, ny, ny
        v = (y * 317) >> 8
        env = max(env - (env >> 7), abs(v))
        g = int(32400 * 256 / env) if env > int(32400 * 256 / 2896) else 2896
        v = (v * g) >> 8
        out.append(1250 + ((v * 1250) >> 15))
    return out


def test_it_plays_the_bass_cut_jeff_picked(built, host):
    """Jeff (12-26) picked mod/voicecut2.c's step 3 by ear: a 300 Hz high-pass, a 4-stage all-pass, the
    compressor with peaks at -0.1 dBFS, 16 ms release, 21 dB. The PWM gets exactly that"""
    import struct
    st, raw = host(HZ)
    pcm = struct.unpack(f"<{len(raw) // 2}h", raw)
    b = radio(built, True)
    n0 = len(b.pwm)
    say(b, HZ)
    want = cut_model(pcm)
    assert b.pwm[n0:n0 + len(want)] == want
    assert max(want) <= 1250 + (32400 * 1250 >> 15) and min(want) >= 1250 - (32400 * 1250 >> 15) - 1


def test_without_part_a_it_says_nothing(built):
    b = radio(built, False)
    out = say(b, HZ)
    assert "tt start frames=-5" in out, out[-800:]
    assert not [op for op in b.nor_ops if op[0] in WRITES]


def test_ttsspi_carries_the_voice_the_image_expects():
    """the module's copy of part A is the submodule's voice (radios/uv21/sotto/tts_voice.py module)"""
    r = subprocess.run([sys.executable, os.path.join(UV21, "sotto", "tts_voice.py"), "module", "--check"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout
    from modem import uv21mod
    for op in ("0", "1"):
        code, entry = uv21mod.build(os.path.join(UV21, "mod", "ttsspi.c"), ["TT_OP=" + op])
        assert len(code) + 64 < uv21mod.ROOM - uv21mod.RAM_MIN


def test_the_words_are_the_front_ends():
    r = subprocess.run([sys.executable, os.path.join(UV21, "sotto", "tts_words.py"), "--check"],
                       capture_output=True, text=True)
    assert r.returncode == 0, r.stdout


TTS_ELF = os.path.join(UV21, "build", "sotto", "tts_bench.elf")


@pytest.mark.skipif(not os.path.exists(TTS_ELF), reason="needs sh radios/uv21/sotto/build.sh")
def test_it_keeps_up_at_120_mhz(host):
    """the Cortex-M4 bench (bench_uv21.py tts) makes the same samples, each 20 ms frame well inside
    20 ms (the PWM ring holds two), and starts in well under a second. 2026-12-26 (one frame's work
    per stts_frame, the silences skipped): worst frame 23 % of the budget (53 % at the no-prefetch
    bound), start 55 ms, stack 1,044 B."""
    pytest.importorskip("capstone")
    sys.path.insert(0, os.path.join(UV21, "sotto"))
    import bench_uv21 as bench
    st, ref = host(HZ)
    res, pcm = bench.tts(TTS_ELF, part_a(), HZ)
    assert pcm == ref and "%08x" % res["hash"] == st["pcm"]
    assert res["load_pct_worst"] < 60, res
    assert res["start_ms"] < 250 and res["stack_bytes"] < 1800, res
    slow, _ = bench.tts(TTS_ELF, part_a(), HZ, ws=3, data_ws=3)
    assert slow["load_pct_worst"] < 100, slow


def test_a_long_vfo_mr_says_surfs_frequency_with_it_on_the_screen(built):
    """the key Jeff uses (no cable): SURF's own frequency, the screen saying what speaks and that
    EXIT stops it"""
    b = radio(built, True)
    b.tap("VM", hold_s=1.2)
    m, out = until(b, r"tt start frames=(\d+)", 6)
    assert m and int(m.group(1)) > 50, out[-600:]
    assert re.search(r"tt begin hz=([0-9a-f]{8})", out)
    lit = sum(1 for row in b.screen_rgb() for px in row if px[1] > 200 and px[0] > 200)   # yellow and white text
    assert lit > 200, lit
    m, out = until(b, r"tt ret r=[0-9a-f]{8}", 12)
    assert m, out[-600:]


def test_it_skips_the_voices_learnt_silence(host):
    """the voice's learnt silence (review 4.1, docs/sotto-tts-c-port-review.md): about 12 frames
    at the start of BOS and 9 over the final "." and EOS are not played, so the speech starts sooner"""
    for hz in (HZ, 146_520_000, 223_440_000, 7_074_000):
        st, pcm = host(hz)
        frames, played = int(st["frames"]), int(st["n"]) // 160
        assert frames - 30 <= played <= frames - 16, (hz, frames, played)
        first = next(i // 2 for i in range(0, len(pcm), 2)
                     if abs(int.from_bytes(pcm[i:i + 2], "little", signed=True)) > 300)
        assert first < 8 * 160, (hz, first)                 # speech within 160 ms (was ~380 ms)
