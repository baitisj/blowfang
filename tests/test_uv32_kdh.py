"""tools/uv21_kdh.py --radio uv32: the UV-32's 120 KB app area through the KDH bootloader (the
UV-21 tests' bootloader model with the UV-32's limit), and its dumper's frames: a pass is the 128 KB
of MCU flash and the SPI flash, the memory outside the flash comes only on --extras, and --reset
sends the dumper's reset last. tests/test_uv32_dumper.py runs the real dumper."""
import argparse
import hashlib
import json
import os
import struct
import sys
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import bench_kplug  # noqa: E402
import uv21_kdh as kdh  # noqa: E402
from test_uv21_kdh import FakeBootloader, FakeConsole, app_image, chunks, frame, ns, unxor_like_the_bootloader  # noqa: E402,F401

APP_MAX = 0x1E000
FLASH = hashlib.sha256(b"f32").digest() * 4096           # 128 KB
SPI = bytes(range(256)) * 512                            # 128 KB, JEDEC capacity 0x11
BANNER = frame("B", 0x080013D0, b"blowfang uv32 dumper 2")
INFO, ROM = bytes(range(0x70)), bytes(0x2FA0)


def flash(tmp_path, img, radio, **kw):
    p = tmp_path / "img.bin"
    p.write_bytes(img)
    a = ns(tmp_path, image=str(p), sha256=hashlib.sha256(img).hexdigest(), radio="uv32", **kw)
    if "identity" not in kw and "recovery" not in kw:    # the radio said who it is, just now
        a.identity = identity(tmp_path)
    return kdh.cmd_flash(a, port=radio, log=lambda s: None)


def identity(tmp_path, **kw):
    d = dict(step="identify", radio="uv32", ok=True, how="image", said="blowfang uv32 bringup 1",
             port=os.path.realpath("fake"), hub=None, at=time.time())
    d.update(kw)
    p = tmp_path / "identity-uv32.json"
    p.write_text(json.dumps(d))
    return str(p)


def test_the_whole_120_kb_app_area_lands_decrypted(tmp_path):
    img = app_image(APP_MAX)
    r = FakeBootloader(limit=APP_MAX)
    assert flash(tmp_path, img, r) == 0
    assert bytes(r.app) == img and r.count == 120 and r.ended
    assert r.cmds == [0x01, 0x04] + [0x03] * 120 + [0x45]


def test_one_page_costs_exactly_page_0(tmp_path):
    img = app_image(983)
    r = FakeBootloader(limit=APP_MAX)
    assert flash(tmp_path, img, r) == 0
    assert bytes(r.app[:0x400]) == img + b"\xFF" * (0x400 - len(img))
    assert bytes(r.app[0x400:]) == r.stock[0x400:]


def test_the_app_area_is_the_radios_own():
    big = app_image(0xF001)                              # past the UV-21's 60 KB
    with pytest.raises(ValueError):
        kdh.packages(big)
    assert kdh.packages(big, "uv32")[0] == 61
    with pytest.raises(ValueError):
        kdh.packages(app_image(APP_MAX + 1), "uv32")
    with pytest.raises(ValueError):                      # the loader's own RAM test: 0x2000xxxx or 0x2001xxxx
        kdh.packages(struct.pack("<II", 0x20008000, 0x08001101) + bytes(1016), "uv32")


def taste(chip=True):
    if chip:
        return frame("T", 3 | 0x114020 << 8, SPI[:256])
    return frame("T", 3 | 0xFFFFFF << 8, b"\xFF" * 256) + frame("T", 0x13 | 0xFFFFFF << 8, b"\xFF" * 256)


def one_pass(n, flash_=FLASH):
    return chunks("F", 0x08000000, flash_) + taste() + frame("J", 0x114020) + chunks("S", 0, SPI) + frame("E", n)


