"""The web flasher's PigAlarm profile (web/flasher/pigalarm.js, pigcfg.js) and its release folder
(tools/pigalarm_release.py; Jeff 2026-12-23: "building the Flasher profile first makes sense").
pigcfg.js writes the owner's settings byte for byte as modem/pigcfg.py; a release folder carries
the K6's two modules unset with their SHA-256 list, and a damaged one is refused; the profile
writes the owner's settings into the receiver alone; on the emulated K6 (tests/test_k6_install.py
Radio) it installs slot 25 and then slot 22, signed with the owner's key, and slot 22 holds the
owner's repeater output. Needs node and make -C c/k6 kl_host.
SPDX-License-Identifier: MIT"""
import json
import os
import shutil
import subprocess
import sys

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_k6_install import KEY, ROOT, Radio, slot_info  # noqa: E402
from test_k6_i2s import need_clang  # noqa: E402

sys.path.insert(0, ROOT)
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pigalarm_release as pr  # noqa: E402
from modem import k6mod, pigcfg  # noqa: E402

DRIVER = os.path.join(HERE, "pigalarm_web_driver.cjs")
NODE = shutil.which("node")
pytestmark = pytest.mark.skipif(NODE is None, reason="needs node")
OWNER = dict(call="KD7ABC", upHz=442_100_000, downHz=146_880_000, plDhz=1035)
LIB_BASE, LIB_SLOT = 0x110000, 0x4000


def run(cfg, radio=None):
    p = subprocess.Popen([NODE, DRIVER, json.dumps(cfg)], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                         text=True, bufsize=1)
    log, res = [], {}
    try:
        for line in p.stdout:
            req = json.loads(line)
            op, ans = req["op"], {}
            if op == "write":
                radio.write(bytes.fromhex(req["hex"]))
            elif op == "read":
                ans = {"hex": radio.read(256).hex()}
            elif op == "clear":
                radio.reset_input_buffer()
            elif op == "log":
                log.append(req["text"])
            elif op == "result":
                res.update({k: v for k, v in req.items() if k != "op"})
            p.stdin.write(json.dumps(ans) + "\n")
            if op == "done":
                return req, "\n".join(log), res
    finally:
        p.stdin.close()
        p.wait(timeout=10)
    raise AssertionError("the driver stopped without a result:\n" + "\n".join(log))


def block(call="AG7EW", up=440_850_000, down=145_750_000, pl=1000):
    import struct
    return pigcfg.MAGIC + call.encode().ljust(8, b"\0") + struct.pack("<IIHH", up, down, pl, 0)


@pytest.fixture(scope="module")
def release(tmp_path_factory):
    d = tmp_path_factory.mktemp("rel")
    mini = d / "pignus16.m5u"
    mini.write_bytes(b"M5U\x01" + bytes(60) + block() + bytes(40))
    p4 = d / "rev3.bin"
    p4.write_bytes(bytes(range(256)) * 4)
    out = d / "pigalarm-1.0"
    m = pr.make(str(out), "1.0", mini_app=str(mini), p4_rev3=str(p4), blowfang_tag="pigalarm-v1.0",
                pigalarm_tag="pigalarm-v1.0", log=lambda *a: None)
    return out, m


@pytest.mark.parametrize("cfg", [OWNER, dict(OWNER, call="kd7/ab", plDhz=0), dict(OWNER, call="K7A")])
def test_pigcfg_js_writes_as_python_does(cfg):
    code = b"\x11" * 20 + block() + b"\x22" * 13
    done, log, res = run({"run": "pigcfg", "code": code.hex(), "cfg": cfg, "mhz": ["442.1", "146880000", "x"]})
    want = pigcfg.write(code, cfg["call"], cfg["upHz"], cfg["downHz"], cfg["plDhz"])
    assert res["written"] == want.hex(), res
    assert res["read"]["set"] and res["read"]["call"] == cfg["call"].upper()
    assert res["mhz"][:2] == [442_100_000, 146_880_000] and res["mhz"][2] is None


@pytest.mark.parametrize("bad", [dict(upHz=146_520_000), dict(downHz=1_000), dict(plDhz=30), dict(call="KDABC"),
                                 dict(call="KD7ABCDE")])
def test_pigcfg_js_refuses_what_the_radios_cant_use(bad):
    code = b"\x11" * 20 + block() + b"\x22" * 13
    done, log, res = run({"run": "pigcfg", "code": code.hex(), "cfg": dict(OWNER, **bad)})
    assert "error" in res and "written" not in res and res["read"]["set"] is False


def test_pigcfg_js_finds_exactly_one_block():
    done, log, res = run({"run": "pigcfg", "code": (b"\x11" * 20).hex(), "cfg": OWNER})
    assert "0 settings blocks" in res["error"]


