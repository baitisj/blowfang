"""UV-21 Pro RAM modules over the air (Jeff 2026-11-30: modules over the cable by default, over the
air for speaker and mic tests with the cable out). `python -m modem.uv21mod air` sends a signed
image as the K6's 0xAB module chunks in XL packets at D/2400; the port's sotto receiver hands each
packet to c/common/mod_rx.c and checks the whole image with c/common/mod_core.c (magic U2M, the
radio's key, a newer serial). Here the WAV goes through the host demodulator into those two files
built for this machine (radios/uv21/sotto/mod_rx_host.c). Needs a C compiler; the WAV test
numpy, scipy and soundfile too.
SPDX-License-Identifier: MIT"""
import os
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from modem import picmod, uv21mod  # noqa: E402

KEY = bytes(range(16))
CODE = b"\x70\x47" * 600          # bx lr: never run here, only checked


@pytest.fixture(scope="module")
def host(tmp_path_factory):
    exe = tmp_path_factory.mktemp("mrx") / "mod_rx_host"
    k6 = os.path.join(ROOT, "c", "k6")
    subprocess.run([os.environ.get("CC", "cc"), "-O1", "-std=c99", "-Wall", "-DSP_LR",
                    "-DMC_KEY=" + ",".join(str(b) for b in KEY), "-I" + os.path.join(ROOT, "c", "fixed"),
                    os.path.join(ROOT, "radios", "uv21", "sotto", "mod_rx_host.c"),
                    os.path.join(ROOT, "c", "common", "mod_rx.c"),
                    os.path.join(ROOT, "c", "common", "mod_core.c"),
                    os.path.join(k6, "sotto_pager.c"), "-o", str(exe)], check=True)

    def feed(packets):
        r = subprocess.run([str(exe)], input="".join(bytes(p).hex() + "\n" for p in packets),
                           capture_output=True, text=True, check=True)
        return r.stdout.splitlines()
    return feed


def done(lines):
    return [ln for ln in lines if ln.startswith("done ")]


def test_the_air_wav_carries_a_module_the_radio_takes(host):
    np = pytest.importorskip("numpy")
    pytest.importorskip("scipy")
    pytest.importorskip("soundfile")
    from modem import fsk
    img = uv21mod.image(CODE, 0, 1234, KEY)
    x, fs = uv21mod.air_audio(img, 7, copies=2)
    got = [bytes(p) for _, p, _, _ in fsk.Demodulator("D", 2400, fsk.FS, 128).demodulate(
        fsk.resample(np.asarray(x, dtype=float), fs, fsk.FS))]
    assert len(got) == 2 * len(uv21mod.air_packets(img, 7)), len(got)
    out = host(got)
    assert done(out) == [f"done bytes={len(uv21mod.air_packets(img, 7)) * 122} check=3 serial=1234"], out
    assert out[-1].startswith("r=2 "), out[-3:]                 # the second copies: already held


def test_a_module_signed_with_another_key_is_refused(host):
    out = host(uv21mod.air_packets(uv21mod.image(CODE, 0, 5, bytes(16)), 1))
    assert done(out) and done(out)[0].endswith("check=-4 serial=0"), out


def test_an_older_serial_is_a_replay(host):
    a, b = uv21mod.image(CODE, 0, 50, KEY), uv21mod.image(CODE, 0, 49, KEY)
    out = done(host(uv21mod.air_packets(a, 1) + uv21mod.air_packets(b, 2)))
    assert [ln.split()[2] for ln in out] == ["check=3", "check=-6"], out


def test_chunks_in_any_order_and_other_packets_pass_by(host):
    from modem import pager
    img = uv21mod.image(CODE, 0, 9, KEY)
    pk = uv21mod.air_packets(img, 3)
    voice = pager._whiten(bytes([0xA9]) + bytes(127))           # a sotto 1200 voice packet
    out = host([pk[3], voice, *reversed(pk)])
    assert out[1].startswith("r=0 "), out                       # not a module chunk
    assert out[0].startswith("r=1 have=1/") and out[2].startswith("r=1 have=2/"), out
    assert done(out) == [f"done bytes={len(pk) * 122} check=3 serial=9"], out


def test_a_bad_crc_is_dropped(host):
    pk = bytearray(uv21mod.air_packets(uv21mod.image(CODE, 0, 9, KEY), 3)[0])
    pk[40] ^= 1
    assert host([pk])[0].startswith("r=-1 "), pk


def test_images_are_mod_cores_and_fit_the_arena():
    img = uv21mod.image(CODE, 4, 77, KEY)
    assert img[:4] == b"U2M\x01" and img[6:8] == b"\x04\x00" and img[8:12] == (77).to_bytes(4, "little")
    assert img[-8:] == picmod.siphash24(KEY, img[:-8]).to_bytes(8, "little")
    with pytest.raises(ValueError):
        uv21mod.image(b"\0" * (uv21mod.ROOM - uv21mod.RAM_MIN), 0, 1, KEY)


def test_serials_keep_growing(tmp_path):
    f = tmp_path / "s"
    assert picmod.next_serial(f, now=100) == 100
    assert picmod.next_serial(f, now=100) == 101
    assert picmod.next_serial(f, now=50) == 102
    assert picmod.next_serial(f, now=500) == 500


class _Port:
    def __init__(self, text):
        self.data, self.sent = text.encode(), b""

    @property
    def in_waiting(self):
        return len(self.data)

    def read(self, n):
        r, self.data = self.data[:n], self.data[n:]
        return r

    def write(self, b):
        self.sent += b


def test_sotto_reads_on_to_the_air_modules_end():
    """uv21mod sotto (the runner's uv21.sotto): after "so ret", a module that came over the air
    runs, so its lines up to "um end" are logged too; without one it returns at "so ret" as before"""
    lines = ("um ok s\r\nso begin hz=1a46cb50 s=005a\r\nso start hz=1a46cb50 cb=1 store=4\r\n"
             "so mod r=1 n=1/11\r\nso mod ok bytes=1342 serial=9\r\nso ret r=00000000 stk=0900\r\n"
             "um run air\r\nhello uv21 rf=4829 ram=2a00\r\num stk=0900\r\num end 00004829\r\nalive surf\r\n")
    out = uv21mod.sotto(_Port(lines), 440_850_000, 90, log=lambda t: None, slack=1)
    assert out[-1] == "um end 00004829" and "um run air" in out and "so mod ok bytes=1342 serial=9" in out
    plain = uv21mod.sotto(_Port("um ok s\r\nso start hz=1 cb=1 store=4\r\nso ret r=00000003\r\num end 1\r\n"),
                          440_850_000, 90, log=lambda t: None, slack=1)
    assert plain[-1].startswith("so ret")