class FakeDumper32:
    """the UV-32 dumper's replies: at boot the banner and a taste; a taste per 'T', a pass per 'D',
    the extras per 'X' (extras=False: it stops in the first read, as on a chip without those
    addresses), nothing after 'R'"""

    def __init__(self, boot=None, chip=True, extras=True, flaky=None):
        self.out = bytearray(BANNER + taste(chip) + frame("E", 0) if boot is None else boot)
        self.n, self.chip, self.extras, self.flaky, self.writes = 0, chip, extras, flaky, []

    def write(self, b):
        self.writes.append(bytes(b))
        if b == b"T":
            self.out += taste(self.chip) + frame("E", 0)
        if b == b"D":
            self.n += 1
            self.out += one_pass(self.n, FLASH if self.flaky != self.n else FLASH[:-1] + b"!")
        if b == b"X" and self.extras:
            self.out += frame("X", 0x1FFFF7A0, INFO) + chunks("X", 0x1FFFC800, ROM) + frame("x", 2)

    def read(self, n, timeout=None, gap=None):
        r, self.out = bytes(self.out[:n]), self.out[n:]
        return r

    def close(self):
        pass


def dump_args(tmp_path, **kw):
    return ns(tmp_path, private=str(tmp_path / "priv"), passes=2, timeout_s=60.0, radio="uv32", **kw)


def summary(tmp_path):
    return json.load(open(tmp_path / "run" / "summary.json"))


def test_dump_asks_for_two_full_passes_and_nothing_else(tmp_path):
    r = FakeDumper32()
    assert kdh.cmd_dump(dump_args(tmp_path), port=r, log=lambda s: None) == 0
    assert r.writes == [b"D", b"D"]                      # the boot taste answered: no 'T', no 'X', no 'R'
    s = summary(tmp_path)
    assert s["complete"] and s["radio"] == "uv32" and s["passes"] == 2 and s["flash_kb"] == 128
    assert set(s["pieces"]) == {"flash", "spi"} and "sha256" not in s["pieces"]["spi"]
    assert s["taste"] == [{"mode": 3, "jedec": "20 40 11", "answered": True, "all_ff": False, "all_00": False}]
    assert not s["reset_sent"] and "extras" not in s
    assert (tmp_path / "priv" / "flash.bin").read_bytes() == FLASH
    assert (tmp_path / "priv" / "spi.bin").read_bytes() == SPI
    assert sorted(os.listdir(tmp_path / "priv")) == ["flash.bin", "raw.bin", "spi.bin", "taste-mode3.bin"]


def test_extras_come_after_the_passes_and_the_reset_last(tmp_path):
    r = FakeDumper32()
    assert kdh.cmd_dump(dump_args(tmp_path, extras=True, reset=True), port=r, log=lambda s: None) == 0
    assert r.writes == [b"D", b"D", b"X", b"R"]
    s = summary(tmp_path)
    assert s["complete"] and s["extras_done"] and s["reset_sent"]
    assert s["extras"] == [{"addr": "0x1fffc800", "bytes": 0x2FA0}, {"addr": "0x1ffff7a0", "bytes": 0x70}]
    assert (tmp_path / "priv" / "extra-1ffff7a0.bin").read_bytes() == INFO
    assert (tmp_path / "priv" / "extra-1fffc800.bin").read_bytes() == ROM
    run = b"".join(open(tmp_path / "run" / f, "rb").read() for f in os.listdir(tmp_path / "run"))
    assert INFO.hex().encode() not in run and INFO not in run        # the unique ID stays private


def test_a_dumper_that_stops_in_the_extras_loses_nothing(tmp_path, monkeypatch):
    monkeypatch.setattr(kdh, "EXTRAS_S", 0.05)
    r = FakeDumper32(extras=False)
    assert kdh.cmd_dump(dump_args(tmp_path, extras=True), port=r, log=lambda s: None) == 0
    s = summary(tmp_path)
    assert s["complete"] and s["extras"] == [] and s["extras_done"] is False
    assert (tmp_path / "priv" / "flash.bin").read_bytes() == FLASH


def test_no_chip_ends_the_dump_before_any_pass(tmp_path):
    r = FakeDumper32(chip=False)
    assert kdh.cmd_dump(dump_args(tmp_path, extras=True, reset=True), port=r, log=lambda s: None) == 4
    assert r.writes == []                                # no pass, no extras, and no reset either
    assert [t["mode"] for t in summary(tmp_path)["taste"]] == [3, 0x13]