def test_the_release_folder(release):
    out, m = release
    assert m["format"] == 2 and m["bundle"] == "pigalarm" and m["k6"]["min_level"] == 18
    assert [(e["slot"], e["name"], e["settings"]) for e in m["k6"]["library"]] == [(25, "PIGALARM", False),
                                                                                  (22, "PIG ALARM RX", True)]
    assert m["k6"]["library"][0]["level"] == 18
    assert sorted(m["sha256"]) == sorted(f for f in os.listdir(out) if f != "manifest.json")
    for f, h in m["sha256"].items():
        assert pr.sha256((out / f).read_bytes()) == h
    assert not pigcfg.read((out / "mod-pig16alrx.bin").read_bytes())["set"]
    assert m["p4"]["images"] == {"rev3_x": {"file": "pigalarm-rev3_x.bin", "offset": 0}}


def test_a_release_with_a_set_block_is_refused(tmp_path):
    mini = tmp_path / "set.m5u"
    mini.write_bytes(bytes(8) + pigcfg.write(block(), "KD7ABC", 442_100_000, 146_880_000, 1035))
    with pytest.raises(pr.ReleaseError):
        pr.make(str(tmp_path / "o"), "1.0", mini_app=str(mini), log=lambda *a: None)


def test_the_profile_writes_the_owners_settings(release):
    out, m = release
    done, log, res = run({"run": "release", "release": str(out), "cfg": OWNER, "revs": ["v3.2", "1.3", 301]})
    assert "error" not in res, res
    assert res["slots"] == [25, 22]
    k6 = {e["slot"]: bytes.fromhex(e["hex"]) for e in res["k6"]}
    assert k6[25] == (out / "mod-pigalarm.bin").read_bytes()            # the alarm has no block
    v = pigcfg.read(k6[22])
    assert v["set"] and (v["call"], v["down_hz"], v["up_hz"], v["pl_dhz"]) == ("KD7ABC", 146_880_000, 442_100_000, 1035)
    assert pigcfg.read(bytes.fromhex(res["mini"]["hex"]))["set"] and res["mini"]["name"] == "pignus16-KD7ABC.m5u"
    assert res["p4"][0] == ["rev3_x", "esptool --chip esp32p4 --port /dev/ttyACM0 write-flash --flash-mode dio "
                                      "--flash-freq 80m --flash-size 32MB 0x0 pigalarm-rev3_x.bin"]
    assert res["p4"][1] == ["rev1_3", "ERROR this release has no P4 image for rev1_3"]   # (only rev3_x given)
    assert res["p4"][2][0] == "rev3_x"                                                   # 301: chip v3.1


def test_a_damaged_release_is_refused(release, tmp_path):
    out, m = release
    bad = tmp_path / "bad"
    shutil.copytree(out, bad)
    f = bad / "mod-pig16alrx.bin"
    f.write_bytes(f.read_bytes()[:-1] + b"\x00")
    done, log, res = run({"run": "release", "release": str(bad), "cfg": OWNER})
    assert "doesn't match the manifest" in res["error"]


@need_clang
@pytest.mark.skipif(not os.path.exists(os.path.join(ROOT, "c", "k6", "kl_host")), reason="needs make -C c/k6 kl_host")
def test_the_k6_step_installs_the_alarm_then_the_owners_receiver(release):
    out, m = release
    radio = Radio()
    try:
        done, log, res = run({"run": "install", "release": str(out), "key": KEY.hex(), "cfg": OWNER}, radio)
        assert done.get("result") == 0, log + str(done)
        order = [ln.split()[1] for ln in log.splitlines() if ln.strip().startswith("slot ")]
        assert order == ["25", "22"], log
        assert "listening on 146.8800 MHz" in log
        names = {s: bytes.fromhex(slot_info(radio, s)["name"]).decode() for s in (25, 22)}
        assert names == {25: "PIGALARM", 22: "PIG ALARM RX"}
        # slot 22 as stored: the signed image holds the owner's block
        code_len = int(slot_info(radio, 22)["code_len"])
        img = b""
        for a in range(0, 16 + code_len + 8, 64):
            img += bytes.fromhex(radio.kl_cmd(f"dump {LIB_BASE + 22 * LIB_SLOT + a:x}"))
        img = img[:16 + code_len + 8]
        assert img[:3] == b"K6M"
        v = pigcfg.read(img[16:16 + code_len])
        assert v["set"] and v["down_hz"] == 146_880_000 and v["call"] == "KD7ABC"
        assert img[-8:] == k6mod.siphash24(KEY, img[:-8]).to_bytes(8, "little")
    finally:
        radio.close()
