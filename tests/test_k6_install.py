"""tools/k6_install.py against an emulated radio: the cable session's frames (cps::run_cable_session
in the Aura patch) answered by the real module loader and SPI library (c/k6/kl_host, test key
00..0f, an emulated SPI flash), and the stock bootloader's UPDATE protocol. Checks that a
bundle loads into the right slots signed with the owner's key, that a wrong key stops before
anything is written, that pages for another image are skipped, that lost or damaged answers are
sent again, that an image is keyed before it is flashed, and that a keyed image is never bundled.
Needs make -C c/k6 kl_host.
SPDX-License-Identifier: MIT"""
import json
import os
import struct
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.path.join(ROOT, "c", "k6", "kl_host")
sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import k6_install as ki  # noqa: E402
from modem import k6mod  # noqa: E402

KEY = bytes(range(16))
BUILD_ID = bytes.fromhex("0123456789abcdef")
pytestmark = pytest.mark.skipif(not os.path.exists(HOST), reason="needs make -C c/k6 kl_host")


class Radio:
    """A serial port with an emulated K6 behind it: the cable session (kl_host for the loader
    and the SPI flash), then the bootloader for a moment after each restart"""

    def __init__(self, build_id=BUILD_ID, drop=(), mangle=(), chatter=True, protocol=1):
        self.kl = subprocess.Popen([HOST], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.out = b""
        self.inb = b""
        self.state = "app"
        self.build_id = build_id
        self.drop, self.mangle = list(drop), list(mangle)    # answers to lose / damage, by count
        self.answers = 0
        self.chatter = chatter
        self.flashed = None
        self.flashes = []
        self.boot = {}
        self.restarts = 0
        self.spi = {}                                        # reads outside the library: addr -> 64 B
        self.formatted = False
        self.later = b""
        self.unread = set()                                  # library slots whose reads it refuses
        self.protocol = protocol
        self.armed = False                                   # the last chunk armed a module (kl_host)
        self.ran = []                                        # modules run from the cable: their serials
        self.after_run = b""                                 # what the PC wrote once a module ran

    def kl_cmd(self, line):
        self.kl.stdin.write(line + "\n")
        return self.kl.stdout.readline().strip()

    def close(self):
        pass                                                 # the tool closes its port; kl_host stays

    def shutdown(self):
        """kl_host's last lines: erases= progs= and any RULE it saw broken"""
        out, _ = self.kl.communicate("")
        return out

    def reset_input_buffer(self):
        self.out = b""

    def read(self, n):
        if not self.out and self.later:
            self.out, self.later = self.later, b""           # a restarted image's first lines
        b, self.out = self.out[:n], self.out[n:]
        return b

    def write(self, b):
        if self.state == "running":
            self.after_run += bytes(b)                       # on the PTT line: never
        self.inb += bytes(b)
        self._run()
        return len(b)

    def _answer(self, cmd, addr, data):
        self.answers += 1
        f = ki.cps_frame(cmd, addr, data)
        if self.answers in self.drop:
            return
        if self.answers in self.mangle:
            f = f[:-1] + bytes([f[-1] ^ 0xFF])
        self.out += f

    def _run(self):
        if self.state == "gate":                             # Aura's FORMAT FLASH? screen: its dump session
            i = self.inb.find(ki.AURA_HANDSHAKE)
            if i >= 0:
                self.inb = self.inb[i + len(ki.AURA_HANDSHAKE):]
                self.out += bytes([ki.ACK])
                self.state = "dump"
            else:
                self.inb = self.inb[-16:]
        if self.state == "dump":
            self._cable()
        if self.state in ("stock", "lean"):
            self.inb = b""                                   # nothing listens
        if self.state == "app":
            i = self.inb.find(ki.CABLE_HANDSHAKE)
            if i >= 0:
                self.inb = self.inb[i + len(ki.CABLE_HANDSHAKE):]
                self.out += b"K6 CABLE on\r\n" + bytes([ki.ACK])
                self.state = "cable"
            else:
                self.inb = self.inb[-16:]
        if self.state == "cable":
            self._cable()
        if self.state == "boot":
            self._boot()

    def _cable(self):
        while True:
            i = self.inb.find(bytes([ki.CPS_HEADER]))
            if i < 0 or len(self.inb) - i < 6:
                return
            n = struct.unpack(">H", self.inb[i + 4:i + 6])[0]
            if len(self.inb) - i < 8 + n:
                return
            f, self.inb = self.inb[i:i + 8 + n], self.inb[i + 8 + n:]
            cmd, addr = f[1], struct.unpack(">H", f[2:4])[0]
            data = f[6:6 + n]
            if ki.crc16_xmodem(f[1:6 + n]) != struct.unpack(">H", f[6 + n:])[0]:
                self._answer(ki.CMD_ERROR, addr, bytes([ki.ERR_BAD_CRC]))
            elif self.state == "dump" and cmd not in (ki.CMD_READ, ki.CMD_END):
                self._answer(ki.CMD_ERROR, addr, bytes([3]))
            elif cmd == ki.CMD_INFO:
                self._answer(cmd, addr, b"BLWF" + bytes([self.protocol, 32]) + struct.pack("<H", 11776) + self.build_id)
            elif cmd == ki.CMD_CHUNK:
                w = dict(kv.split("=") for kv in self.kl_cmd("pkt " + data.hex()).split())
                r, put = int(w["r"]), int(w.get("install", 0))
                # cps: a library image's install leaves nothing armed (km_reset)
                self.armed = w["armed"] == "1" and "install" not in w and (r == 3 or self.armed)
                self.last_chunk = data
                if self.chatter and "install" in w:
                    self.out += f"K6 LIB put slot=? r={put}\r\n".encode()
                self._answer(cmd, addr, struct.pack("<bBBBi", r, 0, 0, 0, put))
            elif cmd == ki.CMD_READ and (addr * 64 - ki.LIB_BASE) // ki.LIB_SLOT in self.unread:
                self._answer(ki.CMD_ERROR, addr, b"\x05")
            elif cmd == ki.CMD_READ:
                d = self.spi.get(addr * 64) or bytes.fromhex(self.kl_cmd(f"dump {addr * 64:x}"))
                self._answer(cmd, addr, d)
            elif cmd == ki.CMD_RUN and self.protocol >= 2 and self.state == "cable":
                go = self.armed
                self._answer(cmd, addr, bytes([go]))
                if go:
                    d = bytes(a ^ b for a, b in zip(self.last_chunk, PN9))
                    self.ran.append(d)
                    self.out += (b"K6 CABLE run\r\nK6 MOD run serial=1 code=2 B at 0x20001234 stack=900 B\r\n"
                                 b"K6 MOD say hello\r\nK6 MOD ret=7 (0x7) in 3 ms stack_free=880 B\r\n")
                    self.state = "running"
                    return
            elif cmd == ki.CMD_END and self.state == "dump":
                self._answer(cmd, addr, b"")
                self.state = "gate"
                return
            elif cmd == ki.CMD_END:
                self._answer(cmd, addr, b"")
                self.out += b"K6 CABLE end\r\n"
                self.state, self.restarts = "boot", self.restarts + 1
                return

    def _boot(self):
        while True:
            i = self.inb.find(b"\xaa")
            if i < 0 or len(self.inb) - i < 5:
                return
            n = self.inb[i + 3] << 8 | self.inb[i + 4]
            if len(self.inb) - i < 8 + n:
                return
            f, self.inb = self.inb[i:i + 8 + n], self.inb[i + 8 + n:]
            assert ki.crc16_xmodem(f[1:5 + n]) == (f[5 + n] << 8 | f[6 + n]) and f[-1] == 0xEF
            cmd, arg, data = f[1], f[2], f[5:5 + n]
            if cmd == 0x42:
                self.out += ki.boot_frame(0x42)
                continue
            if cmd == ki.BOOT_HELLO:
                assert data == b"BOOTLOADER"
            elif cmd == ki.BOOT_COUNT:
                self.boot = {"n": data[0]}
            elif cmd == ki.BOOT_DATA:
                assert len(data) == ki.BOOT_PACKAGE
                self.boot[arg] = data
            elif cmd == ki.BOOT_END:
                self.flashed = b"".join(self.boot[k] for k in range(self.boot["n"]))
                self.flashes.append(self.flashed)
                self.state = "app"
                if b"CBI-IMAGE" in self.flashed:             # the codebook installer's first boot
                    self.state = "lean" if self.formatted else "gate"
                    if self.formatted:
                        self.later += b"K6 CB r=2 mode=2 crc=d5856ecd ms=566.4\r\n"
                        self.spi[0x100000] = b"K6CB".ljust(64, b"\0")
                elif b"VLRI-IMAGE" in self.flashed:
                    self.state = "lean"
                    self.later += b"K6 VLR r=2 crc=0 ms=1.0\r\n"
                    self.spi[0x108000] = b"K6VL".ljust(64, b"\0")
            self.out += ki.boot_frame(cmd, ki.ACK)


PN9 = None


def _pn9():
    from modem import pager
    return pager._whiten(bytes(64))


def code_named(name, n, seed):
    import random
    body = bytes(random.Random(seed).randrange(256) for _ in range(n))
    return k6mod.NAME_MAGIC + name.encode().ljust(k6mod.NAME_LEN, b"\0") + body


@pytest.fixture
def out_dir(tmp_path):
    """build.sh's out/ as far as a bundle needs it: an unkeyed image holding its build ID, four
    pages linked for it, a help deck, and two modules (made-up code, real names and levels)"""
    d = tmp_path / "out"
    d.mkdir()
    img = b"\x00" * 1000 + k6mod.PLACEHOLDER + b"\x11" * 500 + BUILD_ID + b"\x22" * 3000
    (d / "aura-voice-explore.bin").write_bytes(img)
    for i, page in enumerate(("table", "sweep", "listen", "edit")):
        (d / f"page-{page}.bin").write_bytes(bytes([0x4B, 0x50, i + 1, 8]) + bytes(range(256)) * (2 + i) + BUILD_ID)
    (d / "cards-core.bin").write_bytes(b"K6HC" + bytes(range(256)) * 9)
    (d / "mod-surf.bin").write_bytes(code_named("SURF", 3000, 1))
    (d / "mod-gw.bin").write_bytes(code_named("GROUNDWAVE", 11747 - 16, 2))   # gw's size: 203 L chunks
    (d / "build-id.txt").write_text("abc1234-20261114T1300Z\n")
    mods = tmp_path / "mods.txt"
    mods.write_text("# test set\n0 surf\n7 gw\n")
    return d, mods


@pytest.fixture
def bundle(out_dir, tmp_path):
    d, mods = out_dir
    b = tmp_path / "bundle"
    assert ki.main(["bundle", str(d), "-o", str(b), "--modules", str(mods)], log=lambda *x, **k: None) == 0
    return b


@pytest.fixture
def keyfile(tmp_path):
    k = tmp_path / "k6-mod.key"
    k.write_text(KEY.hex() + "\n")
    return k


def run(argv, radio, monkeypatch, answers=()):
    lines = []
    monkeypatch.setattr(ki, "open_port", lambda a: radio)
    it = iter(answers)
    r = ki.main(argv, log=lambda *x, **k: lines.append(" ".join(map(str, x))), ask=lambda q: next(it, ""))
    return r, "\n".join(lines)


def slot_info(radio, n):
    return dict(kv.split("=") for kv in radio.kl_cmd(f"info {n}").split())


def test_frames_match_aura():
    # Aura's cps::frame::encode: A6, cmd, addr BE, len BE, data, CRC-16/XMODEM over cmd..data BE
    f = ki.cps_frame(0x44, 0x0102, b"")
    assert f[:6] == bytes([0xA6, 0x44, 0x01, 0x02, 0x00, 0x00])
    assert struct.unpack(">H", f[6:])[0] == ki.crc16_xmodem(f[1:6])
    assert ki.crc16_xmodem(b"123456789") == 0x31C3


def test_bundle(bundle):
    m = json.load(open(bundle / "manifest.json"))
    assert m["build_id"] == BUILD_ID.hex()
    slots = {e["slot"]: e for e in m["library"]}
    assert sorted(slots) == [0, 7, 9, 10, 11, 12, 13]
    assert slots[0]["name"] == "SURF" and slots[0]["level"] == k6mod.source_level(os.path.join(ROOT, "c/k6/mod/surf.c"))
    assert slots[9]["kind"] == "page" and slots[13]["kind"] == "cards"
    assert (bundle / "NOTICE.txt").exists()
    assert not m["codebook_images"]


def test_bundle_refuses_a_keyed_image(out_dir, tmp_path):
    d, mods = out_dir
    img = (d / "aura-voice-explore.bin").read_bytes()
    (d / "aura-voice-explore.bin").write_bytes(k6mod.key_image(img, KEY))
    lines = []
    assert ki.main(["bundle", str(d), "-o", str(tmp_path / "b"), "--modules", str(mods)],
                   log=lambda *x, **k: lines.append(str(x))) == 1
    assert "never a keyed one" in "".join(lines)


def test_load(bundle, keyfile, monkeypatch):
    radio = Radio()
    r, log = run(["--key-file", str(keyfile), "load", str(bundle), "--verify"], radio, monkeypatch)
    assert r == 0, log
    # pages and modules stay packed in their slots (flag 8), the deck unpacked on arrival
    for slot, flags, name in ((9, 11, ""), (10, 11, ""), (13, 5, ""), (0, 9, "SURF"), (7, 9, "GROUNDWAVE")):
        i = slot_info(radio, slot)
        assert i["r"] == "0" and int(i["flags"]) == flags, (slot, i)
        assert bytes.fromhex(i["name"]).decode() == name
    assert slot_info(radio, 1) == {"r": "-1"}
    # the pages first, then the deck, then the modules (EXPLORE can start as soon as possible)
    order = [ln.split()[1] for ln in log.splitlines() if ln.strip().startswith("slot ")]
    assert order == ["9", "10", "11", "12", "13", "0", "7"]
    assert "K6: K6 LIB put" in log                           # the radio's lines between frames
    tail = radio.shutdown()
    assert "RULE" not in tail and "erases=" in tail


def test_wrong_key_writes_nothing(bundle, tmp_path, monkeypatch):
    k = tmp_path / "other.key"
    k.write_text("ff" * 16 + "\n")
    radio = Radio()
    r, log = run(["--key-file", str(k), "load", str(bundle)], radio, monkeypatch)
    assert r == 1 and "another key" in log
    for slot in (0, 7, 9, 13):
        assert slot_info(radio, slot) == {"r": "-1"}
    radio.shutdown()


def test_pages_for_another_image_are_skipped(bundle, keyfile, monkeypatch):
    radio = Radio(build_id=bytes(8))
    r, log = run(["--key-file", str(keyfile), "load", str(bundle)], radio, monkeypatch)
    assert r == 0 and "skipping EXPLORE's pages" in log
    assert slot_info(radio, 9) == {"r": "-1"}
    assert slot_info(radio, 0)["r"] == "0" and slot_info(radio, 13)["r"] == "0"
    radio.shutdown()


def test_lost_and_damaged_answers_are_sent_again(bundle, keyfile, monkeypatch):
    monkeypatch.setattr(ki, "TIMEOUT", 0.3)
    radio = Radio(drop=(5, 40), mangle=(9, 77))
    r, log = run(["--key-file", str(keyfile), "load", str(bundle), "--only", "0,13", "--verify"], radio, monkeypatch)
    assert r == 0, log
    assert slot_info(radio, 0)["r"] == "0" and slot_info(radio, 13)["r"] == "0"
    radio.shutdown()


def test_lost_answer_to_the_last_chunk(bundle, keyfile, monkeypatch):
    """the install happened but its answer was lost: the resent last chunk starts a transfer of
    its own, and the slot read back shows the install is good"""
    monkeypatch.setattr(ki, "TIMEOUT", 0.3)
    code = (bundle / "mod-surf.bin").read_bytes()
    surf = len(k6mod.image(code, k6mod.bin_entry(code), 1, bytes(16), lib=0, lz4=True))   # sent packed
    chunks = -(-surf // 58)
    radio = Radio(drop=(2 + 32 + chunks,))   # info, the key probe (1 chunk), the 32 slots, then surf's chunks
    r, log = run(["--key-file", str(keyfile), "load", str(bundle), "--only", "0"], radio, monkeypatch)
    assert r == 0, log
    assert slot_info(radio, 0)["r"] == "0"
    # the last chunk went twice, then the slot was read back (the packed image, 64 B a read), then end
    assert radio.answers == 2 + 32 + chunks + 1 + -(-surf // 64) + 1
    radio.shutdown()


def test_flash_over_the_cable(bundle, keyfile, monkeypatch):
    radio = Radio()
    img = (bundle / "aura-voice-explore.bin").read_bytes()
    r, log = run(["--key-file", str(keyfile), "flash", str(bundle / "aura-voice-explore.bin"),
                  "--boot-s", "0"], radio, monkeypatch)
    assert r == 0, log
    assert radio.restarts == 1
    want = k6mod.key_image(img, KEY)
    assert radio.flashed[:len(want)] == want and not any(radio.flashed[len(want):])
    assert k6mod.PLACEHOLDER not in radio.flashed and KEY in radio.flashed
    radio.shutdown()


def test_flash_prints_the_first_boot(bundle, keyfile, monkeypatch):
    """the new image's first lines come out right after END, before any logger opened after the
    tool could catch them (a boot trace's K6 BT markers): flash prints them"""
    radio = Radio()
    boot = radio._boot

    def booted():
        n = len(radio.flashes)
        boot()
        if len(radio.flashes) > n:
            radio.out += b"\r\nK6 BT 00000001 20005e30 00010007\r\nK6 ARENA bytes=16432\r\n"
    radio._boot = booted
    r, log = run(["--key-file", str(keyfile), "flash", str(bundle / "aura-voice-explore.bin"), "--boot-s", "0.5"],
                 radio, monkeypatch)
    assert r == 0, log
    assert radio.restarts == 1 and len(radio.flashes) == 1
    assert "K6 BT 00000001 20005e30 00010007" in log and "K6 ARENA bytes=16432" in log
    radio.shutdown()


@pytest.mark.parametrize("start", ["stock", "fresh"])
def test_install_on_a_new_radio(start, out_dir, keyfile, tmp_path, monkeypatch):
    """stock firmware (or blowfang with --fresh): the two codebook installers and the core image,
    each caught as the owner switches the radio on, the backup at the first boot's FORMAT FLASH?,
    then the library"""
    d, mods = out_dir
    (d / "aura-pager-cbi.bin").write_bytes(b"CBI-IMAGE" + k6mod.PLACEHOLDER + bytes(2000))
    (d / "aura-pager-vlri.bin").write_bytes(b"VLRI-IMAGE" + k6mod.PLACEHOLDER + bytes(2000))
    b = tmp_path / "bundle"
    assert ki.main(["bundle", str(d), "-o", str(b), "--modules", str(mods)], log=lambda *x, **k: None) == 0
    monkeypatch.setattr(ki, "CHIP_BYTES", 0x10000)
    monkeypatch.setattr(ki.time, "sleep", lambda t: None)
    monkeypatch.setenv("HOME", str(tmp_path))
    radio = Radio()
    if start == "stock":
        radio.state = "stock"
    asked = []

    def ask(q):
        asked.append(q)
        if "switch it ON" in q:
            radio.state, radio.inb = "boot", b""
        if "press MENU" in q:
            radio.formatted = True
            radio.state = "lean"
            radio.out += b"K6 CB r=2 mode=2 crc=d5856ecd ms=566.4\r\n"
            radio.spi[0x100000] = b"K6CB".ljust(64, b"\0")
            radio.spi[0xB000] = b"AURA".ljust(64, b"\xff")
        return "YES" if "YES" in q else ""

    monkeypatch.setattr(ki, "open_port", lambda a: radio)
    lines = []
    extra = ["--fresh"] if start == "fresh" else []
    r = ki.main(["--key-file", str(keyfile), "install", str(b), "--boot-s", "0"] + extra,
                log=lambda *x, **k: lines.append(" ".join(map(str, x))), ask=ask)
    log = "\n".join(lines)
    assert r == 0, log
    assert [f[:4] for f in radio.flashes] == [b"CBI-", b"VLRI", b"\0\0\0\0"]
    assert all(KEY in f and k6mod.PLACEHOLDER not in f for f in radio.flashes)
    assert sum("switch it ON" in q for q in asked) == 3 and any("press MENU" in q for q in asked)
    backups = os.listdir(tmp_path / "blowfang-backups")
    assert len(backups) == 1 and os.path.getsize(tmp_path / "blowfang-backups" / backups[0]) == 0x10000
    assert slot_info(radio, 9)["r"] == "0" and slot_info(radio, 7)["r"] == "0"
    assert radio.restarts == 1                               # the session's end: into EXPLORE
    radio.shutdown()


@pytest.mark.parametrize("why", ["have one", "--no-backup"])
def test_update_needs_no_hands(why, bundle, keyfile, tmp_path, monkeypatch):
    monkeypatch.setattr(ki.time, "sleep", lambda t: None)
    monkeypatch.setenv("HOME", str(tmp_path))
    if why == "have one":
        (tmp_path / "blowfang-backups").mkdir()
        (tmp_path / "blowfang-backups" / "k6-spiflash-20261114T0000Z.bin").write_bytes(b"")
    radio = Radio()
    radio.spi[0x100000] = b"K6CB".ljust(64, b"\0")
    radio.spi[0x108000] = b"K6VL".ljust(64, b"\0")
    radio.spi[0xB000] = b"AURA".ljust(64, b"\xff")
    asked = []
    monkeypatch.setattr(ki, "open_port", lambda a: radio)
    lines = []
    extra = ["--no-backup"] if why == "--no-backup" else []
    r = ki.main(["--key-file", str(keyfile), "install", str(bundle), "--boot-s", "0"] + extra,
                log=lambda *x, **k: lines.append(" ".join(map(str, x))), ask=lambda q: asked.append(q) or "")
    log = "\n".join(lines)
    assert r == 0, log
    assert ("No backup (--no-backup)" in log) == (why == "--no-backup")
    assert ("A backup is there already" in log) == (why == "have one")
    assert (tmp_path / "blowfang-backups").exists() == (why == "have one")
    assert not asked and len(radio.flashes) == 1 and radio.restarts == 2
    assert slot_info(radio, 10)["r"] == "0"
    radio.shutdown()


def test_update_refuses_an_unformatted_radio(bundle, keyfile, tmp_path, monkeypatch):
    """The core image has no FORMAT FLASH? screen (only the codebook installers do): a radio with
    blowfang's codebooks but no first-boot marker is sent to --fresh, and nothing is flashed"""
    monkeypatch.setattr(ki.time, "sleep", lambda t: None)
    monkeypatch.setenv("HOME", str(tmp_path))
    radio = Radio()
    radio.spi[0x100000] = b"K6CB".ljust(64, b"\0")
    radio.spi[0x108000] = b"K6VL".ljust(64, b"\0")
    radio.spi[0xB000] = b"\xff" * 64
    monkeypatch.setattr(ki, "open_port", lambda a: radio)
    lines = []
    r = ki.main(["--key-file", str(keyfile), "install", str(bundle), "--boot-s", "0", "--no-backup"],
                log=lambda *x, **k: lines.append(" ".join(map(str, x))), ask=lambda q: "")
    log = "\n".join(lines)
    assert r == 1 and "first-boot format" in log and "--fresh" in log, log
    assert radio.flashes == []
    radio.shutdown()


def test_backup(keyfile, tmp_path, monkeypatch):
    monkeypatch.setattr(ki, "CHIP_BYTES", 0x20000)
    radio = Radio()
    radio.kl_cmd("flip 0f010")                               # something to find in the calibration sector
    out = tmp_path / "backup.bin"
    r, log = run(["backup", "-o", str(out)], radio, monkeypatch)
    assert r == 0, log
    data = out.read_bytes()
    assert len(data) == 0x20000 and data[0xF010] == 0xFE and data.count(0xFF) == len(data) - 1
    radio.shutdown()


@pytest.fixture
def pn9():
    global PN9
    PN9 = _pn9()


def module_bin(tmp_path, n=300):
    p = tmp_path / "mod-hi.bin"
    p.write_bytes(code_named("HI", n, 5))
    return p


def test_run_over_the_cable(keyfile, tmp_path, monkeypatch, pn9):
    radio = Radio(protocol=2)
    log = tmp_path / "k6mod.log"
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--seconds", "5", "--log", str(log),
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 0, out
    assert len(radio.ran) == 1 and radio.after_run == b""   # nothing written once it ran
    assert radio.restarts == 0                               # a run ends the session without a restart
    lines = log.read_text()
    assert "K6 MOD say hello" in lines and "K6 MOD ret=7" in lines
    # a second run in the same second still goes with a newer serial
    s1 = int((tmp_path / "serial").read_text())
    radio2 = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--seconds", "5",
                  "--serial-file", str(tmp_path / "serial")], radio2, monkeypatch)
    assert r == 0, out
    assert int((tmp_path / "serial").read_text()) == s1 + 1
    radio.shutdown(), radio2.shutdown()


def test_run_needs_protocol_2(keyfile, tmp_path, monkeypatch, pn9):
    radio = Radio(protocol=1)
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)),
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 1 and "can't run a module" in out
    assert not radio.ran
    radio.shutdown()