def test_passes_that_disagree_are_not_complete(tmp_path):
    a = dump_args(tmp_path, extras=True)
    assert kdh.cmd_dump(a, port=FakeDumper32(flaky=2), log=lambda s: None) == 3
    s = summary(tmp_path)
    assert not s["complete"] and s["flash_pages_differ"] == ["0x1fc00"]


def test_a_capture_with_no_banner_takes_the_radio_it_is_told(tmp_path):
    raw = one_pass(1) + one_pass(2)
    frames, bad = kdh.parse_frames(raw)
    assert kdh.summary(kdh.assemble(frames, "uv32"), bad)["complete"]
    assert not kdh.assemble(frames)["passes"]            # read as a UV-21 dump, nothing is complete
    r = FakeDumper32(boot=b"")                           # joined late: no banner, no boot taste
    assert kdh.cmd_dump(dump_args(tmp_path), port=r, log=lambda s: None) == 0
    assert r.writes == [b"T", b"D", b"D"]


def test_the_uv21s_dumps_read_as_before(tmp_path):
    import test_uv21_kdh as t21
    r = t21.FakeDumper(boot=frame("B", 0, b"blowfang uv21 dumper 2") + t21.taste() + frame("E", 0))
    a = ns(tmp_path, private=str(tmp_path / "priv"), passes=2, timeout_s=60.0, radio="uv32", extras=True, reset=True)
    assert kdh.cmd_dump(a, port=r, log=lambda s: None) == 0          # its banner wins over --radio
    assert r.writes == [b"D", b"D"]                      # and it is never sent 'X' or 'R'
    assert summary(tmp_path)["radio"] == "uv21"


def test_the_console_knows_the_uv32_bring_up_banner(tmp_path):
    port = FakeConsole()
    port.pending = b"blowfang uv32 bringup 1\r\nreport board=uv32 build=abc\r\nrf id=4829\r\n"
    a = argparse.Namespace(out=str(tmp_path), send="", seconds=0.1, listen_s=0.1)
    assert kdh.cmd_console(a, port=port, log=lambda *_: None) == 0
    assert json.loads((tmp_path / "console.json").read_text())["banner"] == "blowfang uv32 bringup 1"


# ---- the radio says who it is before a flash ----

class Line:
    """a radio on the cable: said at once (heard), and what it answers to each write"""

    def __init__(self, heard=b"", answers=None, cps=None, model=b"UV32    +L00000"):
        self.pending, self.answers, self.cps, self.model = bytearray(heard), answers or {}, cps, model
        self.sent = []

    def write(self, b):
        self.sent.append(bytes(b))
        if b in self.answers:
            self.pending += self.answers[b]
        elif self.cps and b == bench_kplug.IDENTS[self.cps]:
            self.pending += b"\x06"
        elif self.cps and b == b"F":
            self.pending += bytes(16)
        elif self.cps and b == b"M":
            self.pending += self.model
        elif self.cps and b == bench_kplug.SEND_MAGIC:
            self.pending += b"\x06"

    def read(self, n, timeout=None, gap=None):
        out = bytes(self.pending[:n])
        del self.pending[:n]
        return out

    def drain(self, seconds):
        return self.read(1 << 16)

    def close(self):
        pass


def identify(tmp_path, line, radio="uv32", **kw):
    a = ns(tmp_path, radio=radio, **kw)
    rc = kdh.cmd_identify(a, port=line, log=lambda s: None, hub=lambda p: "hub-2.1")
    return rc, json.loads((tmp_path / "run" / f"identity-{radio}.json").read_text())


def test_the_bring_up_image_says_it_is_a_uv32(tmp_path):
    line = Line(answers={b"?": b"blowfang uv32 bringup 1 build abc: ? help\r\n"})
    rc, d = identify(tmp_path, line)
    assert rc == 0 and d["ok"] and d["how"] == "image" and d["said"] == "blowfang uv32 bringup 1"
    assert line.sent == [b"?"], "one question, and no CPS handshake after the answer"
    assert d["port"] == os.path.realpath("fake") and d["hub"] == "hub-2.1" and d["at"]


def test_the_dumper_says_it_in_its_banner_frame(tmp_path):
    line = Line(answers={b"T": frame("B", 0x080013C0, b"blowfang uv32 dumper 2") + frame("E", 0, b"")})
    rc, d = identify(tmp_path, line)
    assert rc == 0 and d["said"] == "blowfang uv32 dumper 2" and line.sent == [b"?", b"T"]


def test_the_stock_firmware_says_it_by_its_cps_handshake(tmp_path):
    line = Line(cps="color")
    rc, d = identify(tmp_path, line)
    assert rc == 0 and d["how"] == "stock" and "UV32" in d["said"]
    assert line.sent[:2] == [b"?", b"T"] and line.sent[2] == bench_kplug.IDENTS["color"]
    assert not any(w[:1] == b"W" for w in line.sent[2:]), "reads only"


def test_another_radio_is_refused_however_it_answers(tmp_path):
    for line in (Line(answers={b"?": b"blowfang uv21 bringup 3 build abc\r\n"}),      # its image
                 Line(heard=b"blowfang uv21 bringup 3\r\n"),
                 Line(cps="color", model=b"5RMINI  +L00000"),                         # a stock Mini
                 Line(cps="normal", model=b"UV21    +L00000"),                        # a stock UV-21: no answer
                 Line()):                                                             # nothing there
        rc, d = identify(tmp_path, line)
        assert rc == 6 and not d["ok"] and d["at"] is None, d


def test_nothing_is_sent_to_a_talker_it_cannot_place(tmp_path):
    line = Line(heard=b"alive sotto s=0012 batt=7900\r\n")
    rc, d = identify(tmp_path, line)
    assert rc == 6 and line.sent == [] and "something else" in d["how"]
    line = Line(heard=b"K6 CFG build=abc\r\n")
    rc, d = identify(tmp_path, line)
    assert rc == 4 and line.sent == []


def test_no_uv32_flash_without_a_fresh_identity_for_this_port(tmp_path):
    img = app_image(3 * 1024)
    for bad in (None, str(tmp_path / "missing.json"), identity(tmp_path, ok=False, how="nothing answered"),
                identity(tmp_path, radio="uv21"), identity(tmp_path, port="/dev/other"),
                identity(tmp_path, at=time.time() - kdh.IDENTITY_MAX_S - 5),
                identity(tmp_path, at=time.time() + 600)):
        radio = FakeBootloader(limit=0x1E000)
        assert flash(tmp_path, img, radio, identity=bad) == 6
        assert radio.cmds == [] and bytes(radio.app) == radio.stock, "refused before a byte went out"
    radio = FakeBootloader(limit=0x1E000)
    assert flash(tmp_path, img, radio, identity=identity(tmp_path)) == 0


def test_a_recovery_flash_needs_a_reason_and_an_earlier_identity_on_that_hub_port(tmp_path, monkeypatch):
    img = app_image(3 * 1024)
    state = tmp_path / "state" / "identity.json"
    radio = FakeBootloader(limit=0x1E000)
    assert flash(tmp_path, img, radio, recovery="stuck in its bootloader", state=str(state)) == 6
    assert radio.cmds == []
    rc, _ = identify(tmp_path, Line(cps="color"), state=str(state))        # confirmed once, on hub-2.1
    assert rc == 0 and json.loads(state.read_text())["uv32"]["hub"] == "hub-2.1"
    monkeypatch.setattr(kdh, "hub_of", lambda p: "hub-2.4")                # the cable moved
    assert flash(tmp_path, img, FakeBootloader(limit=0x1E000), recovery="stuck", state=str(state)) == 6
    monkeypatch.setattr(kdh, "hub_of", lambda p: "hub-2.1")
    radio = FakeBootloader(limit=0x1E000)
    assert flash(tmp_path, img, radio, recovery="stuck in its bootloader", state=str(state)) == 0
    assert bytes(radio.app[:len(img)]) == img


def test_the_uv21_flashes_as_before(tmp_path):
    img = app_image(3 * 1024)
    p = tmp_path / "uv21.bin"
    p.write_bytes(img)
    a = ns(tmp_path, image=str(p), sha256=hashlib.sha256(img).hexdigest())
    assert kdh.cmd_flash(a, port=FakeBootloader(), log=lambda s: None) == 0