def test_run_with_the_wrong_key_runs_nothing(tmp_path, monkeypatch, pn9):
    k = tmp_path / "other.key"
    k.write_text("ff" * 16 + "\n")
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(k), "run", str(module_bin(tmp_path)),
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 1 and "wrong key" in out
    assert not radio.ran and radio.restarts == 1             # the session ended (restart), nothing ran
    radio.shutdown()


def test_run_frame_answer_lost_is_never_sent_again(keyfile, tmp_path, monkeypatch, pn9):
    """the radio ran it but the run frame's answer was lost: its lines show it left the session,
    so the PC doesn't send the frame again onto the PTT line"""
    monkeypatch.setattr(ki, "TIMEOUT", 0.3)
    img = module_bin(tmp_path)
    n = -(-(16 + img.stat().st_size + 8) // 58)
    radio = Radio(protocol=2, drop=(1 + n + 1,))             # info, the chunks, then the run's answer
    r, out = run(["--key-file", str(keyfile), "run", str(img), "--seconds", "5",
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 0, out
    assert len(radio.ran) == 1 and radio.after_run == b""
    radio.shutdown()


def test_run_builds_a_c_source(keyfile, tmp_path, monkeypatch, pn9):
    import shutil
    if not (shutil.which("clang") and shutil.which("ld.lld")):
        pytest.skip("needs clang and ld.lld")
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", os.path.join(ROOT, "c", "k6", "mod", "hello.c"), "--seconds", "5",
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 0, out
    assert len(radio.ran) == 1
    radio.shutdown()


def test_run_refuses_a_bad_define(keyfile, tmp_path, monkeypatch):
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", os.path.join(ROOT, "c", "k6", "mod", "hello.c"),
                  "-D", "X=1; rm", "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 1 and "NAME=number" in out
    assert radio.state == "app" and radio.inb == b""         # refused before the cable was opened
    radio.shutdown()


def test_run_install_keeps_it_in_a_slot(keyfile, tmp_path, monkeypatch, pn9):
    """run --install SLOT: the module goes into that library slot over the cable, and nothing runs"""
    radio = Radio(protocol=2)
    mod = module_bin(tmp_path)
    r, out = run(["--key-file", str(keyfile), "run", str(mod), "--install", "25", "--replaces", "empty",
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 0, out
    assert "slot 25 module HI" in out and not radio.ran
    i = slot_info(radio, 25)
    assert i["r"] == "0" and bytes.fromhex(i["name"]).decode() == "HI", i
    tail = radio.shutdown()
    assert "RULE" not in tail


def keep(radio, slot, name, lz4=True, **kw):
    """put a named module in a slot of the emulated radio, as an earlier load did"""
    c = code_named(name, 400, slot) + bytes(range(64)) * 8       # some of it packs
    radio.serial = getattr(radio, "serial", 100) + 1
    img = k6mod.image(c, 16, radio.serial, KEY, lib=slot, lz4=lz4, **kw)
    for p in k6mod.packets(img, radio.serial & 0xFF, 128):
        radio.kl_cmd("pkt " + p.hex())
    assert bytes.fromhex(slot_info(radio, slot)["name"]).decode() == name
    return img


def install(radio, keyfile, tmp_path, monkeypatch, slot, *more):
    return run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--install", str(slot), *more,
                "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)


def jeffs(radio):
    """the slots around the one Jeff asked about (2026-12-27), packed as a bundle leaves them"""
    for n, name in ((0, "SURF"), (16, "CW LISTEN"), (17, "POCSAG"), (18, "DMR RX")):
        keep(radio, n, name)


def test_install_over_the_module_it_names(keyfile, tmp_path, monkeypatch, pn9):
    radio = Radio(protocol=2)
    jeffs(radio)
    r, out = install(radio, keyfile, tmp_path, monkeypatch, 18, "--replaces", "DMR RX")
    assert r == 0, out
    before = out[:out.index("slot 18 module HI")]
    assert "slot 18 module DMR RX" in before and "slot 16 module CW LISTEN" in before    # listed first
    assert "in place of DMR RX" in out
    assert "read back: slot 18 holds HI (MODULES 7/7 in the K6's MENU)" in out           # the row to look on
    assert bytes.fromhex(slot_info(radio, 18)["name"]).decode() == "HI"
    assert "RULE" not in radio.shutdown()


@pytest.mark.parametrize("slot, more, says", [
    (17, ("--replaces", "DMR RX"), "slot 17 holds POCSAG (MODULES 6/7 in the K6's MENU), not DMR RX"),
    (15 + 3, (), 'slot 18 holds DMR RX (MODULES 7/7 in the K6\'s MENU), and nothing says that may go. To replace it, '
                 'name it: --replaces "DMR RX"'),
    (18, ("--replaces", "dmr rx"), "not dmr rx"),            # the name exactly as the MENU shows it
    (18, ("--replaces", "empty"), "slot 18 holds DMR RX"),
    (25, ("--replaces", "PIGALARM"), "slot 25 holds nothing, not PIGALARM"),
    (25, (), '--replaces "empty"'),
])
def test_install_over_anything_else_writes_nothing(keyfile, tmp_path, monkeypatch, slot, more, says):
    radio = Radio(protocol=2)
    jeffs(radio)
    was = [radio.kl_cmd(f"info {n}") for n in range(32)]
    r, out = install(radio, keyfile, tmp_path, monkeypatch, slot, *more)
    assert r == 1 and says in out and "Nothing was written" in out, out
    assert radio.state == "boot"                              # the session was ended, not left to time out
    assert [radio.kl_cmd(f"info {n}") for n in range(32)] == was
    tail = radio.shutdown()
    assert "erases=4 " in tail and "RULE" not in tail          # jeffs()'s own four, no more


def test_install_with_an_unreadable_slot_writes_nothing(keyfile, tmp_path, monkeypatch):
    radio = Radio(protocol=2)
    jeffs(radio)
    radio.unread = {18}
    r, out = install(radio, keyfile, tmp_path, monkeypatch, 18, "--replaces", "DMR RX")
    assert r == 1 and "refused" in out, out
    assert bytes.fromhex(slot_info(radio, 18)["name"]).decode() == "DMR RX"
    assert "erases=4 " in radio.shutdown()


def test_replaces_needs_an_install(keyfile, tmp_path, monkeypatch):
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--replaces", "DMR RX",
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 1 and "--replaces" in out and radio.inb == b""
    radio.shutdown()


def test_status_names_packed_modules_and_their_menu_rows(monkeypatch):
    radio = Radio(protocol=2)
    jeffs(radio)
    deck = k6mod.image(b"K6SC" + bytes(range(200)), 0, 900, KEY, lib=14, cards=True)
    for p in k6mod.packets(deck, 9, 128):
        radio.kl_cmd("pkt " + p.hex())
    r, out = run(["status"], radio, monkeypatch)
    assert r == 0, out
    line = {int(ln.split()[1]): ln for ln in out.splitlines() if ln.startswith("slot ")}
    assert sorted(line) == [0, 14, 16, 17, 18]
    assert line[18].startswith("slot 18 module DMR RX ") and " packed)" in line[18]
    assert line[18].endswith("MODULES 7/7") and line[0].endswith("MODULES 4/7")
    assert line[14].startswith("slot 14 cards  VOICE CELLS") and "MODULES" not in line[14]
    assert "empty slots: 1, 2, 3" in out
    radio.shutdown()


def test_load_says_what_it_replaces(bundle, keyfile, monkeypatch):
    radio = Radio()
    keep(radio, 0, "SURF")
    keep(radio, 7, "SOTTO TRX")
    r, log = run(["--key-file", str(keyfile), "load", str(bundle)], radio, monkeypatch)
    assert r == 0, log
    assert log.index("slot  7 module SOTTO TRX") < log.index("slot  7 module GROUNDWAVE")
    kept = [ln for ln in log.splitlines() if "(replaced" in ln]
    assert len(kept) == 1 and "GROUNDWAVE" in kept[0] and "(replaced SOTTO TRX)" in kept[0]
    radio.shutdown()


def test_run_install_refuses_a_page_or_deck_slot(keyfile, tmp_path, monkeypatch):
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--install", "13",
                  "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r == 1 and "a module slot" in out
    assert radio.inb == b""                                 # refused before the cable was opened
    radio.shutdown()


class WritePort:
    """records what is written, with the time"""

    def __init__(self):
        self.now, self.writes = 0.0, []

    def write(self, b):
        self.writes.append((self.now, bytes(b)))

    def flush(self):
        pass


def feed(quiet, port, events, end):
    """events: (t, line); ticks every 0.1 s up to end. port.writes: one entry a send, the bytes
    joined (each was written alone, QUIET_GAP_S apart)"""
    quiet.sleep = lambda s: gaps.append(s)
    gaps = []
    raw = []
    port.write = lambda b: raw.append((port.now, bytes(b)))
    ev = sorted(events)
    t = 0.0
    while t <= end:
        port.now = t
        while ev and ev[0][0] <= t:
            quiet.line(ev.pop(0)[1], t)
        quiet.tick(port, t, log=lambda *a: None)
        t = round(t + 0.1, 1)
    assert all(len(b) == 1 for _, b in raw) and all(g == ki.QUIET_GAP_S for g in gaps)
    port.writes = []
    for at, b in raw:
        if port.writes and port.writes[-1][0] == at and not port.writes[-1][1].endswith(b"\n"):
            port.writes[-1] = (at, port.writes[-1][1] + b)
        else:
            port.writes.append((at, b))


def test_quiet_is_sent_after_the_alarm_line_until_heard():
    """--quiet-on (Jeff, 2026-12-18: silence an alarm with "a serial message")"""
    port, q = WritePort(), ki.Quiet("pig alarm")
    feed(q, port, [(1.0, "K6 MOD say pig16 start hz=145750000"), (5.0, "K6 MOD say pig alarm ALERT"),
                   (9.5, "K6 MOD say pig quiet ALERT ms=4400 serial"), (12.0, "K6 MOD say pig alarm FAULT")], 30)
    assert port.writes == [(7.0, b"PIG QUIET\n"), (9.0, b"PIG QUIET\n")]   # and never for the later alarm


def test_quiet_never_writes_before_its_line_or_after_the_return():
    port, q = WritePort(), ki.Quiet("pig alarm")
    feed(q, port, [(1.0, "K6 MOD say pig16 start"), (2.0, "K6 MOD ret=0 (0x0)"), (5.0, "K6 MOD say pig alarm ALERT")], 20)
    assert port.writes == []
    port, q = WritePort(), ki.Quiet("pig alarm")
    feed(q, port, [(1.0, "K6 MOD say pig alarm ALERT"), (3.5, "K6 MOD ret=0 (0x0)")], 20)
    assert port.writes == [(3.0, b"PIG QUIET\n")]


def test_quiet_gives_up_after_its_most():
    port, q = WritePort(), ki.Quiet("pig alarm")
    feed(q, port, [(1.0, "K6 MOD say pig alarm ALERT")], 60)
    assert len(port.writes) == ki.QUIET_TIMES_MAX
    assert all(b == ki.QUIET_WORD for _, b in port.writes)     # a byte at a time, 50 ms apart


def test_quiet_is_refused_with_an_install(keyfile, tmp_path, monkeypatch):
    radio = Radio(protocol=2)
    r, out = run(["--key-file", str(keyfile), "run", str(module_bin(tmp_path)), "--install", "25",
                  "--quiet-on", "pig alarm", "--serial-file", str(tmp_path / "serial")], radio, monkeypatch)
    assert r != 0 and "--quiet-on" in out and radio.ran == [], out
    radio.shutdown()
