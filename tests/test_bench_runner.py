"""tools/bench_runner.py: the job checks (the bench rules in code), the queue, and a run against a
fake rig and stand-in commands (no rigctld, no radios, no serial port)."""
import datetime
import importlib.util
import json
import os
import re
import hashlib
import subprocess
import sys
import time

import pytest

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
br = sys.modules.get("bench_runner")             # one copy for both test files: the inbox binds to it
if br is None:
    spec = importlib.util.spec_from_file_location("bench_runner", os.path.join(TOOLS, "bench_runner.py"))
    br = importlib.util.module_from_spec(spec)
    sys.modules["bench_runner"] = br
    spec.loader.exec_module(br)
kb = br.kb
REPO = os.path.realpath(os.path.join(os.path.dirname(__file__), ".."))
KEY = b"0123456789abcdef"


@pytest.fixture(autouse=True)
def work(tmp_path, monkeypatch):
    w = tmp_path / "work"
    w.mkdir()
    monkeypatch.setenv("BLOWFANG_WORK", str(w))
    monkeypatch.setenv("BLOWFANG_REPO", REPO)
    (w / "k").write_text(KEY.hex() + "\n")          # the format k6mod.new_key writes
    monkeypatch.setenv("BLOWFANG_KEY", str(w / "k"))
    monkeypatch.setenv("K6_CABLE", "/dev/k6cable")
    monkeypatch.setenv("UV21_CABLE", "/dev/uv21cable")
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    (w / "state").mkdir()
    (w / "state" / "inbox.off").write_text("tests")   # no git, no network (test_bench_inbox has those)
    br.STOPPING.clear()
    monkeypatch.setattr(br, "battery_read", lambda radio: (None, "UNKNOWN", "tests"))   # no serial port
    monkeypatch.setattr(br, "battery_read_free", lambda radio: (None, "UNKNOWN", "tests"))
    return w


def stage(work, name, data):
    p = work / name
    p.write_bytes(data)
    return str(p), br.sha256(str(p))


def identified(steps):
    """steps with each radio identified just before a step that writes it (the identify-before-flash
    rule, Jeff 2026-12-07; its own tests below build jobs with identify=False)"""
    out = []
    for s in steps:
        r = br.gated_radio(s)
        if r == "uv5rmini":
            out.append({"do": "mini.diag"})
        elif r == "uv32":
            out.append({"do": "kdh.identify", "radio": "uv32"})
        elif r:
            out.append({"do": "radio.identify", "radio": r})
        out.append(s)
    return out


def job(jid="j1", *steps, identify=True, **kw):
    steps = identified(steps) if identify else list(steps)
    return dict(dict(id=jid, who="t1", freq_mhz=440.850, minutes=10, checkout=REPO, steps=steps), **kw)


def problems(j):
    return " | ".join(br.check_job(j))


# ---- the checks ----

def test_keyed_image_ota_ok(work):
    p, h = stage(work, "k.bin", b"\0" * 50 + KEY + b"\0" * 50)
    assert br.check_job(job("a", {"do": "k6.update", "image": p, "sha256": h, "commit": "8a78fb5"})) == []


def test_unkeyed_image_ota_refused(work):
    p, h = stage(work, "u.bin", b"\0" * 50 + br.PLACEHOLDER + b"\0" * 50)
    assert "not the keyed build" in problems(job("a", {"do": "k6.update", "image": p, "sha256": h, "commit": "8a78fb5"}))


def test_cable_flash_takes_unkeyed_or_ours_not_others(work):
    u, hu = stage(work, "u.bin", b"\0" * 50 + br.PLACEHOLDER)
    k, hk = stage(work, "k.bin", b"\0" * 50 + KEY)
    o, ho = stage(work, "o.bin", b"\0" * 50 + b"X" * 16)
    for p, h in ((u, hu), (k, hk)):
        assert br.check_job(job("a", {"do": "k6.flash", "image": p, "sha256": h, "commit": "8a78fb5"})) == []
    assert "another key" in problems(job("a", {"do": "k6.flash", "image": o, "sha256": ho, "commit": "8a78fb5"}))


@pytest.mark.parametrize("c", ["acd06ba", "a1a86f9", "35e982f", "35e982f0123"])
def test_never_flash(work, c):
    p, h = stage(work, "k.bin", KEY)
    assert "never-flash" in problems(job("a", {"do": "k6.update", "image": p, "sha256": h, "commit": c}))


def test_flash_needs_commit_and_matching_sha(work):
    p, h = stage(work, "k.bin", KEY)
    assert "needs commit" in problems(job("a", {"do": "k6.update", "image": p, "sha256": h}))
    assert "sha256 differs" in problems(job("a", {"do": "k6.update", "image": p, "sha256": "0" * 64, "commit": "8a78fb5"}))


def test_bundle_checks(work):
    d = work / "bundle"
    d.mkdir()
    (d / "aura-voice-explore.bin").write_bytes(b"\0" * 10 + br.PLACEHOLDER)
    (d / "mod-x.bin").write_bytes(b"m")
    m = dict(format=1, build="8a78fb5-20261117T0900Z", image="aura-voice-explore.bin",
             sha256={f: br.sha256(str(d / f)) for f in ("aura-voice-explore.bin", "mod-x.bin")})
    (d / "manifest.json").write_text(json.dumps(m))
    st = {"do": "k6.install", "bundle": str(d), "manifest_sha256": br.sha256(str(d / "manifest.json")),
          "commit": "8a78fb5", "args": ["--no-backup", "--verify"]}
    assert br.check_job(job("a", st)) == []
    assert "built from 8a78fb5" in problems(job("a", dict(st, commit="40a2ec9")))
    assert "only --verify" in problems(job("a", dict(st, args=["--fresh"])))
    (d / "mod-x.bin").write_bytes(b"changed")
    assert "doesn't match the bundle" in problems(job("a", st))


def test_pluto_rules(work):
    w, _ = stage(work, "x.wav", b"RIFF")
    ok = lambda *a: br.check_job(job("a", {"do": "pluto", "args": list(a)}))
    assert ok("send", w) == []
    assert ok("send", w, "--gain", "-30") == []
    assert "above -30" in " ".join(ok("send", w, "--gain", "-29"))
    assert "above -30" in " ".join(ok("steps", w, "--gains", "-70,-40,-20"))
    assert "outside 430.010" in " ".join(ok("send", w, "--hz", "146520000"))
    assert "outside the job's claim" in " ".join(ok("send", w, "--hz", "441850000"))
    assert ok("rx", str(work / "r.wav"), "--hz", "162550000") == []      # receive anywhere
    assert "one of" in " ".join(ok("iio", w))
    assert "runner's to set" in " ".join(ok("send", w, "--uri", "usb:1.2.5"))


def test_pluto_ble_reads_only_our_own_radios_into_the_run_folder(work):
    """pluto.ble: the Pluto measures a Bluetooth LE advertiser's carrier (tools/pluto_ble.py),
    receive only. Its JSON goes back to a public branch, so: our own radios' addresses only, no
    raw capture kept, the output in the job's run folder"""
    mini = "C2:46:4D:49:4E:01"
    out = os.path.join(br.run_dir("b"), "ch37.json")
    chk = lambda *a, **kw: " | ".join(br.check_job(job("b", dict({"do": "pluto.ble", "args": list(a)}, **kw),
                                                       freq_mhz="bench")))
    assert chk("rx", out, "--addr", mini) == ""
    assert chk("rx", out, "--addr", mini.lower(), "--channel", "39", "--seconds", "105", "--gain", "50",
               "--by-data", background=True) == ""
    assert chk("rx", out, "--addr=" + mini, "--seconds=5") == ""
    assert "one of our own radios" in chk("rx", out, "--addr", "11:22:33:44:55:66")
    assert "one of our own radios" in chk("rx", out)
    assert "no --keep" in chk("rx", out, "--addr", mini, "--keep", os.path.join(br.run_dir("b"), "x.cs16"))
    assert "only --addr" in chk("rx", out, "--addr", mini, "--uri", "usb:1.2.5")
    assert "only --addr" in chk("rx", out, "--addr", mini, "--rate", "20000000")
    assert "only --addr" in chk("rx", out, "--addr", mini, "--as", "me")
    assert "every option once" in chk("rx", out, "--addr", mini, "--addr", mini)
    assert "every option once" in chk("rx", out, "--addr", mini, "--seconds")
    assert "run folder" in chk("rx", str(work / "x.json"), "--addr", mini)
    assert "run folder" in chk("rx", os.path.join(br.run_dir("b"), "x.cs16"), "--addr", mini)
    assert "--seconds 301" in chk("rx", out, "--addr", mini, "--seconds", "301")
    assert "--seconds 0" in chk("rx", out, "--addr", mini, "--seconds", "0")
    assert "--channel 12" in chk("rx", out, "--addr", mini, "--channel", "12")
    assert "--gain 90" in chk("rx", out, "--addr", mini, "--gain", "90")
    assert chk("rx", out, "--addr", mini, "--hz", "2405000000") == ""         # the Mini's adverts on 2405
    assert "--hz 2500000000" in chk("rx", out, "--addr", mini, "--hz", "2500000000")
    assert "--hz 2405000000.5" in chk("rx", out, "--addr", mini, "--hz", "2405000000.5")
    assert "args are rx" in chk("read", out, "--addr", mini)
    assert "args are rx" in chk()
    st = {"do": "pluto.ble", "args": ["rx", out, "--addr", mini, "--by-data"], "background": True}
    argv, cwd, bg = br.command(job("b", st, freq_mhz="bench"), st, br.run_dir("b"))
    assert bg and cwd == REPO
    assert argv[1:] == [os.path.join(REPO, "tools", "pluto_ble.py"), "--as", "t1", "rx", out, "--addr", mini,
                        "--by-data"]


def test_pluto_ble_needs_a_checkout_that_has_the_tool(work, tmp_path):
    old = tmp_path / "old"
    for d in ("tools", "modem"):
        (old / d).mkdir(parents=True)
    out = os.path.join(br.run_dir("b"), "x.json")
    j = job("b", {"do": "pluto.ble", "args": ["rx", out, "--addr", "C2:46:4D:49:4E:01"]}, freq_mhz="bench",
            checkout=str(old))
    assert "no tools/pluto_ble.py" in problems(j)


def test_ble_kiss_writes_only_to_our_own_radios_on_the_claimed_channel(work):
    """ble.kiss: hamlet's adapter as the central of the Mini's Bluetooth module (tools/bench_ble.py).
    The radio sends what it is written on 440.850, so: our own radios only, a few short frames,
    the job's claim on that channel, the result in the run folder, and a start file that is a
    plain name there"""
    mini = "C2:46:4D:49:4E:01"
    out = os.path.join(br.run_dir("b"), "ble.json")
    chk = lambda *a, **kw: " | ".join(br.check_job(job("b", dict({"do": "ble.kiss", "args": list(a)}, **kw),
                                                       freq_mhz=kw.pop("freq_mhz", 440.850))))
    assert chk("link", out) == ""
    assert chk("link", out, "--addr", mini.lower(), "--frames", "4", "--every=15", "--after", "30",
               "--seconds", "150", "--start-file", "mini-system.out", "--start-pattern", "ble adv",
               "--start-wait", "60", "--text", "PING %02d", "--expect", "E:PING %02d") == ""
    assert chk("link", out, "--expect", "") == ""
    assert chk("link", out, background=True) == ""
    assert "one of our own radios" in chk("link", out, "--addr", "11:22:33:44:55:66")
    assert "only --addr" in chk("link", out, "--adapter", "hci1")
    assert "only --addr" in chk("link", out, "--frames", "2", "--frames", "3")
    assert "only --addr" in chk("link", out, "--frames")
    assert "--frames 21" in chk("link", out, "--frames", "21")
    assert "--frames 2.5" in chk("link", out, "--frames", "2.5")
    assert "--every 1" in chk("link", out, "--every", "1")
    assert "--seconds 901" in chk("link", out, "--seconds", "901")
    assert "one %d place" in chk("link", out, "--text", "PING")
    assert "one %d place" in chk("link", out, "--text", "P" * 40 + "%d")
    assert "one %d place" in chk("link", out, "--text", "PING %s %s")
    assert "one %d place" in chk("link", out, "--expect", "caf\u00e9 %d")
    assert "go together" in chk("link", out, "--start-file", "mini-system.out")
    assert "plain name" in chk("link", out, "--start-file", "../x.out", "--start-pattern", "ble adv")
    assert "outside" in chk("link", out, "--start-file", "/etc/passwd", "--start-pattern", "root")
    assert "not a regex" in chk("link", out, "--start-file", "m.out", "--start-pattern", "(")
    assert "run folder" in chk("link", str(work / "x.json"))
    assert "run folder" in chk("link", os.path.join(br.run_dir("b"), "x.txt"))
    assert "claims that channel" in chk("link", out, freq_mhz="bench")
    assert "outside the job's claim" in chk("link", out, freq_mhz=441.850)
    assert "timeout must cover" in chk("link", out, "--seconds", "600", "--start-file", "m.out",
                                       "--start-pattern", "x")
    assert chk("link", out, "--seconds", "600", "--start-file", "m.out", "--start-pattern", "x",
               timeout=1300) == ""
    assert "args are link" in chk("scan", out)
    assert "args are link" in chk()
    st = {"do": "ble.kiss", "args": ["link", out, "--frames=2", "--start-file", "mini-system.out",
                                     "--start-pattern", "ble adv"], "background": True}
    argv, cwd, bg = br.command(job("b", st), st, br.run_dir("b"))
    assert bg and cwd == REPO and argv[0] == sys.executable          # no venv on this machine: the runner's own
    assert argv[1:] == [os.path.join(REPO, "tools", "bench_ble.py"), "link", out, "--frames", "2", "--start-file",
                        os.path.join(br.run_dir("b"), "mini-system.out"), "--start-pattern", "ble adv"]
    venv = work / "venvs" / "ble" / "bin"
    venv.mkdir(parents=True)
    (venv / "python").write_text("")
    assert br.command(job("b", st), st, br.run_dir("b"))[0][0] == str(venv / "python")   # hamlet: the one with bleak


def test_ble_kiss_needs_a_checkout_that_has_the_tool(work, tmp_path):
    old = tmp_path / "old"
    for d in ("tools", "modem"):
        (old / d).mkdir(parents=True)
    j = job("b", {"do": "ble.kiss", "args": ["link", os.path.join(br.run_dir("b"), "x.json")]}, checkout=str(old))
    assert "no tools/bench_ble.py" in problems(j)


def test_tnc_steps_stay_on_the_benchs_own_ports_and_the_claimed_channel(work):
    """tnc.serve and tnc.plain (tools/bench_tnc.py): the Mini as the KISS modem on TCP that Ragtime
    wants, and a stand-in for Ragtime's side. Never Ragtime's own ports (Jeff's Ragtime may be on
    them), our own radio and call only, the job's claim on 440.850, results in the run folder"""
    out = os.path.join(br.run_dir("b"), "plain.json")
    ports = ("--kiss-port", "8120", "--cmd-port", "8320")

    def chk(do, *a, **kw):
        freq = kw.pop("freq_mhz", 440.850)
        return " | ".join(br.check_job(job("b", dict({"do": do, "args": list(a)}, **kw), freq_mhz=freq)))

    serve = lambda *a, **kw: chk("tnc.serve", "serve", *a, **dict({"background": True}, **kw))
    plain = lambda *a, **kw: chk("tnc.plain", "plain", *a, **dict({"background": True}, **kw))
    assert serve(*ports, "--seconds", "600") == ""
    assert serve(*ports, "--seconds=600", "--leave-after", "5", "--out", "tnc.json", "--start-file", "mini-system.out",
                 "--start-pattern", "ble link on", "--start-wait", "330", "--addr", "c2:46:4d:49:4e:01") == ""
    assert "never Ragtime's own 8100 and 8300" in serve("--seconds", "60")
    assert "--kiss-port 8100" in serve("--kiss-port", "8100", "--cmd-port", "8320", "--seconds", "60")
    assert "--cmd-port 8300" in serve("--kiss-port", "8120", "--cmd-port", "8300", "--seconds", "60")
    assert "--seconds must be given" in serve(*ports)
    assert "--seconds 3601" in serve(*ports, "--seconds", "3601")
    assert "one of our own radios" in serve(*ports, "--seconds", "60", "--addr", "11:22:33:44:55:66")
    assert "args are serve" in serve(*ports, "--seconds", "60", "--bind", "0.0.0.0")      # this computer only
    assert "args are serve" in serve(*ports, "--seconds", "60", "--radio", "pair")
    assert "plain NAME.json" in serve(*ports, "--seconds", "60", "--out", "../tnc.json")
    assert "plain name" in serve(*ports, "--seconds", "60", "--start-file", "/etc/passwd", "--start-pattern", "root")
    assert "go together" in serve(*ports, "--seconds", "60", "--start-pattern", "x")
    assert "claims that channel" in serve(*ports, "--seconds", "60", freq_mhz="bench")
    assert "outside the job's claim" in serve(*ports, "--seconds", "60", freq_mhz=441.850)
    assert "timeout must cover" in serve(*ports, "--seconds", "600", background=False, timeout=600)
    assert serve(*ports, "--seconds", "600", background=False, timeout=630) == ""

    assert plain(out, *ports, "--seconds", "500", "--send", "30,255", "--expect", "0") == ""
    assert plain(out, *ports, "--seconds", "500", "--frame", "24", "--send", "255", "--every", "5", "--first-wait", "10",
                 "--call", "AG7EW") == ""
    assert "goes out on the air" in plain(out, *ports, "--seconds", "60", "--call", "N0CALL")
    assert "--send" in plain(out, *ports, "--seconds", "60", "--send", "30 255")
    assert "--send" in plain(out, *ports, "--seconds", "60", "--send", "256")
    assert "--send" in plain(out, *ports, "--seconds", "60", "--send", ",".join(["30"] * 9))
    assert "--frame 41" in plain(out, *ports, "--seconds", "60", "--frame", "41")
    assert "run folder" in plain(str(work / "plain.json"), *ports, "--seconds", "60")
    assert "args are plain OUT.json" in plain(out, *ports, "--seconds", "60", "--host", "example.org")
    assert "never Ragtime's own" in plain(out, "--seconds", "60")
    assert "claims that channel" in plain(out, *ports, "--seconds", "60", freq_mhz="bench")
    assert "timeout must cover" in plain(out, *ports, "--seconds", "600", background=False, timeout=600)

    assert plain(out, *ports, "--seconds", "500", "--send", "60", "--first", "51", "--after-heard", "2", "--expect", "2") == ""
    assert "--after-heard 21" in plain(out, *ports, "--seconds", "60", "--after-heard", "21")
    assert "--first 0" in plain(out, *ports, "--seconds", "60", "--first", "0")

    # the Pluto as the far end's modem (pluto_bench.py tnc): the same port rules, the bench's gain and claim
    far = ("--kiss-port", "8130", "--cmd-port", "8330")
    tnc = lambda *a, **kw: chk("pluto", "tnc", *a, **dict({"background": True}, **kw))
    assert tnc(*far) == ""
    assert tnc(*far, "--gain", "-30", "--minutes", "12", "--leave-after", "20", "--out", "tnc-far.json", "--rx-gain", "20") == ""
    assert tnc(*far, "--minutes", "5", background=False) == ""
    assert "never Ragtime's own 8100 and 8300" in tnc("--kiss-port", "8100", "--cmd-port", "8330")
    assert "tnc --cmd-port must be given once" in tnc("--kiss-port", "8130")
    assert "tnc --kiss-port must be given once" in tnc(*far, "--kiss-port", "8131")
    assert "above -30 dB" in tnc(*far, "--gain", "-20")
    assert "is over 25" in tnc(*far, "--minutes", "26")
    assert "plain NAME.json" in tnc(*far, "--out", "/tmp/x.json")
    assert "no --rf-off or --rate" in tnc(*far, "--rf-off")
    assert "--as is the runner's" in tnc(*far, "--as", "me")
    assert "outside the job's claim" in tnc(*far, freq_mhz=441.850)
    assert "outside the job's claim" in tnc(*far, "--hz", "441850000")
    assert "only a Pluto rx (receive) or tnc" in chk("pluto", "parrot", "--minutes", "5", background=True)

    # fast-scan TV (13 cm under an OK, which pluto_bench checks): the picture's level stays under the DAC's ceiling
    tv = lambda *a: chk("pluto", "fstv", "--hz", "2410000000", "--seconds", "130", *a)
    assert "--amp" not in tv("--amp", "0.9")
    assert "fstv --amp 0.95 is not" in tv("--amp", "0.95")
    assert "fstv --amp x is not" in tv("--amp", "x")
    dv = lambda *a: chk("pluto", "datv", "--hz", "2410000000", *a)
    assert "datv" not in dv("--seconds", "130", "--check", "0.2", "--out", "dref")
    assert "datv --seconds 200 is over" in dv("--seconds", "200")
    assert "datv takes no --rf-off" in dv("--rf-off")
    assert "datv needs --hz" in chk("pluto", "datv", "--seconds", "30")
    assert "datv --amp 0.95 is not" in dv("--amp", "0.95")
    assert "--amp" not in dv("--amp", "0.9")
    st = {"do": "pluto", "args": ["tnc", *far, "--gain", "-30", "--out", "tnc-far.json"], "background": True}
    argv, cwd, bg = br.command(job("b", st, who="mini"), st, br.run_dir("b"))
    assert bg and cwd == REPO
    assert argv[1:] == [os.path.join(REPO, "tools", "pluto_bench.py"), "--as", "mini", "tnc", *far, "--gain", "-30",
                        "--out", os.path.join(br.run_dir("b"), "tnc-far.json")]

    st = {"do": "tnc.serve", "args": ["serve", *ports, "--seconds=600", "--out", "tnc.json", "--start-file",
                                      "mini-system.out", "--start-pattern", "ble link on"], "background": True}
    argv, cwd, bg = br.command(job("b", st), st, br.run_dir("b"))
    assert bg and cwd == REPO and argv[0] == sys.executable
    assert argv[1:] == [os.path.join(REPO, "tools", "bench_tnc.py"), "serve", "--radio", "ble", *ports, "--seconds", "600",
                        "--out", os.path.join(br.run_dir("b"), "tnc.json"), "--start-file",
                        os.path.join(br.run_dir("b"), "mini-system.out"), "--start-pattern", "ble link on"]
    st = {"do": "tnc.plain", "args": ["plain", out, *ports, "--send", "30,255", "--seconds", "500"], "background": True}
    argv, cwd, bg = br.command(job("b", st), st, br.run_dir("b"))
    assert bg and argv == [sys.executable, os.path.join(REPO, "tools", "bench_tnc.py"), "plain", out, *ports,
                           "--send", "30,255", "--seconds", "500"]
    venv = work / "venvs" / "ble" / "bin"
    venv.mkdir(parents=True)
    (venv / "python").write_text("")
    st = {"do": "tnc.serve", "args": ["serve", *ports, "--seconds", "60"], "background": True}
    assert br.command(job("b", st), st, br.run_dir("b"))[0][0] == str(venv / "python")   # hamlet: the one with bleak


def test_other_channel_claim(work):
    w, _ = stage(work, "x.wav", b"RIFF")
    assert br.check_job(job("a", {"do": "pluto", "args": ["send", w, "--hz", "441850000"]}, freq_mhz=441.850)) == []
    assert "70 cm channel" in problems(job("a", {"do": "wait", "seconds": 1}, freq_mhz=146.52))
    assert br.check_job(job("a", {"do": "wait", "seconds": 1}, freq_mhz="bench")) == []


def test_pluto_needs_keeper_fix(work, tmp_path):
    co = work / "worktrees" / "old"
    (co / "tools").mkdir(parents=True)
    (co / "modem").mkdir()
    (co / "tools" / "k6_bench.py").write_text("# before 3a72067\n")
    assert "keeper fix" in problems(job("a", {"do": "pluto", "args": ["quiet"]}, checkout=str(co)))


def test_no_device_paths_keys_or_outside_files(work):
    m, h = stage(work, "m.bin", b"m")
    up = lambda *a: problems(job("a", {"do": "k6.upload", "module": m, "sha256": h, "args": list(a)}))
    assert up("--via", "pluto") == ""
    assert "no device paths" in up("--device", "/dev/ttyUSB2")
    assert "runner's to set" in up("--key-file", "/home/x/k")
    assert "outside ~/blowfang-work" in up("--keep", "/tmp/x.raw")
    assert "above -30" in up("--via", "pluto", "--pluto-gain", "-10")
    assert "bench's rigctld" in up("--rigctld", "otherhost:4532")
    assert "runner's to set" in up("--south-of-line-a")
    assert "outside 430.010" in up("--freq", "146520000")


def test_ic7100_rules(work):
    w, _ = stage(work, "x.wav", b"RIFF")
    ic = lambda *a, **kw: problems(job("a", {"do": "ic7100", "args": list(a)}, **kw))
    assert ic("send", w, "--freq", "440850000") == ""
    assert "needs --freq" in ic("send", w)
    assert "no --no-id" in ic("send", w, "--freq", "440850000", "--no-id")
    assert "outside 0..0.5" in ic("id", ic7100_power_max=1.0)
    assert ic("id", ic7100_power_max=0.5) == ""
    assert ic("stop") == ""


def test_job_shape(work):
    assert "one of" in problems(job("a", {"do": "script", "args": ["go.sh"]}))
    assert "id:" in problems(job("Bad ID", {"do": "wait", "seconds": 1}))
    assert "who:" in problems(job("a", {"do": "wait", "seconds": 1}, who="two words"))
    assert "minutes" in problems(job("a", {"do": "wait", "seconds": 1}, minutes=999))
    assert "checkout" in problems(job("a", {"do": "wait", "seconds": 1}, checkout="/tmp"))
    assert "steps" in problems(job("a"))
    assert "seconds 1.." in problems(job("a", {"do": "logger", "seconds": 99999}))
    assert "plain name" in problems(job("a", {"do": "logger", "seconds": 9, "file": "../x"}))


def fake_atfe(work):
    tc = work / "toolchains" / "ATfE-22.1.0-Linux-x86_64" / "bin"
    tc.mkdir(parents=True)
    for t in ("clang", "ld.lld", "llvm-objcopy", "llvm-nm"):
        (tc / t).write_text("#!/bin/sh\n")
        (tc / t).chmod(0o755)
    return tc


def test_selftest_passes(work, capsys):
    fake_atfe(work)
    assert br.main(["selftest"]) == 0
    assert "PASS" in capsys.readouterr().out


def test_selftest_passes_with_radios_in_service(work, capsys):
    """12-15 evening: the Mini and K6 were in service for the PigAlarm relay, and every new main's
    selftest failed its sample jobs ("add borrow"), so hamlet never installed one. The samples
    are for an idle bench; the live reservations must not count while they're checked"""
    fake_atfe(work)
    for name in ("mini-resident.json", "k6-resident.json"):
        (work / "state" / name).write_text(json.dumps({"on": True, "who": "pigstay", "name": "x"}))
    assert br.resident_state()["on"]
    assert br.main(["selftest"]) == 0
    assert "PASS" in capsys.readouterr().out
    assert br.resident_state()["on"] and br.k6_resident_state()["on"]   # live state untouched


def test_steps_get_the_module_compiler(work, tmp_path, monkeypatch):
    """the service's PATH has no clang: uv380.send / uv380.m17 steps build their module, so the
    steps' env carries the ATfE under BLOWFANG_WORK/toolchains (or $K6_ATFE)"""
    monkeypatch.setenv("PATH", str(tmp_path / "empty"))
    monkeypatch.delenv("K6_ATFE", raising=False)
    assert br.module_tools({"PATH": str(tmp_path / "empty")}) is None
    tc = fake_atfe(work)
    env = br.step_env(job("a"))
    assert env["PATH"].split(os.pathsep)[0] == str(tc)
    other = tmp_path / "other"
    other.mkdir()
    (other / "clang").write_text("")
    env = {"PATH": str(tmp_path / "empty"), "K6_ATFE": str(other)}
    assert br.module_tools(env) == str(other) and env["PATH"].startswith(str(other) + os.pathsep)


def test_selftest_fails_without_the_module_compiler(work, tmp_path, monkeypatch, capsys):
    monkeypatch.setattr(br.shutil, "which", lambda *a, **k: None)
    assert br.main(["selftest"]) == 1
    assert "FAIL  module compiler" in capsys.readouterr().out


# ---- running ----

class Rig:
    def __init__(self, hz=440850000, power=0.0, af=0.05):
        self.hz, self.power, self.af, self.calls = hz, power, af, []

    def __call__(self, *a):
        a = [str(x) for x in a]
        self.calls.append(a)
        if a == ["f"]:
            return str(self.hz)
        if a == ["l", "RFPOWER"]:
            return f"{self.power:.6f}"
        if a[:2] == ["L", "RFPOWER"]:
            self.power = float(a[2])
        if a == ["l", "AF"]:
            return f"{self.af:.6f}"
        if a[:2] == ["L", "AF"]:
            self.af = float(a[2])
        if a[0] == "F":
            self.hz = int(a[1])
        if a == ["m"]:
            return "PKTFM"
        return "RPRT 0"


def fake_command(cmds):
    def command(job, step, rd):
        return cmds[step["do"]], rd, False
    return command


def test_run_job_steps_and_power(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({"ic7100": [sys.executable, "-c", "print('sent')"]}))
    w, _ = stage(work, "x.wav", b"RIFF")
    rig = Rig(power=0.5)
    j = job("a", {"do": "ic7100.tune", "hz": 440850000}, {"do": "ic7100", "args": ["send", w, "--freq", "440850000"]})
    res = br.run_job(j, str(work / "rd"), rig)
    assert res["status"] == "done", res
    assert rig.power == 0.0 and ["L", "RFPOWER", "0"] in rig.calls
    assert "sent" in open(work / "rd" / "runner.log").read()


def test_ic7100_af_sets_the_speaker_and_puts_it_back(work, monkeypatch):
    """the IC-7100 as a sound source at the bench: its speaker up for a step, back as found at the
    job's end even when a later step fails"""
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", "raise SystemExit(3)"]}))
    rig = Rig(af=0.05)
    j = job("a", {"do": "ic7100.tune", "hz": 445850000, "mode": "FM"}, {"do": "ic7100.af", "level": 0.2},
            {"do": "pluto", "args": ["quiet"]}, freq_mhz="bench")
    res = br.run_job(j, str(work / "rd"), rig)
    assert res["status"] == "failed" and res["steps"][2]["rc"] == 3 and ["L", "AF", "0.200"] in rig.calls and rig.af == 0.05
    j["steps"][2]["continue_on_error"] = True
    j["steps"].append({"do": "ic7100.af", "level": "restore"})
    rig = Rig(af=0.1)
    assert br.run_job(j, str(work / "rd2"), rig)["status"] == "done" and rig.af == 0.1
    assert "IC-7100 AF 0.200 (was 0.100 before the job)" in open(work / "rd2" / "runner.log").read()


@pytest.mark.parametrize("level", [0.31, -0.1, "max", None])
def test_ic7100_af_is_limited(work, level):
    probs = br.check_job(job("a", {"do": "ic7100.af", "level": level}))
    assert any("level 0..0.3" in p for p in probs), probs


def test_ic7100_hold_and_frequency(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({"ic7100": [sys.executable, "-c", "pass"]}))
    w, _ = stage(work, "x.wav", b"RIFF")
    j = job("a", {"do": "ic7100", "args": ["send", w, "--freq", "440850000"]})
    os.makedirs(os.path.dirname(br.hold_path()), exist_ok=True)
    open(br.hold_path(), "w").write("Jeff on 20 m")
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "held for Jeff" in res["reason"]
    os.remove(br.hold_path())
    res = br.run_job(j, str(work / "rd2"), Rig(hz=14074000))
    assert res["status"] == "failed" and "outside 430.010" in res["reason"]
    assert br.run_job(j, str(work / "rd3"), Rig())["status"] == "done"


def test_upload_listening_to_the_k6_log_leaves_the_ic7100_alone(work, monkeypatch):
    """k6.upload --via pluto --listen log: the IC-7100 may be held for Jeff and on HF; no rig call"""
    monkeypatch.setattr(br, "command", fake_command({"k6.upload": [sys.executable, "-c", "pass"]}))
    m, h = stage(work, "m.bin", b"m")
    args = ["--via", "pluto", "--listen", "log", "--log", str(work / "k6.log")]
    j = job("a", {"do": "k6.upload", "module": m, "sha256": h, "args": args})
    assert br.check_job(j) == []
    assert "--listen log needs --via pluto" in problems(job("a", {"do": "k6.upload", "module": m, "sha256": h,
                                                                   "args": ["--listen", "log", "--log", "x"]}))
    assert "--listen log needs" in problems(job("a", {"do": "k6.upload", "module": m, "sha256": h,
                                                      "args": ["--via", "pluto", "--listen", "log"]}))
    os.makedirs(os.path.dirname(br.hold_path()), exist_ok=True)
    open(br.hold_path(), "w").write("Jeff on 20 m")
    rig = Rig(hz=14074000)
    assert br.run_job(j, str(work / "rd"), rig)["status"] == "done"
    assert rig.calls == []
    j["steps"][0]["args"] = ["--via", "pluto"]
    assert "held for Jeff" in br.run_job(j, str(work / "rd2"), rig)["reason"]


def test_pluto_chirp_is_a_transmit_step(work):
    ok = lambda *a: problems(job("a", {"do": "pluto", "args": ["chirp"] + list(a)}))
    assert ok("--follow", str(work / "k6.log")) == ""
    assert "above -30" in ok("--gain", "-20")


def test_pluto_ft8_is_a_transmit_step(work):
    ok = lambda *a: problems(job("a", {"do": "pluto", "args": ["ft8"] + list(a)}))
    assert ok("--follow", str(work / "k6.log"), "--out", str(work / "ft8s")) == ""
    assert "above -30" in ok("--gain", "-25")


def test_failed_step_stops_the_job(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", "raise SystemExit(3)"]}))
    j = job("a", {"do": "pluto", "args": ["quiet"]}, {"do": "wait", "seconds": 0})
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and len(res["steps"]) == 1 and res["steps"][0]["rc"] == 3
    j["steps"][0]["continue_on_error"] = True
    assert br.run_job(j, str(work / "rd2"), Rig())["status"] == "done"


def test_cancel_stops_the_step_with_sigterm(work, monkeypatch):
    marker = work / "got-term"
    code = ("import signal,sys,time\n"
            f"signal.signal(signal.SIGTERM, lambda *a: (open({str(marker)!r},'w').write('unkeyed'), sys.exit(0)))\n"
            "time.sleep(60)\n")
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", code]}))
    t0 = time.time()
    res = br.run_job(job("a", {"do": "pluto", "args": ["quiet"]}), str(work / "rd"), Rig(),
                     cancelled=lambda: time.time() - t0 > 1.0)
    assert res["status"] == "cancelled"
    assert marker.read_text() == "unkeyed"
    assert time.time() - t0 < 30


def test_job_end_stops_its_background_logger(work, monkeypatch):
    """a failed or cancelled job's background steps stop with it, and a logger always does"""
    def command(job, step, rd):
        return [sys.executable, "-c", "import time; time.sleep(60)"], rd, step["do"] in ("logger", "pluto")
    monkeypatch.setattr(br, "command", command)
    monkeypatch.setattr(br.kb, "serial_owner", lambda: {"who": "t1"})
    rx = {"do": "pluto", "args": ["rx", "c.cf32", "--hz", "441900000", "--seconds", "60"], "background": True}
    j = job("a", {"do": "logger", "seconds": 60, "file": "k6.log"}, rx, {"do": "wait", "pattern": "never", "seconds": 1})
    n = len(br.BACKGROUND)
    t0 = time.time()
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed", res
    assert all(p.poll() is not None for p in br.BACKGROUND[n:]) and len(br.BACKGROUND) == n + 2
    assert time.time() - t0 < 30
    assert "stopping the job's background logger" in open(work / "rd" / "runner.log").read()


def test_changed_file_refused_at_run_time(work):
    p, h = stage(work, "k.bin", KEY)
    j = job("a", {"do": "k6.update", "image": p, "sha256": h, "commit": "8a78fb5"}, identify=False)
    open(p, "ab").write(b"x")
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "sha256 differs" in res["reason"]


def test_dirty_checkout_refused(work, monkeypatch):
    monkeypatch.setattr(br, "checkout_clean", lambda co: (False, "changed files: M tools/k6_upload.py"))
    res = br.run_job(job("a", {"do": "wait", "seconds": 0}), str(work / "rd"), Rig())
    assert res["status"] == "refused" and "not clean" in res["reason"]


def test_wait_for_pattern(work):
    rd = work / "rd"
    rd.mkdir()
    (rd / "k6.log").write_text("K6 BOOT build=1\n")
    assert br.run_job(job("a", {"do": "wait", "pattern": "K6 BOOT", "seconds": 5}), str(rd), Rig())["status"] == "done"
    r = br.run_job(job("a", {"do": "wait", "pattern": "NEVER", "seconds": 1}), str(rd), Rig())
    assert r["status"] == "failed"


# ---- armed tests (docs/armed-tests.md: the module's ARM lines, c/common/arm.h) ----

def test_arm_step_checks(work):
    assert problems(job("a", {"do": "arm", "file": "mini-system.out", "seconds": 1800})) == ""
    assert problems(job("a", {"do": "arm", "until": "ready", "ready_s": 60})) == ""
    assert "seconds 10.." in problems(job("a", {"do": "arm", "seconds": 5000}))
    assert "until is ready or go" in problems(job("a", {"do": "arm", "until": "soon"}))
    assert "plain name" in problems(job("a", {"do": "arm", "file": "../k6.log"}))
    assert "ready_s 10.." in problems(job("a", {"do": "arm", "ready_s": 3}))


def test_nothing_is_sent_before_the_go(work):
    w, h = stage(work, "x.wav", b"RIFF")
    send = {"do": "pluto", "args": ["send", w, "--hz", "440850000", "--gain", "-40"]}
    arm = {"do": "arm", "file": "mini-system.out"}
    assert "sends before the go" in problems(job("a", send, arm))
    assert problems(job("a", arm, send)) == ""
    assert problems(job("a", dict(send, go=True), arm, send)) == ""          # the DTMF go itself
    assert problems(job("a", dict(arm, until="ready"), send)) == ""          # cable out: until ready, then cue
    rx = {"do": "pluto", "args": ["rx", "c.cf32", "--hz", "440850000", "--seconds", "60"], "background": True}
    assert problems(job("a", rx, arm, send)) == ""                           # receiving is fine


def later(path, *lines, after=0.5):
    """the module's lines, said one after another (a radio talking while the step waits)"""
    import threading

    def go():
        for ln in lines:
            time.sleep(after)
            with open(path, "a") as f:
                f.write(ln + "\n")
    t = threading.Thread(target=go, daemon=True)
    t.start()
    return t


def test_arm_waits_for_the_go_and_stamps_the_times(work, monkeypatch):
    """the ready line, then the go: arm.json has both times as the runner saw them, and the next
    step (the sender) starts at once, with its start and its distance from the go"""
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", "print('sent')"]}))
    rd = work / "rd"
    rd.mkdir()
    later(rd / "mini-system.out", "ARM ready name=FSTV go=UP dtmf=1 cue=0 wait_s=1800",
          "ARM go via=key s=1")
    j = job("a", {"do": "arm", "file": "mini-system.out", "seconds": 60}, {"do": "pluto", "args": ["quiet"]})
    res = br.run_job(j, str(rd), Rig())
    assert res["status"] == "done", res
    a = json.load(open(rd / "arm.json"))
    assert a["phase"] == "go" and a["via"] == "key" and a["name"] == "FSTV" and a["go_key"] == "UP"
    assert a["armed_utc"] <= a["go_utc"] and a["next"]["do"] == "pluto quiet" and 0 <= a["go_to_next_s"] <= 2
    log = open(rd / "runner.log").read()
    assert "ARMED " in log and "GO " in log and "sent" in log


def test_arm_takes_the_go_from_the_radios_own_clock(work):
    """the hands-free go (arm-mini-dtmf-b, 12-14): the Pluto step sent DTMF 1 and the module said its
    go during that step, 5 s before the next arm step read it. arm.json keeps the line's own time"""
    rd = work / "rd"
    rd.mkdir()
    ctx = br.Ctx(job("a"), str(rd))
    out = rd / "mini-system.out"
    out.write_text("   module 17:32:36.667: ARM ready name=ARMGO go=UP dtmf=1 cue=1 wait_s=600\n")
    now = datetime.datetime(2026, 12, 14, 17, 32, 40)
    assert br.arm_line_utc(out.read_text(), out.read_text().index("ARM"), now) == "2026-12-14T17:32:36Z"
    assert br.arm_step(ctx, {"do": "arm", "file": "mini-system.out", "until": "ready"}) == (0, None)
    with open(out, "a") as f:
        f.write("   module 17:32:41.982: ARM go via=dtmf s=5\n")
    assert br.arm_step(ctx, {"do": "arm", "file": "mini-system.out", "seconds": 10}) == (0, None)
    a = json.load(open(rd / "arm.json"))
    assert a["go_utc"][11:] == "17:32:41Z" and a["via"] == "dtmf" and a["seen_utc"] >= a["go_utc"]
    # a line with no clock: the ready time plus the module's own count
    assert br.arm_line_utc("K6 MOD say ARM go via=key s=3", 11, now) is None
    assert br.arm_after("2026-12-14T17:31:52Z", "6") == "2026-12-14T17:31:58Z"
    # just after midnight, a line from before it is yesterday's
    assert br.arm_line_utc("23:59:58Z ARM go", 10, datetime.datetime(2026, 12, 15, 0, 0, 3)) == "2026-12-14T23:59:58Z"


def test_arm_no_go_sends_nothing(work, monkeypatch):
    """the module's "ARM no" (EXIT, the cable's stop, its own time up) fails the step: the sends after
    it never run"""
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", "print('PLUTO-SENT')"]}))
    rd = work / "rd"
    rd.mkdir()
    later(rd / "k6.log", "K6 MOD say ARM ready name=KEYGO go=any dtmf=1 cue=0 wait_s=2400",
          "K6 MOD say ARM no via=cancel")
    res = br.run_job(job("a", {"do": "arm", "seconds": 60}, {"do": "pluto", "args": ["quiet"]}), str(rd), Rig())
    assert res["status"] == "failed" and len(res["steps"]) == 1 and "no go (cancel)" in res["reason"]
    assert json.load(open(rd / "arm.json"))["phase"] == "no"
    assert "PLUTO-SENT" not in open(rd / "runner.log").read()


def test_arm_skips_the_stopped_modules_no(work):
    """v3a (12-14): the job's stop step ended an earlier armed module, which said "ARM no via=stop"
    in the same file before the new module was up; the arm step waits for the new module's ready"""
    rd = work / "rd"
    rd.mkdir()
    ctx = br.Ctx(job("a"), str(rd))
    old = datetime.datetime.now(datetime.timezone.utc) - datetime.timedelta(seconds=30)
    (rd / "mini-system.out").write_text(f"   module {old:%H:%M:%S}.569: ARM no via=stop\n")
    later(rd / "mini-system.out", "ARM ready name=DATV go=UP dtmf=1 cue=0 wait_s=1800", "ARM go via=key s=1")
    assert br.arm_step(ctx, {"do": "arm", "file": "mini-system.out", "seconds": 30}) == (0, None)
    assert json.load(open(rd / "arm.json"))["phase"] == "go"


def test_cancelled_job_stops_its_mini_module(work, monkeypatch):
    """a cancelled job's Mini module (armed and waiting) runs on in the radio when its tool is
    stopped, so the job ends by sending the Mini's stop (v2b, v3f 12-14)"""
    calls, up = [], []
    monkeypatch.setattr(br, "mini_mod_bg", lambda ctx, step, env: up.append(1) or subprocess.Popen(
        [sys.executable, "-c", "import time; time.sleep(60)"], start_new_session=True))
    monkeypatch.setattr(br, "mini_step", lambda ctx, step, env, timeout: calls.append(step) or (0, None))
    rd = work / "rd"
    rd.mkdir()
    m = work / "m.m5u"
    m.write_bytes(b"M5U0" + bytes(60))
    j = job("a", {"do": "mini.system", "ask": "mod", "module": str(m), "seconds": 600, "timeout": 640,
                  "sha256": hashlib.sha256(m.read_bytes()).hexdigest(), "background": True},
            {"do": "arm", "file": "mini-system.out", "ready_s": 10})
    res = br.run_job(j, str(rd), Rig(), cancelled=lambda: bool(up))   # cancelled while it waits armed
    assert res["status"] == "cancelled" and len(res["steps"]) == 2
    assert [c.get("ask") for c in calls] == ["stop"]
    assert "the job's Mini module stopped" in open(rd / "runner.log").read()


def test_arm_without_a_ready_line_fails(work):
    rd = work / "rd"
    rd.mkdir()
    ctx = br.Ctx(job("a"), str(rd))
    (rd / "k6.log").write_text("K6 MOD say keygo armed\n")
    rc, why = br.arm_step(ctx, {"do": "arm", "ready_s": 1})
    assert rc == 1 and "no ARM ready line" in why
    assert json.load(open(rd / "arm.json"))["phase"] == "failed"


def test_arm_go_expires(work):
    rd = work / "rd"
    rd.mkdir()
    ctx = br.Ctx(job("a"), str(rd))
    (rd / "k6.log").write_text("K6 MOD say ARM ready name=KEYGO go=any dtmf=1 cue=0 wait_s=2400\n")
    rc, why = br.arm_step(ctx, {"do": "arm", "seconds": 1})
    assert rc == 1 and "no go within 1 s" in why
    assert json.load(open(rd / "arm.json"))["phase"] == "expired"


def test_arm_with_the_cable_out_takes_the_cue_as_the_go(work, monkeypatch):
    """a test run with the cable out: `arm` until ready (the cable still in), then `pluto cue`; the
    burst the Pluto heard is the go, and its time goes into arm.json. A second armed module in the
    same file starts from where the first left off"""
    heard = ("print('cue: listening on 440850000 Hz up to 1700 s'); "
             "print('16:20:03Z cue: heard a burst of 0.4 s, ADC peak 9 of 2047 (not a cue: ignored)'); "
             "print('16:20:05Z cue: heard a burst of 2.6 s, ADC peak 300 of 2047')")
    monkeypatch.setattr(br, "command", fake_command({"pluto": [sys.executable, "-c", heard]}))
    rd = work / "rd"
    rd.mkdir()
    (rd / "mini-system.out").write_text("ARM ready name=FSTV go=UP dtmf=1 cue=1 wait_s=1800\n")
    cue = {"do": "pluto", "args": ["cue", "x.wav", "--hz", "440850000", "--listen-hz", "440850000", "--delay-s", "2"]}
    monkeypatch.setattr(br, "check_step", lambda *a: None)       # (the WAV's own checks: test_pluto_rules)
    res = br.run_job(job("a", {"do": "arm", "file": "mini-system.out", "until": "ready"}, cue), str(rd), Rig())
    assert res["status"] == "done", res
    a = json.load(open(rd / "arm.json"))
    assert a["phase"] == "go" and a["via"] == "cue" and a["go_utc"].endswith("T16:20:05Z") and a["cue_s"] == 2.6
    assert a["go_to_next_s"] == 2
    ctx = br.Ctx(job("b"), str(rd))
    ctx.arm_pos[str(rd / "mini-system.out")] = os.path.getsize(rd / "mini-system.out")
    later(rd / "mini-system.out", "ARM ready name=TWO go=UP dtmf=-1 cue=0 wait_s=60", "ARM go via=key s=0")
    assert br.arm_step(ctx, {"do": "arm", "file": "mini-system.out", "seconds": 30}) == (0, None)
    assert json.load(open(rd / "arm.json"))["name"] == "TWO"


# ---- the queue ----

def test_submit_refuses_and_queues(work):
    assert br.submit(job("a", {"do": "script"}))
    assert not os.listdir(br.qdir("incoming"))
    assert br.submit(job("a", {"do": "wait", "seconds": 0})) == []
    assert "already" in " ".join(br.submit(job("a", {"do": "wait", "seconds": 0})))


def test_serve_runs_claims_and_releases(work):
    br.submit(job("a", {"do": "wait", "seconds": 0}))
    seen = []
    claim = lambda who, m, what, hz=None: seen.append(("claim", who, hz))
    release = lambda who: seen.append(("release", who))
    assert br.serve_once(Rig(), claim=claim, release=release)
    assert seen == [("claim", "t1", 440850000), ("release", "t1")]
    assert os.path.exists(os.path.join(br.qdir("done"), "a.json"))
    assert json.load(open(os.path.join(br.run_dir("a"), "result.json")))["status"] == "done"
    assert not br.serve_once(Rig(), claim=claim, release=release)


def test_serve_waits_for_a_busy_channel_then_gives_up(work):
    kb.claim("other", 30, "busy", hz=440_850_000)
    br.submit(job("a", {"do": "wait", "seconds": 0}, wait_bench_min=1))
    assert not br.serve_once(Rig())
    assert os.path.exists(os.path.join(br.qdir("incoming"), "a.json"))
    later = lambda: time.time() + 120
    assert not br.serve_once(Rig(), now=later)
    assert os.path.exists(os.path.join(br.qdir("failed"), "a.json"))


def test_busy_channel_lets_another_channel_run(work):
    kb.claim("other", 30, "busy", hz=440_850_000)
    br.submit(job("a", {"do": "wait", "seconds": 0}))
    br.submit(job("b", {"do": "wait", "seconds": 0}, who="t2", freq_mhz=441.850))
    assert br.serve_once(Rig())
    assert os.path.exists(os.path.join(br.qdir("done"), "b.json"))
    assert os.path.exists(os.path.join(br.qdir("incoming"), "a.json"))
    assert [c["who"] for c in kb.claims()] == ["other"]


def test_pause_cancel_not_before_and_repeat(work):
    br.submit(job("a", {"do": "wait", "seconds": 0}, not_before="2099-01-01T00:00:00Z"))
    assert not br.serve_once(Rig())
    br.main(["cancel", "a", "--by", "test"])
    assert not br.serve_once(Rig())
    assert os.path.exists(os.path.join(br.qdir("cancelled"), "a.json"))
    br.main(["pause", "night"])
    until = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 3 * 3600))
    br.submit(job("r", {"do": "wait", "seconds": 0}, repeat={"every_min": 45, "until": until}))
    assert not br.serve_once(Rig())
    br.main(["resume"])
    assert br.serve_once(Rig())
    nxt = json.load(open(os.path.join(br.qdir("incoming"), "r-r1.json")))
    assert br.parse_utc(nxt["not_before"]) - time.time() == pytest.approx(45 * 60, abs=10)


def test_repeat_gets_its_own_run_folder(work):
    rd = br.run_dir("cap")
    j = job("cap", {"do": "pluto", "args": ["rx", os.path.join(rd, "m.cf32"), f"--out={rd}/m.json", "--hz", "441900000"]},
            {"do": "wait", "seconds": 0, "file": "k6.log"})
    nj = br.retarget(j, rd, br.run_dir("cap-r1"))
    assert nj["steps"][0]["args"] == ["rx", os.path.join(br.run_dir("cap-r1"), "m.cf32"),
                                      f"--out={br.run_dir('cap-r1')}/m.json", "--hz", "441900000"]
    assert j["steps"][0]["args"][1] == os.path.join(rd, "m.cf32")          # the first run's job unchanged
    assert br.retarget(j, br.run_dir("cap-r1"), br.run_dir("cap-r2")) == j  # nothing of r1's in it
    until = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 3 * 3600))
    br.finish(dict(nj, id="cap-r1", repeat={"every_min": 45, "until": until}), {"id": "cap-r1", "status": "done"}, "done")
    r2 = json.load(open(os.path.join(br.qdir("incoming"), "cap-r2.json")))
    assert r2["steps"][0]["args"][1] == os.path.join(br.run_dir("cap-r2"), "m.cf32")


def test_stale_running_job_marked_failed(work, capsys, monkeypatch):
    br.ensure_dirs()
    br.put_json(br.qdir("running.json"), {"id": "x", "who": "t1", "since": "?", "job": job("x", {"do": "wait"})})
    monkeypatch.setattr(br, "serve_once", lambda **kw: br.STOPPING.append(1) or False)
    br.main(["serve", "--every", "0"])
    assert "stopped during" in json.load(open(os.path.join(br.qdir("failed"), "x.json")))["result"]["reason"]


def test_command_lines(work):
    j = job("a")
    rd = str(work / "rd")
    m, h = stage(work, "m.bin", b"m")
    argv, _, bg = br.command(j, {"do": "k6.upload", "module": m, "args": ["--via", "pluto"]}, rd)
    assert argv[2] == os.path.realpath(m) and argv[3:5] == ["--key-file", br.key_path()] and not bg
    argv, _, bg = br.command(j, {"do": "logger", "seconds": 900, "file": "k6.log"}, rd)
    assert bg and argv[2:5] == ["serial-hold", "t1", "--"] and "/dev/k6cable" in argv
    argv, _, _ = br.command(j, {"do": "pluto", "args": ["quiet"]}, rd)
    assert argv[-3:] == ["--as", "t1", "quiet"]
    argv, _, _ = br.command(j, {"do": "k6.flash", "image": m}, rd)
    assert argv[2:6] == ["--port", "/dev/k6cable", "--key-file", br.key_path()] and argv[6] == "flash"


# ---- the UV-380 steps ----

def uv_job(*steps, freq_mhz=441.850):
    return job("u", *steps, freq_mhz=freq_mhz)


def test_uv380_commands_checked(work):
    ok = uv_job({"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2", "phy fsk", "phy ysf", "phy m17", "trim 6350",
                                              "gain 6", "emph 0", "tune"]}, {"do": "uv380.send"})
    assert br.check_job(ok) == []
    for c, want in (("power 1000", "not a UV-380 bench command"), ("wr 40020018 1", "not a UV-380"),
                    ("c6w 10 66", "not a UV-380"), ("trim 9000", "trim -8000..8000"),
                    ("gain 20", "gain -12..15"), ("freq 446000", "441850 and 440850"),
                    ("freq 440850", "outside the job's claim")):
        assert want in problems(uv_job({"do": "uv380.cmd", "args": [c]})), c
    assert "takes no args" in problems(uv_job({"do": "uv380.send", "args": ["x"]}))
    assert br.check_job(uv_job({"do": "uv380.cmd", "args": ["freq 440850"]}, freq_mhz=440.850)) == []


class Radio:
    """the UV-380's answers to uv380_probe: tune and listen lines from its state"""

    def __init__(self, pwr="0", freq="441850", listen="1", tuneline=True):
        self.st = dict(pwr=pwr, zero="1", trim="5745", gain="6", emph="0", freq=freq)
        self.listen, self.tuneline, self.sent = listen, tuneline, []

    def __call__(self, ctx, cmds, env, timeout=60.0):
        out = []
        for c in cmds:
            self.sent.append(c)
            k, _, v = c.partition(" ")
            if k == "listen" and v:
                self.listen = v
            elif k == "power":
                self.st["pwr"] = v
            elif k in self.st:
                self.st[k] = v
            if k == "listen":
                out.append(f"listen on={self.listen} running=0")
            elif self.tuneline:
                f = "" if self.st["freq"] is None else f" freq={self.st['freq']}"
                out.append("tune lvl=16000 fs=48000 " + " ".join(
                    f"{x}={self.st[x]}" for x in ("emph", "trim", "zero", "pwr", "gain")) + f)
        return "\n".join(out) + "\n"


def test_uv380_cmd_reads_back(work, monkeypatch):
    radio = Radio()
    monkeypatch.setattr(br, "uv380_probe", radio)
    j = uv_job({"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2"]})
    assert br.run_job(j, str(work / "rd"), Rig())["status"] == "done"
    assert radio.sent[:3] == ["listen 0", "power 0", "zero 2"] and radio.listen == "0"
    stuck = Radio()
    monkeypatch.setattr(br, "uv380_probe", lambda ctx, cmds, env, timeout=60.0:
                        stuck(ctx, [c for c in cmds if not c.startswith("zero")], env))
    res = br.run_job(j, str(work / "rd2"), Rig())
    assert res["status"] == "failed" and "reads back zero=1" in res["reason"]
    monkeypatch.setattr(br, "uv380_probe", Radio(tuneline=False))
    res = br.run_job(j, str(work / "rd3"), Rig())
    assert res["status"] == "failed" and "no tune line" in res["reason"]


def test_uv380_send_only_at_power_0_on_its_channel(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append(argv), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    j = uv_job({"do": "uv380.send"})
    for radio, want in ((Radio(pwr="1000"), "sends only at power 0"),
                        (Radio(freq="440850"), "outside the job's claim"),
                        (Radio(freq=None), "no freq=")):
        monkeypatch.setattr(br, "uv380_probe", radio)
        res = br.run_job(j, str(work / "rd"), Rig())
        assert res["status"] == "failed" and want in res["reason"], (want, res)
    assert ran == []
    monkeypatch.setattr(br, "uv380_probe", Radio())
    assert br.run_job(j, str(work / "rd2"), Rig())["status"] == "done"
    argv = ran[0]
    assert argv[2:4] == ["mod", "/dev/uv380"] and argv[4].endswith("firmware/uv380-openrtx/mod/txreq.c")
    assert argv[5:7] == ["--key-file", br.key_path()]


def test_uv380_m17_checked(work):
    for plan in br.UV380_M17_PLANS:
        assert br.check_job(uv_job({"do": "uv380.m17", "args": [plan]})) == [], plan
    for args in ([], ["x"], ["sms", "voice"], ["../txreq"]):
        assert "one plan" in problems(uv_job({"do": "uv380.m17", "args": args})), args


def test_uv380_m17_sends_the_checkouts_module_at_power_0(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append(argv), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    j = uv_job({"do": "uv380.m17", "args": ["sms"]})
    monkeypatch.setattr(br, "uv380_probe", Radio(pwr="1000"))
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "sends only at power 0" in res["reason"] and ran == []
    monkeypatch.setattr(br, "uv380_probe", Radio())
    assert br.run_job(j, str(work / "rd2"), Rig())["status"] == "done"
    argv = ran[0]
    assert argv[2:4] == ["mod", "/dev/uv380"] and argv[4].endswith("firmware/uv380-openrtx/mod/c6m17tx_sms.c")
    assert argv[5:7] == ["--key-file", br.key_path()] and argv[-2:] == ["--run-timeout", "45"]


def test_uv380_ysf_checked(work):
    for plan in br.UV380_YSF_PLANS:
        assert br.check_job(uv_job({"do": "uv380.ysf", "args": [plan]})) == [], plan
    for args in ([], ["x"], ["dn", "data"], ["../txreq"], ["c6ysftx_dn.c"]):
        assert "one plan" in problems(uv_job({"do": "uv380.ysf", "args": args})), args


def test_uv380_ysf_sends_the_checkouts_module_at_power_0(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append(argv), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    j = uv_job({"do": "uv380.ysf", "args": ["dn"]})
    monkeypatch.setattr(br, "uv380_probe", Radio(pwr="1000"))
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "sends only at power 0" in res["reason"] and ran == []
    monkeypatch.setattr(br, "uv380_probe", Radio())
    assert br.run_job(j, str(work / "rd2"), Rig())["status"] == "done"
    argv = ran[0]
    assert argv[2:4] == ["mod", "/dev/uv380"] and argv[4].endswith("firmware/uv380-openrtx/mod/c6ysftx_dn.c")
    assert argv[5:7] == ["--key-file", br.key_path()] and argv[-2:] == ["--run-timeout", "45"]


def test_uv380_ysf_echo_waits_for_calls(work, monkeypatch):
    """the echo plan (the FTM parrot) listens up to 15 min for calls: its module runs that long, the
    step's own timeout set by the job; the same power 0 read-back first"""
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append((argv, timeout)), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    monkeypatch.setattr(br, "uv380_probe", Radio())
    j = uv_job({"do": "uv380.ysf", "args": ["echo"], "timeout": 1000})
    j["minutes"] = 20
    assert br.check_job(j) == []
    assert br.run_job(j, str(work / "rd"), Rig())["status"] == "done"
    argv, timeout = ran[0]
    assert argv[4].endswith("firmware/uv380-openrtx/mod/c6ysftx_echo.c")
    assert argv[-2:] == ["--run-timeout", "960"] and timeout >= 960


def test_uv380_sotto_checked(work):
    for air in br.UV380_SOTTO_AIRS:
        for extra in ([], ["dry"]):
            assert br.check_job(uv_job({"do": "uv380.sotto", "args": [air] + extra})) == [], (air, extra)
    for args in ([], ["x"], ["m17", "live"], ["m17", "dry", "dry"], ["../txreq.c"], ["c6sotto_m17.c"]):
        assert "one of m17" in problems(uv_job({"do": "uv380.sotto", "args": args})), args


def test_uv380_sotto_sends_the_checkouts_module_at_power_0(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append(argv), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    j = uv_job({"do": "uv380.sotto", "args": ["ysf"]})
    monkeypatch.setattr(br, "uv380_probe", Radio(pwr="1000"))
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "sends only at power 0" in res["reason"] and ran == []
    monkeypatch.setattr(br, "uv380_probe", Radio())
    assert br.run_job(j, str(work / "rd2"), Rig())["status"] == "done"
    assert ran[0][4].endswith("firmware/uv380-openrtx/mod/c6sotto_ysf.c")
    j = uv_job({"do": "uv380.sotto", "args": ["dmr", "dry"]})
    assert br.run_job(j, str(work / "rd3"), Rig())["status"] == "done"
    assert ran[1][4].endswith("firmware/uv380-openrtx/mod/c6sotto_dmr_dry.c")


def test_uv380_air_checked(work):
    for air in br.UV380_AIR_AIRS:
        for extra in br.UV380_AIR_EXTRAS:
            assert br.check_job(uv_job({"do": "uv380.air", "args": [air] + extra})) == [], (air, extra)
    for args in ([], ["x"], ["m17", "live"], ["m17", "dry", "test"], ["m17", "test", "test"], ["p25"], ["dsr"]):
        assert "one of m17" in problems(uv_job({"do": "uv380.air", "args": args})), args


class AirRadio(Radio):
    """Radio, and the image's air command answering ret"""

    def __init__(self, ret=0x50, **kw):
        super().__init__(**kw)
        self.ret = ret

    def __call__(self, ctx, cmds, env, timeout=60.0):
        if cmds[:1] and cmds[0].startswith("air "):
            self.sent.append(cmds[0])
            return "mod say sotto m17 sf=4/4\nmod say sotto done\n" + (
                "" if self.ret is None else f"ok air ret={self.ret}\n")
        return super().__call__(ctx, cmds, env, timeout)


def test_uv380_air_sends_from_the_image_at_power_0_with_the_fm_trim(work, monkeypatch):
    j = uv_job({"do": "uv380.air", "args": ["ysf", "test"]})
    radio = AirRadio(pwr="1000")
    monkeypatch.setattr(br, "uv380_probe", radio)
    res = br.run_job(j, str(work / "rd"), Rig())
    assert res["status"] == "failed" and "sends only at power 0" in res["reason"]
    assert not [c for c in radio.sent if c.startswith("air")]
    radio = AirRadio()
    radio.st["trim"] = "-580"           # set for a raw-mode module: the image would go 6.7 kHz lower
    monkeypatch.setattr(br, "uv380_probe", radio)
    res = br.run_job(j, str(work / "rd2"), Rig())
    assert res["status"] == "failed" and "set the FM trim" in res["reason"]
    assert not [c for c in radio.sent if c.startswith("air")]
    radio = AirRadio()
    monkeypatch.setattr(br, "uv380_probe", radio)
    assert br.run_job(j, str(work / "rd3"), Rig())["status"] == "done"
    assert radio.sent[-1] == "air ysf test"
    for ret, why in ((-2, "air ret=-2"), (None, "no 'ok air' line")):
        monkeypatch.setattr(br, "uv380_probe", AirRadio(ret=ret))
        res = br.run_job(j, str(work / f"rd{ret}"), Rig())
        assert res["status"] == "failed" and why in res["reason"], (ret, res)


def test_uv380_voice_checked(work):
    for plan in br.UV380_VOICE_PLANS:
        assert br.check_job(uv_job({"do": "uv380.voice", "args": [plan]})) == [], plan
    for args in ([], ["x"], ["pn", "msg"], ["../txreq.c"], ["c6vcheck.c"]):
        assert "one plan" in problems(uv_job({"do": "uv380.voice", "args": args})), args


def test_uv380_voice_sends_the_checkouts_module_at_power_0(work, monkeypatch):
    """every voice plan, even the two that never key (check, dry), goes through the same read-back"""
    monkeypatch.setattr(br, "command", fake_command({}))
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: (ran.append(argv), (0, None))[1])
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    for plan in ("check", "pn"):
        j = uv_job({"do": "uv380.voice", "args": [plan]})
        monkeypatch.setattr(br, "uv380_probe", Radio(pwr="1000"))
        res = br.run_job(j, str(work / f"rd-{plan}"), Rig())
        assert res["status"] == "failed" and "sends only at power 0" in res["reason"] and ran == []
    for plan, mod in br.UV380_VOICE_PLANS.items():
        monkeypatch.setattr(br, "uv380_probe", Radio())
        assert br.run_job(uv_job({"do": "uv380.voice", "args": [plan]}), str(work / f"rd2-{plan}"),
                          Rig())["status"] == "done"
        argv = ran.pop()
        assert argv[2:4] == ["mod", "/dev/uv380"] and argv[4].endswith("firmware/uv380-openrtx/mod/" + mod)
        assert argv[5:7] == ["--key-file", br.key_path()] and argv[-2:] == ["--run-timeout", "45"]


def test_uv380_rx_checked(work):
    for plan in br.UV380_RX_PLANS:
        assert br.check_job(uv_job({"do": "uv380.rx", "args": [plan], "background": True})) == [], plan
    for args in ([], ["x"], ["tap", "phy"], ["../c6m17tx_bert.c"], ["c6fmtap.c"]):
        assert "one plan" in problems(uv_job({"do": "uv380.rx", "args": args})), args


def test_uv380_rx_modules_load_as_openrtx_modules():
    """uv380_i2sprobe.py mod refuses a file that doesn't include ortx_mod.h itself (11-18: c6m17rx_tap.c)"""
    from modem import uv380mod
    for mod in br.UV380_RX_PLANS.values():
        path = os.path.join(REPO, *br.uv380_rx_module("tap")[:-1], mod)
        assert uv380mod.source_table(path) == "openrtx", mod


def test_uv380_rx_modules_never_key():
    for mod in br.UV380_RX_PLANS.values():
        src = open(os.path.join(REPO, *br.uv380_rx_module("tap")[:-1], mod)).read()
        for inc in re.findall(r'#include "(\w+\.c)"', src):
            src += open(os.path.join(REPO, "firmware", "uv380-openrtx", "mod", inc)).read()
        for word in ("tx_tone", "tx_mic", "c6key.h", "0x60, 0x80", "0x41, 0x80"):
            assert word not in src, (mod, word)


def test_uv380_rx_runs_the_checkouts_module_in_the_background(work, monkeypatch):
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/uv380")
    j = uv_job({"do": "uv380.rx", "args": ["phy"], "background": True})
    argv, _, bg = br.command(j, j["steps"][0], str(work / "rd"))
    assert bg and argv[2:4] == ["mod", "/dev/uv380"]
    assert argv[4].endswith("firmware/uv380-openrtx/mod/c6phyrx.c")
    assert argv[5:7] == ["--key-file", br.key_path()] and argv[7:9] == ["--log", str(work / "rd" / "uv380.log")]
    _, _, bg = br.command(j, {"do": "uv380.rx", "args": ["tap"]}, str(work / "rd"))
    assert not bg


def test_job_waits_for_its_background_receive_module(work, monkeypatch):
    """the UV-380's port stays the job's until a background uv380.rx ends"""
    def command(job, step, rd):
        return [sys.executable, "-c", "import time; time.sleep(4)"], rd, True
    monkeypatch.setattr(br, "command", command)
    t0 = time.monotonic()
    res = br.run_job(uv_job({"do": "uv380.rx", "args": ["tap"], "background": True}), str(work / "rd"), Rig())
    assert res["status"] == "done", res
    assert time.monotonic() - t0 >= 3.5
    for p in br.BACKGROUND:
        p.wait()


def test_pluto_background_only_to_receive(work):
    j = job("a")
    rd = str(work / "rd")
    rx = {"do": "pluto", "args": ["rx", "cap.cf32", "--hz", "441900000", "--seconds", "30"], "background": True}
    assert br.check_job(job("p", rx)) == []
    argv, _, bg = br.command(j, rx, rd)
    assert bg and argv[-6:] == rx["args"]
    send = {"do": "pluto", "args": ["send", "x.wav", "--gain", "-60"], "background": True}
    assert "only a Pluto rx" in problems(job("p", send))
    _, _, bg = br.command(j, dict(send), rd)
    assert not bg


def test_background_pluto_rx_needs_no_k6_cable(work, monkeypatch):
    """a background Pluto rx passes while it runs (11-17: it was checked like a logger, for the K6
    cable, and failed every time); one that exits with an error fails the job"""
    def command(job, step, rd):
        return [sys.executable, "-c", step["args"][1]], rd, True
    monkeypatch.setattr(br, "command", command)
    monkeypatch.setattr(br.kb, "serial_owner", lambda: None)
    rx = {"do": "pluto", "args": ["rx", "import time; time.sleep(4)"], "background": True}
    res = br.run_job(job("p", rx), str(work / "rd"), Rig())
    assert res["status"] == "done", res
    bad = {"do": "pluto", "args": ["rx", "raise SystemExit(3)"], "background": True}
    res = br.run_job(job("p", bad), str(work / "rd2"), Rig())
    assert res["status"] == "failed" and "background pluto exited 3" in res["reason"], res
    for p in br.BACKGROUND:
        p.wait()


def test_uv380_port_by_usb_ids(work, monkeypatch):
    monkeypatch.delenv("UV380_DEV", raising=False)
    monkeypatch.setattr(br.glob, "glob", lambda pat: [])
    with pytest.raises(br.Refused, match="0 ports with USB ids 0483:5740"):
        br.uv380_port()
    monkeypatch.setenv("UV380_DEV", "/dev/x")
    assert br.uv380_port() == "/dev/x"


def test_unit_and_install(work):
    assert "bench_runner.py serve" in br.unit_text()
    br.main(["install"])
    for f in ("bench_runner.py", "k6_bench.py", "k6-reset-trigger.sh"):
        assert os.access(os.path.join(work, "bin", f), os.X_OK)
    out = subprocess.run([sys.executable, os.path.join(work, "bin", "bench_runner.py"), "status"],
                         capture_output=True, text=True, env=dict(os.environ))
    assert "NOT running" in out.stdout


def test_key_file_is_hex_text(work):
    assert br.read_key() == KEY
    open(br.key_path(), "wb").write(KEY)          # raw bytes are not a key file
    assert br.read_key() is None
    p, h = stage(work, "k.bin", KEY)
    assert "no module key" in problems(job("a", {"do": "k6.update", "image": p, "sha256": h, "commit": "8a78fb5"}))


def test_uv380_scan_never_sets_the_tx_bit():
    """atscan moves only the AT1846S's receive frequency; register 0x30's tx bit is only ever tested
    (& R30_TX) or masked off (~R30_TX, ~R30_RXTX)"""
    src = open(os.path.join(REPO, "firmware", "uv380-openrtx", "mod", "atscan.c")).read()
    for m in re.finditer(r"R30_(TX|RXTX)\b", src):
        before = src[max(0, m.start() - 8):m.start()]
        assert before.endswith(("& ", "~", "#define ")), src[m.start() - 40:m.end() + 10]


# ---- the RT-950 Pro's programming cable and serial.list ----

PORTS = [
    {"by_id": "usb-Prolific_Technology_Inc._USB-Serial_Controller-if00-port0", "dev": "/dev/ttyUSB2",
     "ids": "067b:2303", "manufacturer": "Prolific Technology Inc.", "product": "USB-Serial Controller", "serial": None},
    {"by_id": "usb-Silicon_Labs_CP2102_USB_to_UART_Bridge_Controller_IC-7100_12345678_A-if00-port0", "dev": "/dev/ttyUSB3",
     "ids": "10c4:ea60", "manufacturer": "Silicon Labs", "product": "CP2102 USB to UART Bridge Controller",
     "serial": "IC-7100 12345678 A"},
    {"by_id": "usb-1a86_USB_Serial-if00-port0", "dev": "/dev/ttyUSB1", "ids": "1a86:7523",
     "manufacturer": "1a86", "product": "USB Serial", "serial": None},
    {"by_id": "usb-Analog_Devices_Inc._PlutoSDR_0000dead-if02", "dev": "/dev/ttyACM0", "ids": "0456:b673",
     "manufacturer": "Analog Devices Inc.", "product": "PlutoSDR", "serial": "0000dead"},
]


@pytest.fixture
def ports(monkeypatch):
    monkeypatch.setattr(br, "serial_ports", lambda: [dict(p) for p in PORTS])
    monkeypatch.setattr(br, "port_users", lambda dev: [])
    monkeypatch.delenv("RT950_CABLE", raising=False)
    return PORTS


def test_rt950_steps_checked(work):
    ok = job("r", {"do": "serial.list"}, {"do": "rt950.info", "cable": "1a86:7523"},
             {"do": "rt950.read", "cable": "1a86:7523", "args": ["--addr", "2", "--passes", "3", "--cps-regions"]},
             freq_mhz="bench")
    assert br.check_job(ok) == []
    for bad in ({"do": "rt950.read", "cable": "/dev/ttyUSB1"}, {"do": "rt950.read"},
                {"do": "rt950.read", "cable": "1a86:7523", "args": ["--write"]},
                {"do": "rt950.read", "cable": "1a86:7523", "args": ["--addr", "4"]},
                {"do": "rt950.info", "cable": "1a86:7523", "args": ["--cps-regions"]},
                {"do": "rt950.read", "cable": "1a86:7523", "background": True},
                {"do": "serial.list", "args": ["x"]}):
        assert problems(job("r", bad, freq_mhz="bench")), bad


def test_rt950_cable_found_by_ids_never_the_k6_icom_or_pluto(work, ports, monkeypatch):
    assert br.rt950_cable("1a86:7523") == "/dev/ttyUSB1"
    for ids in ("067b:2303", "10c4:ea60", "0456:b673", "0403:6001"):
        with pytest.raises(br.Refused):
            br.rt950_cable(ids)
    monkeypatch.setattr(br, "port_users", lambda dev: [4242])
    with pytest.raises(br.Refused, match="open"):
        br.rt950_cable("1a86:7523")


def test_rt950_two_cables_with_the_same_ids_refused(work, ports, monkeypatch):
    two = PORTS + [dict(PORTS[2], by_id="usb-1a86_USB_Serial-if00-port1", dev="/dev/ttyUSB0")]
    monkeypatch.setattr(br, "serial_ports", lambda: [dict(p) for p in two])
    with pytest.raises(br.Refused, match="2 ports"):
        br.rt950_cable("1a86:7523")


def test_rt950_read_keeps_the_bytes_private(work, ports):
    rd = str(work / "rd")
    argv, _, bg = br.command(job("r9", freq_mhz="bench"), {"do": "rt950.read", "cable": "1a86:7523"}, rd)
    assert argv[1].endswith(os.path.join("radios", "rt950", "tools", "rt950_backup.py")) and not bg
    assert argv[2:5] == ["read", "/dev/ttyUSB1", os.path.join(str(work), "private", "rt950", "r9")]
    assert argv[5:7] == ["--summary", rd]


def test_serial_list_masks_serial_numbers(work, ports):
    rd = work / "rd"
    ctx = br.Ctx(job("s", freq_mhz="bench"), str(rd), rig=lambda *a: "0")
    assert br.serial_list_step(ctx) == (0, None)
    text = (rd / "ports.json").read_text()
    assert "12345678" not in text and "0000dead" not in text and "<serial>" in text
    got = json.loads(text)
    assert [p["ids"] for p in got] == [p["ids"] for p in PORTS]


def test_rt950_compare_against_stage_a(work):
    assert br.check_job(job("c", {"do": "rt950.compare", "backup": "rt950-read-1125b"}, freq_mhz="bench")) == []
    for bad in ({"do": "rt950.compare"}, {"do": "rt950.compare", "backup": "../x"},
                {"do": "rt950.compare", "backup": "r", "args": ["x"]},
                {"do": "rt950.compare", "backup": "r", "against": "../y"}):
        assert problems(job("c", bad, freq_mhz="bench")), bad
    rd = str(work / "rd")
    argv, _, _ = br.command(job("c", freq_mhz="bench"), {"do": "rt950.compare", "backup": "r1"}, rd)
    assert argv[2:] == ["compare", os.path.join(str(work), "rt950", "runs", "rt950-backup-20261117", "stageA", "cps64k.bin"),
                        os.path.join(str(work), "private", "rt950", "r1", "cps64k.bin"),
                        "--json", os.path.join(rd, "compare.json")]
    argv, _, _ = br.command(job("c", freq_mhz="bench"), {"do": "rt950.compare", "backup": "r1", "against": "r0",
                                                         "args": ["--keys"]}, rd)
    assert argv[3] == os.path.join(str(work), "private", "rt950", "r0", "cps64k.bin") and argv[-1] == "--keys"
    assert br.check_job(job("c", {"do": "rt950.compare", "backup": "r1", "against": "r0", "args": ["--keys"]},
                            freq_mhz="bench")) == []


# ---- the RT-950 Pro's .BTF files and the upload ----

@pytest.fixture
def rt950_tree(work, monkeypatch):
    jm = work / "rt950" / "jm" / "tools"
    jm.mkdir(parents=True)
    (jm / "firmware_upload.py").write_text("")
    for d in ("stock", "ci-image"):
        (work / "rt950" / d).mkdir()
    calls = []

    def fake_run(ctx, argv, cwd, timeout, env):
        calls.append(argv[2:])
        if argv[2] == "verify":
            return (0 if "GOOD" in argv[3] else 1), None
        return 0, None
    monkeypatch.setattr(br, "run_proc", fake_run)
    return work / "rt950", calls


def test_rt950_flash_checked_and_local_only(work):
    ok = {"do": "rt950.flash", "image": "ci-image/rt950-backup-only.BTF", "sha256": "a" * 64, "cable": "1a86:7523"}
    assert br.check_job(job("f", ok, freq_mhz="bench")) == []
    assert br.check_job(job("f", dict(ok, args=["--ptt"]), freq_mhz="bench")) == []
    for bad in (dict(ok, image="../../x.BTF"), dict(ok, image="stock/x.bin"), dict(ok, sha256="abc"),
                dict(ok, cable="/dev/ttyUSB3"), dict(ok, args=["--force"]), dict(ok, background=True)):
        assert problems(job("f", bad, freq_mhz="bench")), bad
    bi = pytest.importorskip("bench_inbox")
    assert any("local submit" in p for p in bi.remote_rules(job("f", ok, freq_mhz="bench")))


def test_rt950_dump_image_needs_a_way_back(work, rt950_tree, ports):
    root, calls = rt950_tree
    img = root / "ci-image" / "rt950-backup-only.BTF"
    img.write_bytes(b"dump")
    step = {"do": "rt950.flash", "image": "ci-image/rt950-backup-only.BTF", "sha256": br.sha256(str(img)),
            "cable": "1a86:7523", "args": ["--ptt"]}
    ctx = br.Ctx(job("f", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    with pytest.raises(br.Refused, match="no way back"):
        br.rt950_flash_step(ctx, step, {}, 60)
    (root / "stock" / "RT_950Pro_BAD.BTF").write_bytes(b"x")
    with pytest.raises(br.Refused, match="no way back"):
        br.rt950_flash_step(ctx, step, {}, 60)
    (root / "stock" / "RT_950Pro_GOOD.BTF").write_bytes(b"y")
    assert br.rt950_flash_step(ctx, step, {}, 60) == (0, None)
    assert calls[-1] == ["upload", "/dev/ttyUSB1", str(img), "--ptt"]
    with pytest.raises(br.Refused, match="sha256"):
        br.rt950_flash_step(ctx, dict(step, sha256="b" * 64), {}, 60)


def test_rt950_armed_flash_checked(work):
    ok = {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": "a" * 64, "cable": "1a86:7523",
          "args": ["--ptt"], "wait_s": 2400, "timeout": 2700}
    assert br.check_job(job("f", ok, freq_mhz="bench", minutes=50)) == []
    for bad in (dict(ok, wait_s=30), dict(ok, wait_s=3600), dict(ok, wait_s="600"), dict(ok, wait_s=True),
                dict(ok, args=[]), {k: v for k, v in ok.items() if k != "timeout"}):
        assert problems(job("f", bad, freq_mhz="bench", minutes=50)), bad


def test_rt950_armed_flash_uploads_once_the_bootloader_answers(work, rt950_tree, ports, monkeypatch):
    root, calls = rt950_tree
    (root / "stock" / "RT_950Pro_GOOD.BTF").write_bytes(b"y")
    img = root / "ci-image" / "rt950-surf2.BTF"
    img.write_bytes(b"surf")
    probes = []

    def fake_probe(argv, **kw):
        assert argv[1] == "-c" and argv[3] == "/dev/ttyUSB1" and "probe(flood=False)" in argv[2]
        probes.append(argv)
        return subprocess.CompletedProcess(argv, 0 if len(probes) >= 3 else 3, b"", b"")
    monkeypatch.setattr(br.subprocess, "run", fake_probe)
    monkeypatch.setattr(br.time, "sleep", lambda s: None)
    step = {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": br.sha256(str(img)),
            "cable": "1a86:7523", "args": ["--ptt"], "wait_s": 600, "timeout": 900}
    ctx = br.Ctx(job("f", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    assert br.rt950_flash_step(ctx, step, {}, 900) == (0, None)
    assert len(probes) == 3 and calls[-1] == ["upload", "/dev/ttyUSB1", str(img), "--ptt"]


def test_rt950_armed_flash_sends_nothing_when_no_bootloader_comes(work, rt950_tree, ports, monkeypatch):
    root, calls = rt950_tree
    (root / "stock" / "RT_950Pro_GOOD.BTF").write_bytes(b"y")
    img = root / "ci-image" / "rt950-surf2.BTF"
    img.write_bytes(b"surf")
    monkeypatch.setattr(br.subprocess, "run", lambda argv, **kw: subprocess.CompletedProcess(argv, 3, b"", b""))
    monkeypatch.setattr(br.time, "sleep", lambda s: None)
    monkeypatch.setattr(br, "RT950_PROBE_EVERY_S", 0)
    step = {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": br.sha256(str(img)),
            "cable": "1a86:7523", "args": ["--ptt"], "wait_s": 0.05, "timeout": 900}
    ctx = br.Ctx(job("f", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    rc, why = br.rt950_flash_step(ctx, step, {}, 900)
    assert rc == 1 and "no bootloader answer" in why
    assert not any(c[0] == "upload" for c in calls)


def test_rt950_listen_keeps_surfs_lines(work, ports, monkeypatch):
    ok = {"do": "rt950.listen", "cable": "1a86:7523", "seconds": 60}
    assert br.check_job(job("l", ok, freq_mhz="bench")) == []
    for bad in (dict(ok, seconds=2), dict(ok, seconds=900), dict(ok, cable="/dev/ttyUSB1"),
                dict(ok, args=["--send"])):
        assert problems(job("l", bad, freq_mhz="bench")), bad
    heard = b"surf2 MAR/WX 162.475 25k\r\nbat 7.4 V\r\ndiag 162.4750 -98 c1 -131 -60 412 loff 3\r\n"
    monkeypatch.setattr(br, "listen_ro", lambda devs, sec: {devs[0]: heard})
    ctx = br.Ctx(job("l", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    os.makedirs(ctx.rd, exist_ok=True)
    assert br.rt950_listen_step(ctx, ok) == (0, None)
    assert "bat 7.4 V" in (work / "rd" / "rt950-serial.txt").read_text()
    monkeypatch.setattr(br, "listen_ro", lambda devs, sec: {devs[0]: b""})
    rc, why = br.rt950_listen_step(ctx, ok)
    assert rc == 1 and "no battery line" in why


def test_rt950_listen_in_the_background_while_the_pluto_sends(work, ports, monkeypatch):
    """a known carrier on 440.850 against SURF's levels: the listen only reads, so it may run on
    while the Pluto's ladder (its own ident) goes out; its child writes rt950-serial.txt"""
    bg = {"do": "rt950.listen", "cable": "1a86:7523", "seconds": 120, "background": True}
    ladder = {"do": "pluto", "args": ["steps", "c.wav", "--gains", "-70,-60,-50,-40"]}
    assert br.check_job(job("lb", bg, ladder, freq_mhz=440.850)) == []
    assert problems(job("lb", dict(bg, do="rt950.keys", keys=["kN"]), ladder, freq_mhz=440.850))
    heard = b"bat 8.4 V\r\ndiag 440.0000 -60 chip 1 -121 -58 300\r\n"
    monkeypatch.setattr(br, "listen_ro", lambda devs, sec: {devs[0]: heard})
    out = work / "s.txt"
    assert br.main(["rt950-listen", "/dev/ttyUSB1", "5", str(out)]) == 0
    assert "chip 1 -121 -58" in out.read_text()
    monkeypatch.setattr(br, "listen_ro", lambda devs, sec: {devs[0]: b"diag 1\r\n"})
    assert br.main(["rt950-listen", "/dev/ttyUSB1", "5", str(out)]) == 1     # no battery line


def test_rt950_keys_only_surfs_keys(work, ports, monkeypatch):
    ok = {"do": "rt950.keys", "cable": "1a86:7523", "keys": ["kN", "l#", "kR"], "gap_s": 5, "seconds": 30}
    assert br.check_job(job("k", ok, freq_mhz="bench")) == []
    for bad in (dict(ok, keys=["kNN"]), dict(ok, keys=["kP"]), dict(ok, keys=[]), dict(ok, keys="kN"),
                dict(ok, keys=["kN"] * 61, seconds=600, gap_s=0.5), dict(ok, gap_s=20),
                dict(ok, gap_s=0.1), dict(ok, background=True)):
        assert problems(job("k", bad, freq_mhz="bench")), bad
    sent = []
    monkeypatch.setattr(br, "rt950_keys_io", lambda port, keys, gap, sec: sent.append((port, keys, gap, sec))
                        or b"bat 7.6 V\r\nscope 439.8500 441.8500 8\r\n")
    ctx = br.Ctx(job("k", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    os.makedirs(ctx.rd, exist_ok=True)
    assert br.rt950_listen_step(ctx, ok) == (0, None)
    assert sent == [("/dev/ttyUSB1", ["kN", "l#", "kR"], 5.0, 30.0)]
    assert "scope" in (work / "rd" / "rt950-serial.txt").read_text()


def test_rt950_keys_take_the_glues_pokes_on_receive_pins_and_gain_registers_only():
    ok = {"do": "rt950.keys", "cable": "1a86:7523", "gap_s": 2, "seconds": 60,
          "keys": ["p?", "pB01", "pB00", "pE120", "pE131", "pE130", "r167", "r030", "t0", "t1", "s3", "s10", "s12", "w11303BE",
                   "w07E303E", "w1371D1F", "pA71", "pA70", "pC50", "pC51", "w01C07C0", "w11C0F80", "pB90", "pB91", "pC120", "pC121", "d0", "d1"]}
    assert br.check_job(job("k", ok, freq_mhz="bench")) == []
    for bad in ("t2", "t", "t01", "s0", "s13", "s", "s100", "pB11", "pE71", "pE141", "pB21", "pA61", "pC61", "pC41", "pB81", "pC111", "d2", "d", "d01", "pB2", "pB22", "pD21", "r267", "r16", "w13000BFF", "w1381234",
                "w11303B", "w1130XYZW", "p!", "kN\n"):
        assert problems(job("k", dict(ok, keys=[bad]), freq_mhz="bench")), bad


def test_an_rt950_flash_may_say_why_it_is_a_recovery():
    st = {"do": "rt950.flash", "image": "stock/RT_950Pro.BTF", "sha256": "0" * 64, "cable": "1a86:7523"}
    assert br.check_job(job("r", dict(st, recovery="SURF won't boot"), freq_mhz="bench")) == []
    for bad in ("", "   ", 3, "x" * 201):
        assert problems(job("r", dict(st, recovery=bad), freq_mhz="bench")), bad


def test_rt950_stock_image_must_verify(work, rt950_tree, ports):
    root, calls = rt950_tree
    bad = root / "stock" / "RT_950Pro_BAD.BTF"
    bad.write_bytes(b"x")
    ctx = br.Ctx(job("f", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    step = {"do": "rt950.flash", "image": "stock/RT_950Pro_BAD.BTF", "sha256": br.sha256(str(bad)), "cable": "1a86:7523"}
    with pytest.raises(br.Refused, match="verify"):
        br.rt950_flash_step(ctx, step, {}, 60)
    assert not any(c[0] == "upload" for c in calls)


def test_rt950_files_lists_hashes_and_verifies_stock(work, rt950_tree):
    root, calls = rt950_tree
    (root / "stock" / "RT_950Pro_GOOD.BTF").write_bytes(b"y")
    (root / "ci-image" / "rt950-backup-only.BTF").write_bytes(b"dump")
    ctx = br.Ctx(job("l", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    assert br.rt950_files_step(ctx, {}) == (0, None)
    got = json.loads((work / "rd" / "rt950-files.json").read_text())
    assert [g["file"] for g in got] == ["stock/RT_950Pro_GOOD.BTF", "ci-image/rt950-backup-only.BTF"]
    assert got[0]["verify_rc"] == 0 and "verify_rc" not in got[1]


def test_soapyfang_radio_picks_the_board(work):
    """--radio rt950 runs sim.rt950 and isn't passed on; no --radio is the UV-21 (sim.soapyfang)"""
    img, _ = stage(work, "p.bin", b"\0" * 64)
    syms, _ = stage(work, "p.syms", b"08003000 T x\n")
    base = ["--minutes", "5", "--image", img, "--syms", syms]
    for radio, mod in ((None, "sim.soapyfang"), ("uv21", "sim.soapyfang"), ("rt950", "sim.rt950")):
        step = {"do": "sim.soapyfang", "args": (["--radio", radio] if radio else []) + base}
        j = job("s1", step, freq_mhz="bench", minutes=10)
        assert problems(j) == ""
        argv, _, bg = br.command(j, step, str(work))
        assert argv[1:3] == ["-m", mod] and "--radio" not in argv and not bg
        assert argv[argv.index("--source") + 1] == "pluto" and argv[argv.index("--image") + 1] == img
    bad = {"do": "sim.soapyfang", "args": ["--radio", "k6"] + base}
    assert "--radio k6" in problems(job("s2", bad, freq_mhz="bench", minutes=10))


def test_soapyfang_drive_writes_its_screens_to_the_run_folder(work):
    """--drive (waits, screens, taps) is passed on with --out the run folder; anything else in it,
    or waits longer than the session, is refused"""
    img, _ = stage(work, "p.bin", b"\0" * 64)
    syms, _ = stage(work, "p.syms", b"08003000 T x\n")
    base = ["--minutes", "5", "--image", img, "--syms", syms]
    step = {"do": "sim.soapyfang", "args": base + ["--drive", "w16 sbefore UP DOWN w0.3 safter"]}
    j = job("d1", step, freq_mhz="bench", minutes=10)
    assert problems(j) == ""
    argv, _, _ = br.command(j, step, str(work / "rd"))
    assert argv[argv.index("--drive") + 1] == "w16 sbefore UP DOWN w0.3 safter"
    assert argv[argv.index("--out") + 1] == str(work / "rd")
    for drive, why in (("w16 s../x", "--drive"), ("w16; rm", "--drive"), ("w400", "longer than --minutes")):
        bad = {"do": "sim.soapyfang", "args": base + ["--drive", drive]}
        assert why in problems(job("d2", bad, freq_mhz="bench", minutes=10)), drive


# ---- one K-plug cable per radio on the hub (11-27): cables.json, serial.identify ----

def kplug(dev, path_name, serial=None):
    return {"by_id": "usb-Prolific_Technology_Inc._USB-Serial_Controller-if00-port0", "dev": dev,
            "by_path": path_name, "ids": "067b:2303", "manufacturer": "Prolific Technology Inc.",
            "product": "USB-Serial Controller", "serial": serial, "shared_id": serial is None}


@pytest.fixture
def hub(work, tmp_path, monkeypatch):
    """two PL2303 'ttys' (plain files) behind by-path links, no cable env"""
    monkeypatch.delenv("K6_CABLE")
    monkeypatch.delenv("UV21_CABLE")
    devs, links = {}, {}
    for n, port in (("ttyUSB4", "pci-0000:00:14.0-usb-0:3.1:1.0-port0"), ("ttyUSB5", "pci-0000:00:14.0-usb-0:3.2:1.0-port0")):
        d = tmp_path / n
        d.write_text("")
        ln = tmp_path / port
        ln.symlink_to(d)
        devs[n], links[n] = str(d), str(ln)
    ports = [kplug(devs["ttyUSB4"], os.path.basename(links["ttyUSB4"])),
             kplug(devs["ttyUSB5"], os.path.basename(links["ttyUSB5"]))]
    monkeypatch.setattr(br, "serial_ports", lambda: [dict(p) for p in ports])
    monkeypatch.setattr(br, "usb_info", lambda p: {"dev": os.path.realpath(p), "ids": "067b:2303", "by_id": None})
    monkeypatch.setattr(br, "port_users", lambda dev: [])
    return devs, links, ports


def save_map(**radios):
    br.put_json(br.cables_path(), {r: {"link": l, "ids": "067b:2303"} for r, l in radios.items()})


def test_two_kplug_cables_and_no_map_refused(hub):
    for radio in ("k6", "uv21"):
        with pytest.raises(br.Refused, match="2 PL2303 cables"):
            br.radio_cable(radio)


def test_one_kplug_cable_and_no_map_serves_both_radios(hub, monkeypatch):
    devs, _, ports = hub
    monkeypatch.setattr(br, "serial_ports", lambda: [dict(ports[0])])
    assert br.k6_cable() == br.uv21_cable() == devs["ttyUSB4"]


def test_map_keys_each_radio_to_its_port(hub):
    devs, links, _ = hub
    save_map(k6=links["ttyUSB5"], uv21=links["ttyUSB4"])
    assert br.k6_cable() == devs["ttyUSB5"] and br.uv21_cable() == devs["ttyUSB4"]
    rd = "/tmp/rd"
    k6 = br.command(job("c"), {"do": "k6.update", "image": "/x.bin"}, rd)[0]
    assert k6[k6.index("--port") + 1] == devs["ttyUSB5"]
    for step in ({"do": "kdh.probe"}, {"do": "kplug.read"}, {"do": "logger", "seconds": 5, "radio": "uv21"}):
        argv = br.command(job("c"), step, rd)[0]
        assert devs["ttyUSB4"] in argv and devs["ttyUSB5"] not in argv, step
    lg = br.command(job("c"), {"do": "logger", "seconds": 5}, rd)[0]
    assert devs["ttyUSB5"] in lg


def test_map_refuses_an_empty_port_a_missing_radio_and_a_shared_port(hub):
    devs, links, _ = hub
    save_map(k6=links["ttyUSB5"])
    with pytest.raises(br.Refused, match="not in"):
        br.uv21_cable()
    os.remove(links["ttyUSB5"])
    with pytest.raises(br.Refused, match="nothing in its port"):
        br.k6_cable()
    save_map(k6=links["ttyUSB4"], uv21=links["ttyUSB4"])
    with pytest.raises(br.Refused, match="same port"):
        br.k6_cable()


def test_radio_only_on_the_read_only_cable_steps(work):
    assert br.check_job(job("r", {"do": "logger", "seconds": 5, "radio": "uv21"})) == []
    assert br.check_job(job("r", {"do": "kplug.read", "radio": "k6"}, freq_mhz="bench")) == []
    assert problems(job("r", {"do": "logger", "seconds": 5, "radio": "rt950"}))
    p, h = stage(work, "k.bin", b"\0" * 50 + KEY + b"\0" * 50)
    assert problems(job("r", {"do": "k6.update", "image": p, "sha256": h, "commit": "8a78fb5", "radio": "uv21"}))
    assert br.check_job(job("i", {"do": "serial.identify", "args": ["--save"], "seconds": 30}, freq_mhz="bench")) == []
    for bad in ({"do": "serial.identify", "args": ["--port", "x"]}, {"do": "serial.identify", "seconds": 600},
                {"do": "serial.identify", "background": True}):
        assert problems(job("i", bad, freq_mhz="bench")), bad


def test_heard_radio():
    assert br.heard_radio(b"K6 BOOT build=72b6e3b\r\n") == "k6"
    assert br.heard_radio(b"alive surf s=000a stk=0974\r\n") == "uv21"
    assert br.heard_radio(b"") == "silent"
    assert br.heard_radio(b"\x00\xff junk") == "unknown"
    assert br.heard_radio(b"K6 x alive") == "unknown"
    assert br.heard_radio(OSError("gone")) == "error"


def identify(work, step):
    rd = work / "rd"
    ctx = br.Ctx(job("ident-1", step, freq_mhz="bench"), str(rd), rig=lambda *a: "0")
    rc = br.serial_identify_step(ctx, step)
    return rc, json.loads((rd / "identify.json").read_text())


def test_identify_saves_the_uv21_heard_and_the_k6_by_elimination(work, hub, monkeypatch):
    devs, links, _ = hub
    heard = {devs["ttyUSB4"]: b"", devs["ttyUSB5"]: b"alive surf s=000a\r\n"}
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {d: heard[d] for d in ds})
    rc, out = identify(work, {"do": "serial.identify", "args": ["--save"]})
    assert rc == (0, None) and out["saved"]
    m = br.cable_map()
    assert m["uv21"]["link"].endswith(os.path.basename(links["ttyUSB5"]))
    assert m["k6"]["link"].endswith(os.path.basename(links["ttyUSB4"])) and "other PL2303" in m["k6"]["how"]


def test_identify_without_save_writes_nothing_and_two_uv21s_refuse(work, hub, monkeypatch):
    devs, _, _ = hub
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {d: b"K6 CFG x\r\n" for d in ds})
    rc, out = identify(work, {"do": "serial.identify", "args": ["--save"]})
    assert rc[0] == 1 and "2 ports" in rc[1] and not out["saved"] and br.cable_map() == {}
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {devs["ttyUSB4"]: b"K6 CFG\r\n", devs["ttyUSB5"]: b"alive\r\n"})
    rc, out = identify(work, {"do": "serial.identify"})
    assert rc == (0, None) and set(out["found"]) == {"k6", "uv21"} and br.cable_map() == {}


def test_identify_never_listens_to_the_icom_pluto_or_a_busy_port(work, ports, monkeypatch):
    monkeypatch.delenv("K6_CABLE")
    monkeypatch.setattr(br, "port_users", lambda dev: [99] if dev == "/dev/ttyUSB1" else [])
    seen = []
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: seen.extend(ds) or {d: b"" for d in ds})
    rc, out = identify(work, {"do": "serial.identify"})
    assert seen == ["/dev/ttyUSB2"] and rc == (0, None)
    assert "12345678" not in json.dumps(out)


def test_identify_assigns_a_silent_stock_mini_and_kplug_read_finds_it(work, hub, monkeypatch):
    """a stock UV-5R Mini says nothing: the job names its port, identify checks it is silent and free"""
    devs, links, _ = hub
    mini = os.path.basename(links["ttyUSB4"])
    heard = {devs["ttyUSB4"]: b"", devs["ttyUSB5"]: b"alive surf\r\n"}
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {d: heard[d] for d in ds})
    rc, out = identify(work, {"do": "serial.identify", "args": ["--assign", f"uv5rmini={mini}", "--save"]})
    assert rc == (0, None) and out["saved"]
    m = br.cable_map()
    assert m["uv5rmini"]["link"].endswith(mini) and "--assign" in m["uv5rmini"]["how"]
    assert m["uv21"]["link"].endswith(os.path.basename(links["ttyUSB5"]))
    assert "k6" not in m                          # the silent PL2303 is the Mini now, not the K6 by elimination
    assert br.step_radio({"do": "kplug.read", "radio": "uv5rmini"}) == "uv5rmini"


def test_identify_refuses_an_assign_onto_a_talking_or_mapped_port(work, hub, monkeypatch):
    devs, links, _ = hub
    heard = {devs["ttyUSB4"]: b"K6 CFG\r\n", devs["ttyUSB5"]: b""}
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {d: heard[d] for d in ds})
    rc, out = identify(work, {"do": "serial.identify",
                              "args": ["--assign", "uv5rmini=" + os.path.basename(links["ttyUSB4"]), "--save"]})
    assert rc[0] == 1 and "not silent" in rc[1] and not out["saved"] and br.cable_map() == {}
    save_map(uv21=links["ttyUSB5"])
    rc, out = identify(work, {"do": "serial.identify",
                              "args": ["--assign", "uv5rmini=" + os.path.basename(links["ttyUSB5"]), "--save"]})
    assert rc[0] == 1 and "UV-21 cable" in rc[1]
    rc, out = identify(work, {"do": "serial.identify", "args": ["--assign", "uv5rmini=nowhere", "--save"]})
    assert rc[0] == 1 and "no port named" in rc[1]


def test_identify_args_and_the_mini_never_falls_back_to_the_pl2303(work, hub):
    assert br.identify_args(["--assign=uv5rmini=pci-0000:00:14.0-usb-0:2.3:1.0-port0", "--save"]) == \
        (True, {"uv5rmini": "pci-0000:00:14.0-usb-0:2.3:1.0-port0"})
    for bad in (["--assign", "k6=x"], ["--assign", "uv5rmini=/dev/ttyUSB0"], ["--assign"], ["--save", "--save"],
                ["--assign", "uv5rmini=a", "--assign", "uv5rmini=b"], ["--port", "x"]):
        assert not br.identify_args_ok(bad), bad
        assert problems(job("i", {"do": "serial.identify", "args": bad}, freq_mhz="bench")), bad
    assert problems(job("i", {"do": "serial.identify", "args": ["--assign", "uv5rmini=p", "--save"]},
                           freq_mhz="bench")) == ""
    assert problems(job("r", {"do": "kplug.read", "radio": "uv5rmini"}, freq_mhz="bench")) == ""
    with pytest.raises(br.Refused, match="--assign uv5rmini"):
        br.radio_cable("uv5rmini")                # no map: never the machine's one PL2303 (the K6's)


def test_listen_ro_opens_read_only(tmp_path, monkeypatch):
    flags = []
    real = os.open
    monkeypatch.setattr(br.os, "open", lambda p, f, *a: flags.append(f) or real(p, f, *a))
    f = tmp_path / "f"
    f.write_text("")
    got = br.listen_ro([str(f)], 0.1)
    assert flags and all(fl & os.O_ACCMODE == os.O_RDONLY for fl in flags)
    assert isinstance(got[str(f)], OSError)       # a plain file is no tty: termios refuses


def test_a_logger_on_the_other_cable_does_not_block_a_cable_step(work, monkeypatch):
    monkeypatch.setattr(kb, "serial_owner", lambda: {"who": "t9", "pid": 7,
                                                     "cmd": "timeout 60 python -m modem.k6_harness listen --k6 /dev/k6cable --log x"})
    ctx = br.Ctx(job("f"), str(work / "rd"), rig=lambda *a: "0")
    br.free_cable(ctx, {"do": "kdh.probe"})                 # the UV-21's cable: no refusal
    with pytest.raises(br.Refused, match="take_serial"):
        br.free_cable(ctx, {"do": "k6.update"})


def test_rt950_cable_skips_the_uv21s_ch340(work, ports, monkeypatch, tmp_path):
    """11-27: the UV-21's hub cable is a CH340 like the Radtel cable; cables.json takes it out"""
    two = PORTS + [dict(PORTS[2], by_id=None, by_path="pci-0000:00:14.0-usb-0:2.2:1.0-port0", dev="/dev/ttyUSB4")]
    monkeypatch.setattr(br, "serial_ports", lambda: [dict(p) for p in two])
    with pytest.raises(br.Refused, match="2 ports"):
        br.rt950_cable("1a86:7523")
    monkeypatch.setenv("UV21_CABLE", "/dev/ttyUSB4")
    assert br.rt950_cable("1a86:7523") == "/dev/ttyUSB1"
    monkeypatch.setenv("UV21_CABLE", "/dev/ttyUSB1")
    assert br.rt950_cable("1a86:7523") == "/dev/ttyUSB4"


# ---- ic7100.tot: the IC-7100's time-out timer (CI-V 1A 05 0013) ----

class Civ:
    """a fake `rigctl w` through rigctld: hamlib prints the answer frame as \\0xHH tokens and a
    byte count; echo=True answers with the command itself (hamlib's w reads one frame)"""

    def __init__(self, code=0, echo=False):
        self.code, self.echo, self.args = code, echo, []

    def __call__(self, arg):
        self.args.append(arg)
        bs = [int(h, 16) for h in re.findall(r"\\0x([0-9A-Fa-f]{2})", arg)]
        assert bs[:4] == [0xFE, 0xFE, 0x88, 0xE0] and bs[-1] == 0xFD and arg.endswith("\\0xfd")
        body = bs[4:-1]
        if self.echo:
            ans = bs
        elif body == [0x1A, 0x05, 0x00, 0x13]:
            ans = [0xFE, 0xFE, 0xE0, 0x88] + body + [self.code, 0xFD]
        elif body[:4] == [0x1A, 0x05, 0x00, 0x13] and len(body) == 5:
            self.code = body[4]
            ans = [0xFE, 0xFE, 0xE0, 0x88, 0xFB, 0xFD]
        else:
            ans = [0xFE, 0xFE, 0xE0, 0x88, 0xFA, 0xFD]
        return "".join(f"\\0x{b:02X}" for b in ans) + f" {len(ans)}\n"


def tot_ctx(work, civ):
    ctx = br.Ctx(job("a"), str(work / "rd"), Rig())
    ctx.civ = civ
    return ctx


def test_ic7100_tot_sets_and_reads_back(work):
    civ = Civ(code=0)
    rig = Rig(hz=7074000, power=0.8)            # Jeff's HF setup: the step leaves it alone
    ctx = br.Ctx(job("a"), str(work / "rd"), rig)
    ctx.civ = civ
    assert br.ic7100_tot(ctx, 5) == (0, None) and civ.code == 2
    assert civ.args[1].endswith("\\0x13\\0x02\\0xfd") and rig.calls == []
    log = open(work / "rd" / "runner.log").read()
    assert "time-out timer before: OFF" in log and "time-out timer after: 5 min" in log


def test_ic7100_tot_read_only_and_no_rewrite(work):
    civ = Civ(code=2)
    assert br.ic7100_tot(tot_ctx(work, civ), "read") == (0, None) and len(civ.args) == 1
    civ = Civ(code=2)
    assert br.ic7100_tot(tot_ctx(work, civ), 5) == (0, None) and len(civ.args) == 2   # read, read back


def test_ic7100_tot_echo_only_is_a_failure(work):
    rc, why = br.ic7100_tot(tot_ctx(work, Civ(echo=True)), "read")
    assert rc == 1 and "echo" in why


def test_ic7100_tot_strange_code_writes_nothing(work):
    civ = Civ(code=9)
    rc, why = br.ic7100_tot(tot_ctx(work, civ), 5)
    assert rc == 1 and "0x09" in why and len(civ.args) == 1


@pytest.mark.parametrize("m", [4, 60, -1, None, True, "5"])
def test_ic7100_tot_minutes_checked(work, m):
    assert any("minutes one of" in p for p in br.check_job(job("a", {"do": "ic7100.tot", "minutes": m})))


def test_ic7100_tot_job(work, monkeypatch):
    civ = Civ(code=0)
    real = br.Ctx

    def ctx(*a, **kw):
        c = real(*a, **kw)
        c.civ = civ
        return c
    monkeypatch.setattr(br, "Ctx", ctx)
    j = job("a", {"do": "ic7100.tot", "minutes": 5})
    assert br.check_job(j) == []
    assert br.run_job(j, str(work / "rd"), Rig())["status"] == "done" and civ.code == 2
    os.makedirs(os.path.dirname(br.hold_path()), exist_ok=True)
    open(br.hold_path(), "w").write("Jeff on 20 m")
    res = br.run_job(j, str(work / "rd2"), Rig())
    assert res["status"] == "failed" and "held" in res["reason"]


def test_rigctld_w_reads_rigctld_text_answer():
    """rigctld answers w in text, one line: the runner reads that line itself (the rigctl client
    waited for a raw FD byte and hung, 2026-11-30)"""
    import socket
    import threading
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    got = []

    def serve():
        c, _ = srv.accept()
        got.append(c.recv(4096).decode())
        c.sendall(b"\\0xFE\\0xFE\\0xE0\\0x88\\0x1A\\0x05\\0x00\\0x13\\0x02\\0xFD 10\n")
        c.close()
    t = threading.Thread(target=serve)
    t.start()
    out = br.rigctld_w(br.civ_arg([0x1A, 0x05, 0x00, 0x13]), addr=srv.getsockname(), timeout=5)
    t.join()
    srv.close()
    assert got[0] == "w \\0xFE\\0xFE\\0x88\\0xE0\\0x1A\\0x05\\0x00\\0x13\\0xfd\n"
    assert br.civ_frames(out) == [(0xE0, 0x88, [0x1A, 0x05, 0x00, 0x13, 0x02])]


def test_the_uv380_battery_port_is_its_usb_serial(monkeypatch):
    monkeypatch.setattr(br, "uv380_port", lambda: "/dev/ttyACM9")
    assert br.battery_port("uv380") == "/dev/ttyACM9"

    def gone():
        raise br.Refused("no UV-380")
    monkeypatch.setattr(br, "uv380_port", gone)
    assert br.battery_port("uv380") is None


# ---- decode: a named decoder over the run's files, on hamlet ----

def test_decode_checked(work, tmp_path):
    rd = br.run_dir("d")
    sotto = tmp_path / "sotto"
    sotto.mkdir()
    tap = {"do": "decode", "args": ["uv380.tap", os.path.join(rd, "uv380.log"), os.path.join(rd, "tap.wav")]}
    wm = {"do": "decode", "args": ["watermark", os.path.join(rd, "tap.wav"),
                                   os.path.join(br.work(), "runs", "inbox", "d", "layout.json"),
                                   os.path.join(rd, "wm.json")]}
    assert br.check_job(job("d", tap)) == []
    assert br.check_job(job("d", tap, wm, sotto=str(sotto))) == []
    assert "needs sotto_commit" in problems(job("d", wm))
    for args, why in ((["script"], "must be a decoder"),
                      (["uv380.tap", os.path.join(rd, "uv380.log")], "takes 2 files"),
                      (["uv380.tap", os.path.join(rd, "uv380.log"), os.path.join(br.work(), "tap.wav")],
                       "plain name in the job's run folder"),
                      (["uv380.tap", "uv380.log", os.path.join(rd, "tap.wav")], "job's folder or run folder"),
                      (["uv380.tap", os.path.join(REPO, "README.md"), os.path.join(rd, "tap.wav")],
                       "job's folder or run folder")):
        assert why in problems(job("d", {"do": "decode", "args": args})), args
    assert "foreground" in problems(job("d", dict(tap, background=True)))


def test_decode_builds_then_runs(work, tmp_path, monkeypatch):
    sotto = tmp_path / "sotto"
    sotto.mkdir()
    subprocess.run(["git", "init", "-q", str(sotto)], check=True)
    subprocess.run(["git", "-C", str(sotto), "-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q",
                    "--allow-empty", "-m", "s"], check=True)
    rd = br.run_dir("d")
    ran = []
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: ran.append((argv, cwd)) or (0, None))
    wm = {"do": "decode", "args": ["watermark", os.path.join(rd, "tap.wav"), os.path.join(rd, "layout.json"),
                                   os.path.join(rd, "wm.json")]}
    res = br.run_job(job("d", wm, sotto=str(sotto)), rd, Rig())
    assert res["status"] == "done", res
    assert [a for a, _ in ran[:2]] == [["make", "lib"], ["make", "-C", "watermark/c", "full"]]
    argv, cwd = ran[2]
    assert cwd == os.path.realpath(str(sotto)) and argv[1:] == [
        "watermark/ota.py", "read", os.path.join(rd, "tap.wav"), os.path.join(rd, "layout.json"),
        "--tracker", "c", "--json", os.path.join(rd, "wm.json")]
    ran.clear()
    monkeypatch.setattr(br, "run_proc", lambda ctx, argv, cwd, timeout, env: ran.append(argv) or (2, None))
    res = br.run_job(job("d", wm, sotto=str(sotto)), rd, Rig())
    assert res["status"] == "failed" and "'make lib' exited 2" in res["reason"] and len(ran) == 1


def test_afsk_decoder_measures_a_capture(tmp_path):
    """the afsk decoder: bench_afsk.py IN.wav OUT.json on a made-up capture (noise, then a carrier
    with two packets at 1800 Hz deviation over a 100 Hz CTCSS, then noise)"""
    import json
    import numpy as np
    import soundfile as sf
    sys.path.insert(0, REPO)
    from modem import aprs
    fs = 48000
    rng = np.random.default_rng(0)
    fr = aprs.frame("AG7EW", "PIG-3", b"PIG ALERT TEMP=1.20")
    a, _ = aprs.packet_audio([fr, fr], fs=fs)
    burst = a * 0.36 + 0.12 * np.sin(2 * np.pi * 100.0 * np.arange(len(a)) / fs)
    quiet = rng.normal(0, 0.4, fs)
    x = np.concatenate([quiet, burst + rng.normal(0, 0.01, len(burst)), quiet])
    wav, out = tmp_path / "m.wav", tmp_path / "afsk.json"
    sf.write(str(wav), np.clip(x, -1, 1), fs, subtype="PCM_16")
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_afsk.py"), str(wav), str(out)],
                       capture_output=True, text=True, timeout=120)
    assert r.returncode == 0 and "1 bursts, 2 frames" in r.stdout, r.stdout + r.stderr
    b = json.loads(out.read_text())["bursts"][0]
    assert b["frames"] == ["AG7EW>PIG-3:PIG ALERT TEMP=1.20"] * 2 and len(b["frames_voiceband"]) == 2
    assert abs(b["mark_hz"] - 1200) < 20 and abs(b["space_hz"] - 2200) < 20
    assert 1400 < b["mark_dev_hz"] < 2000 and abs(b["twist_db"]) < 1.5
    assert b["baud"] == 1200.0 and b["lock"] > 0.9 and abs(b["ctcss_hz"] - 100.0) < 1.0
    assert 500 < b["ctcss_dev_hz"] < 700
    # the changes themselves: on the 833.3 us grid from the first, the opening flags' long tone the space
    ch = np.array(b["changes_us"])
    assert len(ch) == b["changes"] > 100 and b["first_space"] is True
    e = (ch - ch[0]) / (1e6 / 1200)
    assert np.median(np.abs(e - np.round(e))) < 0.1
    assert br.DECODERS["afsk"]["argv"][0] == "tools/bench_afsk.py"


def test_pigfsk_decoder_reads_a_capture(tmp_path):
    """the pigfsk decoder: bench_pigfsk.py IN.wav OUT.json on a made-up capture (noise, then a
    carrier with one fast packet at 2500 Hz deviation over a 750 Hz-deviation 100 Hz CTCSS, as
    modem.pigfsk sends it, then noise)"""
    import json
    import numpy as np
    import soundfile as sf
    sys.path.insert(0, REPO)
    from modem import pigfsk
    fs = 8000
    rng = np.random.default_rng(0)
    a, _ = pigfsk.transmission([pigfsk.payload_of("AG7EW PIG BENCH 1")], "fast", ident=False)
    burst = a * 3250.0 / 5000.0                      # full scale: 5000 Hz deviation
    quiet = rng.normal(0, 0.4, fs)
    x = np.concatenate([quiet, burst + rng.normal(0, 0.01, len(burst)), quiet])
    wav, out = tmp_path / "m.wav", tmp_path / "pig.json"
    sf.write(str(wav), np.clip(x, -1, 1), fs, subtype="PCM_16")
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_pigfsk.py"), str(wav), str(out)],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0 and "packets=1" in r.stdout, r.stdout + r.stderr
    o = json.loads(out.read_text())
    assert [p["profile"] for p in o["packets"]] == ["fast"]
    assert o["packets"][0]["payload"].rstrip() == "AG7EW PIG BENCH 1" and o["packets"][0]["ser"] == 0
    assert 2200 < o["data_dev_hz"] < 2800 and abs(o["ctcss_hz"] - 100.0) < 1.0
    assert 600 < o["ctcss_dev_hz"] < 900 and 9 < o["on_air_s"] < 12
    assert br.DECODERS["pigfsk"]["argv"][0] == "tools/bench_pigfsk.py"


def test_carrier_decoder_follows_steps_and_a_toggle(tmp_path):
    """the carrier decoder: bench_carrier.py IN.cf32 OUT.json on a made-up capture (noise, a carrier
    10 kHz above the LO at +0, +100 and +300 Hz, toggled +-200 Hz at 1 kHz, then noise)"""
    import json
    import numpy as np
    fs = 240_000
    rng = np.random.default_rng(0)
    f = np.concatenate([np.full(fs // 2, np.nan), np.full(fs // 2, 0.0), np.full(fs // 2, 100.0),
                        np.full(fs // 2, 300.0),
                        np.where(np.sin(2 * np.pi * 1000.0 * np.arange(fs // 2) / fs) >= 0, 200.0, -200.0),
                        np.full(fs // 2, np.nan)])
    on = ~np.isnan(f)
    ph = 2 * np.pi * np.cumsum(np.nan_to_num(f) + 10000.0) / fs
    x = 0.01 * np.exp(1j * ph) * on + (rng.normal(size=len(f)) + 1j * rng.normal(size=len(f))) * 1e-4
    cap, out = tmp_path / "m.cf32", tmp_path / "car.json"
    x.astype(np.complex64).tofile(cap)
    (tmp_path / "m.cf32.json").write_text(json.dumps({"hz": 440840000, "fs": fs}))
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_carrier.py"), str(cap), str(out)],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0 and "carrier +10000" in r.stdout, r.stdout + r.stderr
    o = json.loads(out.read_text())
    tr = {round(p[0], 2): p[1] for p in o["trace"]}
    assert abs(tr[0.8] - 10000.0) < 2 and abs(tr[1.3] - 10100.0) < 2 and abs(tr[1.8] - 10300.0) < 2
    assert 0.49 <= min(tr) and max(tr) <= 2.51
    w = [v for v in o["win"] if 2.05 <= v[0] <= 2.4]
    assert w and all(abs(v[3] - 1000.0) < 25 and 230 < v[4] < 280 for v in w)
    assert br.DECODERS["carrier"]["argv"][0] == "tools/bench_carrier.py"


def test_iqslice_decoder_returns_a_small_usb_slice(tmp_path):
    """the iqslice decoder: bench_iqslice.py IN.cf32 OUT.json on a made-up capture (noise, a
    carrier 5 kHz above the LO for 1 s, then a 1 kHz offset tone for 3 s, then noise): the slice
    holds the signal's stretch, under the inbox's 512 KB, and the tone sits 1000 - 2000 Hz from
    the slice's 0 Hz"""
    import json
    import numpy as np
    sys.path.insert(0, os.path.join(REPO, "tools"))
    import bench_iqslice
    fs = 240_000
    rng = np.random.default_rng(0)
    f = np.concatenate([np.full(fs, np.nan), np.full(fs, 0.0), np.full(3 * fs, 1000.0), np.full(fs, np.nan)])
    on = ~np.isnan(f)
    x = 0.01 * np.exp(2j * np.pi * np.cumsum(np.nan_to_num(f) + 5000.0) / fs) * on
    x = x + (rng.normal(size=len(f)) + 1j * rng.normal(size=len(f))) * 1e-4
    cap, out = tmp_path / "m.cf32", tmp_path / "sl.json"
    x.astype(np.complex64).tofile(cap)
    (tmp_path / "m.cf32.json").write_text(json.dumps({"hz": 440845000, "fs": fs}))
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_iqslice.py"), str(cap), str(out)],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0, r.stdout + r.stderr
    assert out.stat().st_size < 512 << 10
    o = json.loads(out.read_text())
    assert abs(o["line_hz"] - 6000.0) < 5 and abs(o["center_hz"] - 8000.0) < 5   # the 3 s tone is strongest
    assert 3.6 <= o["n"] / o["fs"] <= 4.3 and 0.8 <= o["t0"] <= 1.2
    z = bench_iqslice.unpack(o)
    tail = z[int(2.0 * o["fs"]):int(3.5 * o["fs"])]
    sp = np.abs(np.fft.fft(tail)) ** 2
    fr = np.fft.fftfreq(len(tail), 1.0 / o["fs"])
    assert abs(fr[np.argmax(sp)] - (-2000.0)) < 10
    assert br.DECODERS["iqslice"]["argv"][0] == "tools/bench_iqslice.py"


def test_usbwav_decoder_keeps_the_upper_sideband_of_each_over(tmp_path):
    """the usbwav decoder: bench_usbwav.py IN.cf32 OUT.wav on a made-up capture (two overs 3 s
    apart: a 1,500 Hz voice tone over the dial with a weaker one 1,000 Hz under it, and the call
    sign's note, the strongest): both overs in the WAV, the lower one gone"""
    import json
    import numpy as np
    from scipy.io import wavfile
    fs = 240_000
    t = np.arange(8 * fs) / fs
    dial = 5000.0
    over = ((t > 1) & (t < 3)) | ((t > 6) & (t < 7))
    note = (t > 2) & (t < 3)
    x = 0.01 * over * ~note * (np.exp(2j * np.pi * (dial + 1500) * t) + 0.3 * np.exp(2j * np.pi * (dial - 1000) * t))
    x = x + 0.03 * note * np.exp(2j * np.pi * (dial + 697) * t)
    rng = np.random.default_rng(0)
    x = x + (rng.normal(size=len(t)) + 1j * rng.normal(size=len(t))) * 1e-4
    cap, out = tmp_path / "m.cf32", tmp_path / "m.wav"
    x.astype(np.complex64).tofile(cap)
    (tmp_path / "m.cf32.json").write_text(json.dumps({"hz": 440845000, "fs": fs}))
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_usbwav.py"), str(cap), str(out)],
                       capture_output=True, text=True, timeout=300)
    assert r.returncode == 0 and r.stdout.count("over at") == 2, r.stdout + r.stderr
    rate, y = wavfile.read(out)
    assert rate == 8000 and 3.2 < len(y) / rate < 4.2
    sp = np.abs(np.fft.rfft(y[2400:7200] * np.hanning(4800)))
    f = np.fft.rfftfreq(4800, 1 / rate)
    assert abs(f[np.argmax(sp)] - 1500) < 10
    assert sp[np.abs(f - 1000) < 20].max() < sp.max() / 30
    assert br.DECODERS["usbwav"]["argv"][0] == "tools/bench_usbwav.py"


def test_ft8usb_decoder_reads_a_single_carrier_ft8(tmp_path):
    """the ft8usb decoder: bench_ft8usb.py IN.cf32 OUT.json on a made-up capture (a carrier 5 kHz
    above the LO, then an FT8 frame sent by moving it 300 Hz up plus the tones, then the carrier)"""
    import json
    import numpy as np
    sys.path.insert(0, REPO)
    from sim.k6digi import ft8ref
    fs = 240_000
    tones = ft8ref.encode("CQ AG7EW CN87")[1]
    f = np.concatenate([np.zeros(fs), np.repeat(300.0 + 6.25 * np.array(tones, float), int(0.16 * fs)),
                        np.zeros(2 * fs)]) + 5000.0
    rng = np.random.default_rng(0)
    x = 0.01 * np.exp(2j * np.pi * np.cumsum(f) / fs) + (rng.normal(size=len(f)) + 1j * rng.normal(size=len(f))) * 1e-3
    cap, out = tmp_path / "m.cf32", tmp_path / "ft8.json"
    x.astype(np.complex64).tofile(cap)
    (tmp_path / "m.cf32.json").write_text(json.dumps({"hz": 440845000, "fs": fs}))
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_ft8usb.py"), str(cap), str(out)],
                       capture_output=True, text=True, timeout=600)
    assert r.returncode == 0 and "CQ AG7EW CN87" in r.stdout, r.stdout + r.stderr
    o = json.loads(out.read_text())
    assert [d["text"] for d in o["decodes"]] == ["CQ AG7EW CN87"]
    assert br.DECODERS["ft8usb"]["argv"][0] == "tools/bench_ft8usb.py"


def test_uv380_tap_decoder_writes_a_wav(tmp_path):
    """the uv380.tap decoder: bench_decode.py uv380tap LOG OUT.wav (seq gaps filled with silence)"""
    import wave
    log = tmp_path / "uv380.log"
    log.write_text("mod say tap start\n" + "a 0 " + " ".join(["0010", "fff0"] * 32) + "\n"
                   + "a 2 " + " ".join(["7fff"] * 64) + "\nok mod run ret=0\n")
    out = tmp_path / "tap.wav"
    r = subprocess.run([sys.executable, os.path.join(REPO, "tools", "bench_decode.py"), "uv380tap", str(log), str(out)],
                       capture_output=True, text=True, timeout=60)
    assert r.returncode == 0 and "192 samples" in r.stdout and "1 lines lost" in r.stdout, r.stdout + r.stderr
    with wave.open(str(out)) as w:
        assert (w.getframerate(), w.getnchannels(), w.getsampwidth(), w.getnframes()) == (8000, 1, 2, 192)
        b = w.readframes(192)
    v = [int.from_bytes(b[i:i + 2], "little", signed=True) for i in range(0, len(b), 2)]
    assert v[:2] == [16, -16] and v[64:128] == [0] * 64 and v[128] == 32767
    assert br.DECODERS["uv380.tap"]["argv"][:2] == ("tools/bench_decode.py", "uv380tap")


# ---- the UV-5R Mini's steps (the vendored tools are faked: no port is opened)

MINI_OK = {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw",
           "sha256": br.MINI_N39_SHA256, "battery": "Jeff: full, on the charger"}


class FakeMini:
    """stands in for mini_run: N39's telemetry answers `diag` times, then update-mode pings get a
    pong after `silent` silent tries; the flasher ends with `result`"""

    def __init__(self, diag=0, silent=0, result="RESULT 0x00 in loader: OK", keyed=False, trial_ok=True,
                 system=False, broken=False, module="MODULE END 00005AFE (3 lines of its own, 4.1 s with the upload)"):
        self.diag, self.silent, self.result, self.keyed, self.trial_ok = diag, silent, result, keyed, trial_ok
        self.system, self.broken, self.module = system, broken, module
        self.calls = []

    def __call__(self, ctx, argv, timeout, env, out):
        tool = os.path.basename(argv[1])
        self.calls.append([tool] + argv[2:])
        if tool == "mini_native_diag.py":
            if self.diag > 0:
                self.diag -= 1
                return 0, None, json.dumps({"magic": "0x4e333921", "build": 39, "rf_chip": "0x4829",
                                            "tx_keyed": self.keyed})
            return 1, None, "Traceback\nSystemExit: no answer"
        if tool == "mini_image.py":
            return (0 if self.trial_ok else 1), None, "trial image" if self.trial_ok else "NOT a trial image"
        if tool == "mini_system.py":
            if not self.system:
                return 1, None, "NO SYSTEM IMAGE ANSWERED: five requests, no BFSY line"
            if argv[3] == "id":
                return 0, None, "REPORT (try 1): BFSY 0 rf=4829 r30=BFF1 lcd1=07C89F0 lcd2=1FFFFFF key=FF ptt=0 lcdfault=0"
            if argv[3] == "watch":
                return 0, None, f"WATCHED up to {argv[4]} s: 2 states of the keys (key/ptt): FF/0 21/0"
            if argv[3] == "grab":
                if self.broken:
                    return 1, None, "scr 1 128 128 1 256 8\nBROKEN GRAB (try 1): 1 lines, no whole 'scr 1' ... 'scr e' screen"
                return 0, None, "scr 1 128 128 1 256 8\nGRABBED (try 1): 128 x 128, format 1, 148 lines, 2 colours, CRC good"
            if argv[3] == "tune":
                if argv[4] == "144000000":
                    return 1, None, "REPORT (try 1): BFSY 4 ...\nNOT TUNED: asked for 144000000 Hz, the image says hz=0 tune=0"
                return 0, None, f"TUNED {argv[4]} Hz: level 06C (about -120 dBm), squelch 0"
            if argv[3] == "rx":
                return 0, None, "LEVEL (try 1): BFSY 4 rx hz=440850000 lv=0A5 no=20 gl=05 sq=1 ms=1234"
            if argv[3] == "mod":
                return ({"END": 0, "HUNG": 3, "RUNNING": 0}.get(self.module.split()[1], 1), None,
                        "   module: hello\n" + self.module)
            if argv[3] == "stop":
                if self.module.startswith("MODULE HUNG"):
                    return 3, None, self.module
                if self.module.startswith("MODULE END"):
                    return 0, None, "   surf 70cm 440.850 25k\n" + self.module
                return 1, None, "NO MODULE RUNNING: nothing answered the stop"
            return 0, None, "RESTART (try 1): BFSY 0 restart: the update core is next"
        if argv[3] == "identify":
            if self.silent > 0:
                self.silent -= 1
                return 0, None, "NO RADIO IN UPDATE MODE ANSWERED."
            return 0, None, "PONG: application answered (update mode confirmed)"
        return 0, None, self.result


@pytest.fixture
def mini(work, monkeypatch):
    img = work / "uv5rmini" / "images"
    img.mkdir(parents=True)
    monkeypatch.setattr(br, "radio_cable", lambda radio: "/dev/ttyUSB7")
    monkeypatch.setattr(br.time, "sleep", lambda s: None)
    monkeypatch.setattr(br, "sha256", lambda p: {"mini-native-n39.ufw": br.MINI_N39_SHA256,
                                                 "stock-nrfb-v0.05.ufw": br.MINI_STOCK_SHA256,
                                                 "trial1.ufw": "1" * 64}.get(os.path.basename(p), "f" * 64))
    (img / "mini-native-n39.ufw").write_bytes(b"n39")
    (img / "trial1.ufw").write_bytes(b"t1")
    return br.Ctx(job("m", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")


def test_mini_steps_checked_and_flash_local_only(work):
    assert br.check_job(job("m", MINI_OK, freq_mhz="bench")) == []
    trial = dict(MINI_OK, kind="trial", image="images/trial1.ufw", sha256="1" * 64, commit="ccfa9b7")
    assert br.check_job(job("m", trial, freq_mhz="bench")) == []
    assert br.check_job(job("m", dict(trial, via="n39"), freq_mhz="bench")) == []
    assert br.check_job(job("m", dict(MINI_OK, kind="stock", image="stock", sha256=br.MINI_STOCK_SHA256),
                            freq_mhz="bench")) == []
    for bad in (dict(MINI_OK, sha256="0" * 64), dict(MINI_OK, battery=""), dict(MINI_OK, image="../x.ufw"),
                dict(MINI_OK, kind="core"), dict(MINI_OK, args=["9600"]), dict(MINI_OK, background=True),
                dict(MINI_OK, via="rom"), dict(trial, commit=None), dict(trial, sha256=br.MINI_N39_SHA256),
                dict(trial, via="n39", wait_s=600, timeout=1200), dict(MINI_OK, wait_s=2400),
                dict(MINI_OK, kind="stock"), {"do": "mini.identify", "wait_s": 10},
                {"do": "mini.diag", "args": ["x"]}, {"do": "mini.system"}, {"do": "mini.system", "ask": "erase"},
                {"do": "mini.system", "ask": "id", "args": ["x"]}, {"do": "mini.system", "ask": "watch"},
                {"do": "mini.system", "ask": "watch", "seconds": 600},            # the default timeout is 60 s
                {"do": "mini.system", "ask": "watch", "seconds": 4000, "timeout": 4100},
                {"do": "mini.system", "ask": "id", "seconds": 20}, {"do": "mini.system", "ask": "grab", "seconds": 20},
                {"do": "mini.system", "ask": "grab", "args": ["x.png"]},
                {"do": "mini.system", "ask": "tune"}, {"do": "mini.system", "ask": "tune", "hz": 900000000},
                {"do": "mini.system", "ask": "tune", "hz": "440850000"}, {"do": "mini.system", "ask": "rx", "hz": 440850000},
                {"do": "mini.system", "ask": "mod"}, {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u"},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.c", "sha256": "5" * 64},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "expect": "crash"},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "seconds": 300},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "seconds": 2401,
                 "timeout": 2440},
                {"do": "mini.system", "ask": "id", "module": "/tmp/h.m5u"},
                {"do": "mini.system", "ask": "id", "background": True},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "expect": "hung",
                 "background": True},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "expect": "running",
                 "background": True},
                {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "expect": "stay"},
                {"do": "mini.system", "ask": "stop", "seconds": 30},
                {"do": "mini.system", "ask": "stop", "expect": "end"},
                {"do": "mini.system", "ask": "stop", "background": True}):
        assert problems(job("m", bad, freq_mhz="bench")), bad
    # a module that is expected to end may run in the background (a Pluto send comes meanwhile);
    # the Mini's cable is then its own until the job ends
    bg = {"do": "mini.system", "ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "seconds": 90,
          "timeout": 120, "background": True}
    assert br.check_job(job("m", {"do": "mini.system", "ask": "id"}, bg, {"do": "wait", "seconds": 60},
                            freq_mhz="bench")) == []
    late = br.check_job(job("m", bg, {"do": "mini.system", "ask": "id"}, freq_mhz="bench"))
    assert len(late) == 1 and "the Mini's cable is the background module's" in late[0]
    for ok in ({"ask": "tune", "hz": 440850000}, {"ask": "rx"}, {"ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64},
               {"ask": "mod", "module": "/tmp/h.m5m", "sha256": "5" * 64, "expect": "hung", "seconds": 300, "timeout": 340},
               # a module that waits for a person (the keyboard host, armed for a real keyboard): 40 min at most
               {"ask": "mod", "module": "/tmp/h.m5u", "sha256": "5" * 64, "seconds": 2400, "timeout": 2430}):
        assert br.check_job(job("m", dict(ok, do="mini.system"), freq_mhz="bench")) == [], ok
    for ask in ("id", "update", "grab", "stop"):
        assert br.check_job(job("m", {"do": "mini.system", "ask": ask}, freq_mhz="bench")) == []
    # a module that is left running (SURF as the radio's screen), after the one before it is stopped
    assert br.check_job(job("m", {"do": "mini.system", "ask": "stop"},
                            {"do": "mini.system", "ask": "mod", "module": "/tmp/s.m5u", "sha256": "5" * 64,
                             "seconds": 90, "timeout": 130, "expect": "running"}, freq_mhz="bench")) == []
    assert br.check_job(job("m", {"do": "mini.system", "ask": "watch", "seconds": 2400, "timeout": 2440},
                            freq_mhz="bench", minutes=45)) == []
    assert br.step_radio({"do": "mini.system", "ask": "id"}) == "uv5rmini"
    bi = pytest.importorskip("bench_inbox")
    assert any("local submit" in p for p in bi.remote_rules(job("m", MINI_OK, freq_mhz="bench")))
    assert not any("local submit" in p for p in bi.remote_rules(job("m", {"do": "mini.diag"}, freq_mhz="bench")))
    for ask in ("id", "grab"):
        assert not any("local submit" in p for p in bi.remote_rules(job("m", {"do": "mini.system", "ask": ask},
                                                                        freq_mhz="bench")))
    # a RAM module is not a flash: the inbox takes one pushed built, with its sha256
    pushed = job("m", {"do": "mini.system", "ask": "mod", "module": "job:hello.m5u", "sha256": "5" * 64}, freq_mhz="bench")
    assert not any("local submit" in p or "job:NAME" in p for p in bi.remote_rules(pushed))
    assert ("job:", "hello.m5u") in bi.job_refs(pushed)
    assert any("job:NAME" in p for p in bi.remote_rules(
        job("m", {"do": "mini.system", "ask": "mod", "module": "/tmp/hello.m5u", "sha256": "5" * 64}, freq_mhz="bench")))


def test_mini_system_report_and_restart(mini, monkeypatch):
    fake = FakeMini(system=True)
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, {"do": "mini.system", "ask": "id"}, {}, 60) == (0, None)
    assert br.mini_step(mini, {"do": "mini.system", "ask": "update"}, {}, 60) == (0, None)
    assert [c[0] for c in fake.calls] == ["mini_system.py", "mini_system.py"]        # nothing else is sent
    assert [c[1:] for c in fake.calls] == [["/dev/ttyUSB7", "id"], ["/dev/ttyUSB7", "update"]]
    assert br.mini_step(mini, {"do": "mini.system", "ask": "watch", "seconds": 30}, {}, 60) == (0, None)
    assert fake.calls[-1] == ["mini_system.py", "/dev/ttyUSB7", "watch", "30"]
    monkeypatch.setattr(br, "mini_run", FakeMini())
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "id"}, {}, 60)
    assert rc == 1 and "no BLOWFANG system image" in why


def test_mini_system_screen_grab(mini, monkeypatch):
    fake = FakeMini(system=True)
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, {"do": "mini.system", "ask": "grab"}, {}, 60) == (0, None)
    assert fake.calls == [["mini_system.py", "/dev/ttyUSB7", "grab"]]              # BFSG and nothing else
    monkeypatch.setattr(br, "mini_run", FakeMini(system=True, broken=True))
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "grab"}, {}, 60)
    assert rc == 1 and "broken" in why
    monkeypatch.setattr(br, "mini_run", FakeMini())
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "grab"}, {}, 60)
    assert rc == 1 and "no BLOWFANG system image" in why


def test_mini_system_tune_level_and_ram_module(mini, work, monkeypatch):
    fake = FakeMini(system=True)
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, {"do": "mini.system", "ask": "tune", "hz": 440850000}, {}, 60) == (0, None)
    assert br.mini_step(mini, {"do": "mini.system", "ask": "rx"}, {}, 60) == (0, None)
    assert [c[1:] for c in fake.calls] == [["/dev/ttyUSB7", "tune", "440850000"], ["/dev/ttyUSB7", "rx"]]
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "tune", "hz": 144000000}, {}, 60)
    assert rc == 1 and "did not tune" in why
    mod = work / "hello.m5u"
    step = {"do": "mini.system", "ask": "mod", "module": str(mod), "sha256": "f" * 64}
    with pytest.raises(br.Refused, match="no "):
        br.mini_step(mini, step, {}, 60)
    mod.write_bytes(b"M5M")
    with pytest.raises(br.Refused, match="sha256"):
        br.mini_step(mini, dict(step, sha256="0" * 64), {}, 60)
    assert br.mini_step(mini, step, {}, 60) == (0, None)
    assert fake.calls[-1] == ["mini_system.py", "/dev/ttyUSB7", "mod", str(mod), "30"]
    assert br.mini_step(mini, dict(step, seconds=200, timeout=240), {}, 240) == (0, None)
    assert fake.calls[-1][-1] == "200"
    assert br.mini_mod_argv(mini, dict(step, seconds=90))[1:] == fake.calls[0][:0] + [
        os.path.join(br.job_checkout(mini.job), "radios", "uv5rmini", "tools", "mini_system.py"),
        "/dev/ttyUSB7", "mod", str(mod), "90"]
    rc, why = br.mini_step(mini, dict(step, expect="hung"), {}, 60)       # it returned, a hang was expected
    assert rc == 1 and why.startswith("MODULE END")
    monkeypatch.setattr(br, "mini_run", FakeMini(system=True, module="MODULE HUNG 00000190: the watchdog ended it"))
    assert br.mini_step(mini, dict(step, expect="hung"), {}, 60) == (0, None)
    rc, why = br.mini_step(mini, step, {}, 60)
    assert rc == 1 and why.startswith("MODULE HUNG")
    monkeypatch.setattr(br, "mini_run", FakeMini(system=True, module="MODULE REFUSED -5: this image has no module key"))
    rc, why = br.mini_step(mini, step, {}, 60)
    assert rc == 1 and "REFUSED -5" in why
    monkeypatch.setattr(br, "mini_run", FakeMini())
    rc, why = br.mini_step(mini, step, {}, 60)
    assert rc == 1 and "no BLOWFANG system image" in why
    # a module that is to stay (SURF as the radio's screen): the word "stay" goes to the tool, and
    # only "still running" passes; a later "stop" ends it
    fake = FakeMini(system=True, module="MODULE RUNNING (4 lines of its own so far, 81.0 s with the upload): left"
                                        " running, `stop` ends it")
    monkeypatch.setattr(br, "mini_run", fake)
    stay = dict(step, expect="running")
    assert br.mini_step(mini, stay, {}, 60) == (0, None)
    assert fake.calls[-1] == ["mini_system.py", "/dev/ttyUSB7", "mod", str(mod), "30", "stay"]
    rc, why = br.mini_step(mini, step, {}, 60)                            # it was to end, and runs on
    assert rc == 1 and why.startswith("MODULE RUNNING")
    fake = FakeMini(system=True)
    monkeypatch.setattr(br, "mini_run", fake)
    rc, why = br.mini_step(mini, stay, {}, 60)                            # it was to stay, and returned
    assert rc == 1 and why.startswith("MODULE END")
    assert br.mini_step(mini, {"do": "mini.system", "ask": "stop"}, {}, 60) == (0, None)
    assert fake.calls[-1] == ["mini_system.py", "/dev/ttyUSB7", "stop"]
    monkeypatch.setattr(br, "mini_run", FakeMini(system=True, module="MODULE HUNG 00000190: the watchdog ended it"))
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "stop"}, {}, 60)
    assert rc == 1 and why.startswith("MODULE HUNG")
    monkeypatch.setattr(br, "mini_run", FakeMini(system=True, module="NO MODULE RUNNING"))
    rc, why = br.mini_step(mini, {"do": "mini.system", "ask": "stop"}, {}, 60)
    assert rc == 1 and why.startswith("NO MODULE RUNNING")


def test_mini_identify_is_not_fooled_by_n39(mini, monkeypatch):
    fake = FakeMini(diag=99)
    monkeypatch.setattr(br, "mini_run", fake)
    rc, why = br.mini_step(mini, {"do": "mini.identify"}, {}, 60)
    assert rc == 1 and "N39 is running" in why
    assert all(c[0] == "mini_native_diag.py" for c in fake.calls)       # not one ping went out


def test_mini_armed_wait_passes_once_update_mode_answers(mini, monkeypatch):
    fake = FakeMini(diag=2, silent=3)
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, {"do": "mini.identify", "wait_s": 600, "timeout": 700}, {}, 700) == (0, None)
    assert [c[0] for c in fake.calls].count("mini_fw_update.py") == 4


def test_mini_flash_through_update_mode(mini, monkeypatch):
    fake = FakeMini()
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, MINI_OK, {}, 600) == (0, None)
    assert fake.calls[-1] == ["mini_fw_update.py", "/dev/ttyUSB7", "flash",
                              str(br.mini_image_path("images/mini-native-n39.ufw")), br.MINI_N39_SHA256]
    log = open(os.path.join(mini.rd, "runner.log")).read()
    assert "the way back to stock: NOT on hamlet" in log and "full, on the charger" in log


def test_mini_flash_refuses_when_n39_would_take_it_instead(mini, monkeypatch):
    fake = FakeMini(diag=99)
    monkeypatch.setattr(br, "mini_run", fake)
    rc, why = br.mini_step(mini, MINI_OK, {}, 600)
    assert rc == 1 and "N39 is running" in why
    assert not any("flash" in c for c in fake.calls)


def test_mini_trial_image_is_checked_and_goes_through_n39(mini, monkeypatch):
    step = dict(MINI_OK, kind="trial", via="n39", image="images/trial1.ufw", sha256="1" * 64, commit="ccfa9b7")
    fake = FakeMini(diag=99)
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_step(mini, step, {}, 600) == (0, None)
    assert [c[0] for c in fake.calls] == ["mini_image.py", "mini_native_diag.py", "mini_fw_update.py"]
    assert fake.calls[0][1:] == ["check-trial", str(br.mini_image_path("images/mini-native-n39.ufw")),
                                 str(br.mini_image_path("images/trial1.ufw"))]
    monkeypatch.setattr(br, "mini_run", FakeMini(diag=99, trial_ok=False))
    with pytest.raises(br.Refused, match="not N39 with one trial blob"):
        br.mini_step(mini, step, {}, 600)
    monkeypatch.setattr(br, "mini_run", FakeMini(diag=99, keyed=True))
    assert "keyed" in br.mini_step(mini, step, {}, 600)[1]
    monkeypatch.setattr(br, "mini_run", FakeMini(diag=0))
    assert "does not answer" in br.mini_step(mini, step, {}, 600)[1]


def test_mini_stage_checks_the_core_and_runs_the_staging_script(mini, work, monkeypatch):
    core = work / "core.bin"
    core.write_bytes(b"core")
    step = {"do": "mini.stage", "core": str(core), "sha256": "f" * 64, "commit": "ccfa9b7", "battery": "Jeff: full"}
    assert br.check_job(job("m", step, freq_mhz="bench")) == []
    for bad in (dict(step, sha256="12"), dict(step, commit=None), dict(step, battery=" "), dict(step, core=""),
                dict(step, args=["x"]), dict(step, background=True)):
        assert problems(job("m", bad, freq_mhz="bench")), bad
    fake = FakeMini()
    monkeypatch.setattr(br, "mini_run", fake)
    assert br.mini_stage_step(mini, step, {}, 120) == (0, None)
    assert fake.calls == [["stage_trial.py", "--core", str(core), "--commit", "ccfa9b7", "--battery", "Jeff: full",
                           "--work", str(work), "--checkout", br.job_checkout(mini.job)]]
    with pytest.raises(br.Refused, match="sha256"):
        br.mini_stage_step(mini, dict(step, sha256="e" * 64), {}, 120)
    with pytest.raises(br.Refused, match="no "):
        br.mini_stage_step(mini, dict(step, core=str(work / "none.bin")), {}, 120)
    bi = pytest.importorskip("bench_inbox")
    assert not any("mini.stage" in p for p in bi.remote_rules(job("m", dict(step, core="job:core.bin"), freq_mhz="bench")))
    # the battery text's limit is the runner's: the inbox lint says so before the push
    long = job("m", dict(step, core="job:core.bin", battery="x" * 201), freq_mhz="bench")
    assert any("1-200" in p for p in bi.remote_rules(long))
    assert bi.job_refs(job("m", dict(step, core="job:core.bin"), freq_mhz="bench")) == [("job:", "core.bin")]
    assert any("job:NAME" in p for p in bi.remote_rules(job("m", step, freq_mhz="bench")))


NEXT_ID = {"do": "mini.system", "ask": "id"}
NEXT_STAGE = {"do": "mini.stage", "core": "core.bin", "sha256": "f" * 64, "commit": "ccfa9b7",
              "battery": "measured by mini.next", "boot": True}
NEXT_REPORT = "REPORT (try 1): BFSY 11 rf=4829 r30=BFF1 bat=713 mv={mv} cal=1 pam=B4 icrc=EEF1"


def test_mini_next_needs_the_jobs_own_staging_an_identification_and_a_sane_floor():
    """Jeff, 2026-12-15 (no overnight blocks): the inbox may send a keyed in-band Mini flash"""
    assert br.check_job(job("m", NEXT_ID, NEXT_STAGE, {"do": "mini.next"}, freq_mhz="bench", identify=False)) == []
    assert br.check_job(job("m", NEXT_ID, NEXT_STAGE, {"do": "mini.next", "min_mv": 7800}, freq_mhz="bench",
                            identify=False)) == []
    for bad in ({"do": "mini.next", "min_mv": 7000},            # never under the floor
                {"do": "mini.next", "min_mv": 9000},
                {"do": "mini.next", "min_mv": "7600"},
                {"do": "mini.next", "min_mv": True},
                {"do": "mini.next", "image": "images/x.ufw"},    # only the staged image
                {"do": "mini.next", "args": ["x"]},
                {"do": "mini.next", "background": True}):
        assert problems(job("m", NEXT_ID, NEXT_STAGE, bad, freq_mhz="bench", identify=False)), bad
    assert "mini.stage step before" in problems(job("m", NEXT_ID, {"do": "mini.next"}, NEXT_STAGE,
                                                    freq_mhz="bench", identify=False))
    assert "identify" in problems(job("m", NEXT_STAGE, {"do": "mini.next"}, freq_mhz="bench", identify=False))
    # a flash uses the identification up, but a passed mini.next (like mini.flash) ends on the
    # loader's RESULT 0x00 and the new image's report: that identifies the radio again
    assert br.identifying_radio({"do": "mini.next"}) == "uv5rmini"
    assert "mini.next" in br.FLASH_STEPS and br.gated_radio({"do": "mini.next"}) == "uv5rmini"
    bi = pytest.importorskip("bench_inbox")
    remote = job("m", NEXT_ID, dict(NEXT_STAGE, core="job:core.bin"), {"do": "mini.next"}, freq_mhz="bench",
                 identify=False)
    remote.pop("checkout")                                          # the runner sets it for an inbox job
    assert bi.remote_rules(remote) == []
    assert "local submit" in " ".join(bi.remote_rules(dict(remote, steps=remote["steps"] + [MINI_OK])))


def test_mini_stage_records_the_keyed_image_mini_next_flashes(mini, work, monkeypatch):
    core = work / "core.bin"
    core.write_bytes(b"core")
    step = dict(NEXT_STAGE, core=str(core))
    out = ("core.bin 4 bytes sha256 " + "c" * 64 + " (commit ccfa9b7)\n"
           "images/trial1-ccfa9b7.ufw: 9 bytes sha256 " + "1" * 64 + " (trial, stamp 1)\n"
           "images/trial5-ccfa9b7.ufw: 9 bytes sha256 " + "5" * 64 + " (trial, stamp 5)\n")
    monkeypatch.setattr(br, "mini_run", lambda ctx, argv, t, env, o: (0, None, out))
    assert br.mini_stage_step(mini, step, {}, 120) == (0, None)
    assert mini.mini_staged == ("trial5-ccfa9b7.ufw", "5" * 64) and mini.mini_staged_commit == "ccfa9b7"
    assert br.mini_stage_step(mini, dict(step, boot=False), {}, 120) == (0, None)
    assert mini.mini_staged == ("trial1-ccfa9b7.ufw", "1" * 64)
    monkeypatch.setattr(br, "mini_run", lambda ctx, argv, t, env, o: (0, None, out + "NOT KEYED (--unkeyed)\n"))
    br.mini_stage_step(mini, step, {}, 120)
    assert mini.mini_staged is None


def test_mini_next_reads_the_battery_then_flashes_the_staged_image(mini, monkeypatch):
    reports = []
    monkeypatch.setattr(br, "mini_run", lambda ctx, argv, t, env, o: (0, None, reports.pop(0)))
    done = []
    monkeypatch.setattr(br, "mini_step", lambda ctx, step, env, t: done.append(step) or (0, None))
    assert br.mini_next_step(mini, {"do": "mini.next"}, {}, 900)[0] == 1     # nothing staged
    mini.mini_staged, mini.mini_staged_commit = ("trial5-ccfa9b7.ufw", "5" * 64), "ccfa9b7"
    for mv, floor in ((7300, None), (7700, 7800), (9900, None)):
        reports[:] = [NEXT_REPORT.format(mv=mv)]
        rc, why = br.mini_next_step(mini, {"do": "mini.next"} if floor is None else {"do": "mini.next", "min_mv": floor},
                                    {}, 900)
        assert rc == 1 and "no flash" in why and done == [], (mv, floor)
    reports[:] = ["REPORT (try 1): BFSY 3 rf=4829 r30=BFF1"]                 # an image with no battery reading
    assert "mv=" in br.mini_next_step(mini, {"do": "mini.next"}, {}, 900)[1] and done == []
    reports[:] = ["NO SYSTEM IMAGE ANSWERED"]
    assert "BFSY" in br.mini_next_step(mini, {"do": "mini.next"}, {}, 900)[1] and done == []
    reports[:] = [NEXT_REPORT.format(mv=7753), NEXT_REPORT.format(mv=7740).replace("BFSY 11", "BFSY 12")]
    assert br.mini_next_step(mini, {"do": "mini.next"}, {}, 900) == (0, None)
    assert done[0] == {"do": "mini.system", "ask": "update"}
    assert done[1]["image"] == "images/trial5-ccfa9b7.ufw" and done[1]["sha256"] == "5" * 64
    assert done[1]["commit"] == "ccfa9b7" and "7753 mV" in done[1]["battery"]
    assert mini.ids["uv5rmini"]["evidence"].startswith("BFSY 11")
    done.clear()
    reports[:] = [NEXT_REPORT.format(mv=7753), "NO SYSTEM IMAGE ANSWERED"]   # flashed, the new image is silent
    assert "update core" in br.mini_next_step(mini, {"do": "mini.next"}, {}, 900)[1]


def test_mini_flash_reports_the_radios_result(mini, monkeypatch):
    monkeypatch.setattr(br, "mini_run", FakeMini(result="RESULT 0x97 in app: unknown"))
    assert br.mini_step(mini, MINI_OK, {}, 600) == (1, "the update ended with result 0x97 in the app")
    monkeypatch.setattr(br, "mini_run", FakeMini(result="No frame from the radio for 60 s"))
    assert "no result from the radio" in br.mini_step(mini, MINI_OK, {}, 600)[1]
    with pytest.raises(br.Refused, match="sha256"):
        br.mini_step(mini, dict(MINI_OK, image="images/trial1.ufw"), {}, 600)


def test_identify_reassigns_the_uv21s_silent_cable_to_the_mini_but_never_the_k6s(work, hub, monkeypatch):
    """Jeff moved the Mini onto the UV-21's cable (2026-12-06): --reassign lets the job say so"""
    devs, links, _ = hub
    heard = {devs["ttyUSB4"]: b"", devs["ttyUSB5"]: b""}
    monkeypatch.setattr(br, "listen_ro", lambda ds, s: {d: heard[d] for d in ds})
    name = os.path.basename(links["ttyUSB5"])
    save_map(uv21=links["ttyUSB5"])
    rc, out = identify(work, {"do": "serial.identify", "args": ["--assign", f"uv5rmini={name}", "--reassign", "--save"]})
    assert rc == (0, None) and out["saved"]
    m = br.cable_map()
    assert m["uv5rmini"]["link"].endswith(name) and "uv21" not in m
    save_map(k6=links["ttyUSB5"])
    rc, out = identify(work, {"do": "serial.identify", "args": ["--assign", f"uv5rmini={name}", "--reassign", "--save"]})
    assert rc[0] == 1 and "K6 cable" in rc[1]
    heard[devs["ttyUSB5"]] = b"alive surf\r\n"                      # a UV-21 really is there: not silent
    save_map(uv21=links["ttyUSB5"])
    rc, out = identify(work, {"do": "serial.identify", "args": ["--assign", f"uv5rmini={name}", "--reassign", "--save"]})
    assert rc[0] == 1
    assert not br.identify_args_ok(["--reassign", "--save"]) and not br.identify_args_ok(["--reassign"])
    assert br.identify_args_ok(["--assign", "uv5rmini=p", "--reassign", "--save"])


def test_the_docstring_lists_every_step_one_a_line():
    """the module docstring's step list (one a line: two branches adding steps don't collide)
    names exactly STEP_TIMEOUT's steps"""
    doc = br.__doc__
    block = doc[doc.index("turned into one command of the bench's own tools:\n"):doc.index("There is no step")]
    listed = [ln.strip() for ln in block.splitlines()[1:] if ln.strip()]
    assert all(" " not in x and "," not in x for x in listed)
    assert sorted(listed) == sorted(br.STEP_TIMEOUT)


def test_mini_saver_step_checked(work):
    good = {"do": "mini.saver", "set": "on", "module": "/tmp/saver.m5u", "sha256": "5" * 64, "idle_min": 10}
    assert br.check_job(job("s", steps=[good], freq_mhz="bench")) == []
    assert br.check_job(job("s", steps=[{"do": "mini.saver", "set": "off"}], freq_mhz="bench")) == []
    for bad in (
        {"do": "mini.saver"},
        {"do": "mini.saver", "set": "maybe"},
        dict(good, idle_min=1),
        dict(good, idle_min=241),
        dict(good, idle_min="10"),
        dict(good, module="/tmp/saver.c"),
        dict(good, sha256="x"),
        {"do": "mini.saver", "set": "off", "idle_min": 5},
        dict(good, background=True),
    ):
        assert br.check_job(job("s", steps=[bad], freq_mhz="bench")), bad


class SaverMini:
    """stands in for saver_tool: the Mini's report (key, frequency, module state) and what was asked"""

    def __init__(self):
        self.key, self.hz, self.mod, self.answer = "FF", "440850000", "2", True
        self.asked = []

    def __call__(self, args, timeout, st=None):
        self.asked.append(args[0])
        if not self.answer:
            return 1, "NO SYSTEM IMAGE ANSWERED: five requests, no BFSY line"
        if args[0] == "id":
            return 0, (f"REPORT (try 1): BFSY 8 rf=4829 r30=BFF1 hz={self.hz} lv=07C sq=0 mon=0 tune=1 "
                       f"mod={self.mod} key={self.key} ptt=0 lcdfault=0 bat=741")
        if args[0] == "mod":
            self.mod = "5"
            return 0, "   ss start mhz=24\nMODULE RUNNING (1 lines of its own so far, 9.0 s with the upload)"
        if args[0] == "stop":
            was, self.mod = self.mod, "2"
            return (0, "   ss wake why=stop\nMODULE END 00000002") if was == "5" else (1, "NO MODULE RUNNING")
        return 1, "?"


def test_mini_saver_idle_start_wake_and_stop(work, monkeypatch, tmp_path):
    monkeypatch.setattr(br, "SAVER_RUN", {})
    mini = SaverMini()
    monkeypatch.setattr(br, "saver_tool", mini)
    mod, sha = stage(work, "saver.m5u", b"M5M module")
    ctx = br.Ctx(job("s", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    clock = [1000.0]
    tick = lambda: br.saver_tick(now=lambda: clock[0])  # noqa: E731
    assert tick() is None                                   # off: nothing asked
    assert br.mini_saver_step(ctx, {"do": "mini.saver", "set": "on", "module": mod, "sha256": sha,
                                    "idle_min": 5}) == (0, None)
    assert br.saver_state()["on"] and os.path.isfile(br.saver_path("mini-saver.m5u"))
    br.SAVER_RUN["activity"] = clock[0]
    assert tick() == "busy"
    clock[0] += 30
    assert tick() is None                                   # once a minute at most
    clock[0] += 200
    mini.hz = "440875000"                                   # someone stepped UP: the idle time starts again
    assert tick() == "busy"
    clock[0] += 240
    assert tick() == "busy"                                 # 4 min since the step
    clock[0] += 70
    assert tick() == "started" and br.saver_running()
    clock[0] += 70
    assert tick() == "module running"
    st = br.saver_status()                                  # what status.json shows
    assert st["on"] and st["running"] and st["last"] == "module running" and st["idle_min"]
    since = st["since"]
    clock[0] += 70
    assert tick() == "module running" and br.saver_status()["since"] == since   # unchanged: no push
    # a runner that re-executes (a self-update) still knows the module is its own
    br.SAVER_RUN.clear()
    assert br.saver_running()
    mini.mod = "2"                                          # a key on the radio woke it
    clock[0] += 70
    assert tick() == "woken" and not br.saver_running()
    clock[0] += 70
    assert tick() == "busy"
    clock[0] += 300
    assert tick() == "started"
    assert br.saver_stop("before a Mini job") and not br.saver_running() and mini.mod == "2"
    # someone else's module (SURF left running): left alone, never counted as ours
    mini.mod = "5"
    clock[0] += 400
    assert tick() == "module running" and not br.saver_running()
    # the cable out: nothing to do, and the idle time starts again when the radio answers
    mini.mod, mini.answer = "2", False
    clock[0] += 400
    assert tick() == "no report"
    mini.answer = True
    clock[0] += 70
    assert tick() == "busy"
    # the module file changed under it: off until a mini.saver step sets it again
    open(br.saver_path("mini-saver.m5u"), "wb").write(b"other")
    clock[0] += 400
    assert tick() == "module changed" and not br.saver_state()["on"]
    # off: stops ours first
    br.mini_saver_step(ctx, {"do": "mini.saver", "set": "on", "module": mod, "sha256": sha})
    br.SAVER_RUN["activity"] = clock[0] - 700
    clock[0] += 70
    assert tick() == "started"
    assert br.mini_saver_step(ctx, {"do": "mini.saver", "set": "off"}) == (0, None)
    assert not br.saver_state()["on"] and not br.saver_running() and mini.asked[-1] == "stop"
    # paused: nothing asked
    br.mini_saver_step(ctx, {"do": "mini.saver", "set": "on", "module": mod, "sha256": sha})
    br.ensure_dirs()
    open(br.qdir("PAUSE"), "w").write("tests")
    n = len(mini.asked)
    clock[0] += 400
    assert tick() is None and len(mini.asked) == n


# ---- the Mini in service: a resident module (Jeff 2026-12-15) ----

def test_mini_resident_step_checked(work):
    good = {"do": "mini.resident", "set": "on", "module": "/tmp/pignus.m5u", "sha256": "5" * 64,
            "name": "PigAlarm relay"}
    assert br.check_job(job("r", steps=[good], freq_mhz="bench")) == []
    assert br.check_job(job("r", steps=[{"do": "mini.resident", "set": "off", "stop": True}], freq_mhz="bench")) == []
    for bad in (
        {"do": "mini.resident"},
        {"do": "mini.resident", "set": "maybe"},
        dict(good, name=""),
        dict(good, name="x" * 41),
        dict(good, module="/tmp/pignus.c"),
        dict(good, sha256="x"),
        dict(good, background=True),
        {"do": "mini.resident", "set": "off", "name": "x"},
        {"do": "mini.resident", "set": "off", "stop": "yes"},
    ):
        assert br.check_job(job("r", steps=[bad], freq_mhz="bench")), bad
    assert br.check_job(job("r", steps=[{"do": "mini.system", "ask": "id"}], borrow=["uv380"]))


def test_k6_resident_step_checked(work):
    good = {"do": "k6.resident", "set": "on", "args": ["morsecw", "CW_WPM=20"], "name": "PigAlarm receiver"}
    assert br.check_job(job("r", steps=[good], freq_mhz="bench")) == []
    assert br.check_job(job("r", steps=[dict(good, start=False)], freq_mhz="bench")) == []
    assert br.check_job(job("r", steps=[{"do": "k6.resident", "set": "off"}], freq_mhz="bench")) == []
    for bad in (
        {"do": "k6.resident"},
        dict(good, set="maybe"),
        dict(good, name=""),
        dict(good, args=[]),
        dict(good, args=["nosuchmodule"]),
        dict(good, args=["morsecw", "wpm=20"]),
        dict(good, start="no"),
        dict(good, background=True),
        {"do": "k6.resident", "set": "off", "name": "x"},
    ):
        assert br.check_job(job("r", steps=[bad], freq_mhz="bench")), bad


def test_k6_resident_guards_and_restores(work, monkeypatch):
    ran = []

    def tool(argv, timeout):
        ran.append(argv)
        log = argv[argv.index("--log") + 1]
        open(log, "w").write("K6 CABLE run\nK6 MOD run serial=1 code=100 B\n")
        return 0, ""
    monkeypatch.setattr(br, "k6_tool", tool)
    owner = job("own", freq_mhz="bench", who="pigstay")
    ctx = br.Ctx(owner, str(work / "rd"), rig=lambda *a: "0")
    step = {"do": "k6.resident", "set": "on", "args": ["morsecw", "CW_WPM=20"], "name": "PigAlarm receiver"}
    # already running: recorded, nothing sent
    assert br.k6_resident_step(ctx, dict(step, start=False)) == (0, None) and not ran
    st = br.k6_resident_state()
    assert st["on"] and st["who"] == "pigstay" and st["args"] == ["morsecw", "CW_WPM=20"]
    # someone else's K6 job is refused unless it borrows the radio; jobs off the K6 run
    other = [{"do": "mod.run", "radio": "k6", "args": ["morsecw"], "seconds": 30}]
    assert "the K6 is in service for pigstay" in problems(job("x", steps=other, who="pig16"))
    assert br.check_job(job("x", steps=other, who="pig16", borrow=["k6"])) == []
    assert br.check_job(job("x", steps=other, who="pigstay")) == []
    assert br.check_job(job("x", steps=[{"do": "wait", "seconds": 5}], who="pig16", freq_mhz="bench")) == []
    assert "only they" in problems(job("x", steps=[dict(step)], who="pig16", freq_mhz="bench"))
    # after a borrowing job the runner sends the module again, with its settings
    got = br.k6_resident_after(job("x", steps=other, who="pig16", borrow=["k6"]), {"status": "done"})
    assert got["restored"] and ran[-1][ran[-1].index("run") + 1].endswith("c/k6/mod/morsecw.c")
    assert "CW_WPM=20" in ran[-1] and br.k6_resident_state()["restarts"] == 1
    assert br.k6_resident_status()["last"] == "running"
    # a job off the K6 leaves it alone; the job that set it too
    n = len(ran)
    assert br.k6_resident_after(job("y", steps=[{"do": "wait", "seconds": 5}]), {"status": "done"}) is None
    assert br.k6_resident_after(dict(owner, steps=[step]), {"status": "done"}) is None and len(ran) == n
    # a start that finds no cable session says so
    monkeypatch.setattr(br, "k6_tool", lambda argv, timeout: (1, "stopped: no cable session"))
    got = br.k6_resident_after(job("x", steps=other, who="pig16", borrow=["k6"]), {"status": "done"})
    assert not got["restored"] and "no cable session" in got["note"]
    # off: the owner ends the service; others' jobs run again
    assert br.k6_resident_step(ctx, {"do": "k6.resident", "set": "off"}) == (0, None)
    assert br.check_job(job("x", steps=other, who="pig16")) == []


def test_mini_resident_guards_restores_and_watches(work, monkeypatch):
    monkeypatch.setattr(br, "RESIDENT_RUN", {})
    monkeypatch.setattr(br, "SAVER_RUN", {})
    mini = SaverMini()
    monkeypatch.setattr(br, "saver_tool", mini)
    mod, sha = stage(work, "pignus.m5u", b"M5M pignus")
    owner = job("own", freq_mhz="bench", who="pigstay")
    ctx = br.Ctx(owner, str(work / "rd"), rig=lambda *a: "0")
    step = {"do": "mini.resident", "set": "on", "module": mod, "sha256": sha, "name": "PigAlarm relay"}
    assert br.mini_resident_step(ctx, step) == (0, None)
    assert mini.mod == "5" and mini.asked[-2:] == ["stop", "mod"]
    st = br.resident_state()
    assert st["on"] and st["who"] == "pigstay" and os.path.isfile(br.resident_path("mini-resident.m5u"))
    # someone else's Mini job is refused unless it borrows the radio
    other = [{"do": "mini.system", "ask": "stop"}]
    assert "in service for pigstay" in problems(job("x", steps=other, who="pig16"))
    assert br.check_job(job("x", steps=other, who="pig16", borrow=["uv5rmini"])) == []
    assert br.check_job(job("x", steps=other, who="pigstay")) == []          # the owner's own
    assert br.check_job(job("x", steps=[{"do": "wait", "seconds": 5}], who="pig16", freq_mhz="bench")) == []
    assert "only they" in problems(job("x", steps=[dict(step)], who="pig16", freq_mhz="bench"))
    # after a borrowing job that stopped it, the runner puts it back
    mini.mod = "2"
    got = br.resident_after(job("x", steps=other, who="pig16", borrow=["uv5rmini"]), {"status": "done"})
    assert got["restored"] and mini.mod == "5"
    # the job that set it leaves it as it is
    n = len(mini.asked)
    assert br.resident_after(dict(owner, steps=[step]), {"status": "done"}) is None and len(mini.asked) == n
    # the idle look: running, then found stopped and restarted (and counted)
    clock = [1000.0]
    tick = lambda: br.resident_tick(now=lambda: clock[0])  # noqa: E731
    assert tick() == "running"
    clock[0] += 10
    assert tick() is None                                   # every few minutes at most
    mini.mod = "2"
    clock[0] += br.RESIDENT_POLL_S
    assert tick() == "restarted" and mini.mod == "5" and br.resident_state()["restarts"] == 1
    assert br.resident_status()["last"] == "restarted"
    # the screensaver never starts while a resident is on
    br.mini_saver_step(ctx, {"do": "mini.saver", "set": "on", "module": mod, "sha256": sha})
    br.SAVER_RUN["activity"] = -1e9
    assert br.saver_tick(now=lambda: clock[0]) is None
    # off: the owner ends the service; others' jobs run again
    assert br.mini_resident_step(ctx, {"do": "mini.resident", "set": "off", "stop": True}) == (0, None)
    assert not br.resident_state()["on"] and mini.mod == "2"
    assert br.check_job(job("x", steps=other, who="pig16")) == []
    clock[0] += br.RESIDENT_POLL_S
    assert tick() is None


def test_ic7100_rec(work):
    """the IC-7100's receive audio to a WAV in the run folder: never keys, no rigctld, may run in
    the background (Jeff 2026-12-25)"""
    st = {"do": "ic7100.rec", "seconds": 300, "file": "take.wav", "background": True, "no_operator": True}
    assert problems(job("b", st, freq_mhz="bench")) == ""
    argv, cwd, bg = br.command(job("b", st, freq_mhz="bench"), st, br.run_dir("b"))
    assert bg and argv[:3] == ["timeout", "-s", "INT"] and "parec" in argv
    assert argv[-1] == os.path.join(br.run_dir("b"), "take.wav")
    assert not br.uses_ic7100(st)
    for bad in ({"seconds": 0, "file": "a.wav"}, {"seconds": 5000, "file": "a.wav"},
                {"seconds": 10, "file": "../a.wav"}, {"seconds": 10, "file": "a.raw"},
                {"seconds": 10, "file": "a.wav", "args": ["x"]}):
        assert "ic7100.rec" in problems(job("b", dict({"do": "ic7100.rec", "no_operator": True}, **bad),
                                            freq_mhz="bench"))


def voice_take_job(**kw):
    return job("v", dict({"do": "voice.take", "seconds": 60, "file": "take.wav", "cw_hz": 145750700,
                          "module_ready": "MOD say usbvfo 145", "ready_s": 10}, **kw), freq_mhz="bench")


def test_voice_take_is_not_armed_until_the_module_says_it_runs(work, monkeypatch):
    """2026-12-25: a take sat armed with no module behind it; now it fails, and says why"""
    monkeypatch.setattr(br, "command", fake_command({"voice.take": [sys.executable, "-c", "print('rec')"]}))
    rd = work / "rd"
    rd.mkdir()
    (rd / "k6mod.log").write_text("K6 EX stay=1\n")
    res = br.run_job(voice_take_job(), str(rd), Rig())
    assert res["status"] == "failed" and "never said it runs" in res["reason"], res
    a = json.load(open(rd / "arm.json"))
    assert a["phase"] == "failed" and "armed_utc" not in a
    assert "rec" not in open(rd / "runner.log").read()                 # the recorder never started


def test_voice_take_arms_on_the_modules_line(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({"voice.take": [sys.executable, "-c", "print('rec')"]}))
    rd = work / "rd"
    rd.mkdir()
    later(rd / "k6mod.log", "K6 MOD run serial=1", "K6 MOD say usbvfo 145.75000 USB")
    res = br.run_job(voice_take_job(), str(rd), Rig())
    assert res["status"] == "done", res
    a = json.load(open(rd / "arm.json"))
    assert a["phase"] == "done" and a["armed_utc"] and a["name"] == "VOICE TAKE"
    log = open(rd / "runner.log").read()
    assert "ARMED " in log and "rec" in log


def test_voice_take_stops_when_the_module_ends(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command(
        {"voice.take": [sys.executable, "-c", "import time; time.sleep(30)"]}))
    rd = work / "rd"
    rd.mkdir()
    (rd / "k6mod.log").write_text("K6 MOD say usbvfo 145.75000 USB\n")
    later(rd / "k6mod.log", "K6 MOD ret=0", after=1.5)
    t0 = time.time()
    res = br.run_job(voice_take_job(), str(rd), Rig())
    assert res["status"] == "failed" and "module ended" in res["reason"], res
    assert time.time() - t0 < 25
    assert json.load(open(rd / "arm.json"))["phase"] == "failed"


def test_voice_take_refuses_a_module_that_already_ended(work, monkeypatch):
    monkeypatch.setattr(br, "command", fake_command({"voice.take": [sys.executable, "-c", "print('rec')"]}))
    rd = work / "rd"
    rd.mkdir()
    (rd / "k6mod.log").write_text("K6 MOD say usbvfo 145.75000 USB\nK6 MOD ret=0\n")
    res = br.run_job(voice_take_job(), str(rd), Rig())
    assert res["status"] == "failed" and "already ended" in res["reason"], res


def test_a_talk_take_cant_use_a_plain_recording(work):
    """Jeff 2026-12-25: a take where he talks uses the level trigger and the ident (voice.take); a
    plain ic7100.rec must say nobody is at the radio"""
    st = {"do": "ic7100.rec", "seconds": 300, "file": "take.wav"}
    assert "uses voice.take" in problems(job("b", st, freq_mhz="bench"))
    assert "uses voice.take" in problems(job("b", dict(st, no_operator="yes"), freq_mhz="bench"))


def test_voice_take(work):
    """the level-triggered take: bench_voicetake.py, the Pluto's ident checked as a pluto cw step"""
    st = {"do": "voice.take", "seconds": 1200, "file": "take.wav", "idle_s": 90, "cw_hz": 145750700, "cw_gain": -10,
          "module_ready": "MOD say usbvfo"}
    assert problems(job("v", st, freq_mhz="bench")) == ""
    argv, cwd, bg = br.command(job("v", st, freq_mhz="bench"), st, br.run_dir("v"))
    assert not bg and argv[1].endswith("tools/bench_voicetake.py")
    assert argv[2] == os.path.join(br.run_dir("v"), "take.wav")
    assert argv[3:-1] == ["--seconds", "1200", "--idle-s", "90", "--cw-hz", "145750700", "--cw-gain", "-10",
                          "--as"]
    assert not br.uses_ic7100(st)
    for bad in ({"seconds": 0}, {"seconds": 5000}, {"file": "../a.wav"}, {"idle_s": 2}, {"cw_hz": "x"},
                {"cw_gain": True}, {"background": True}, {"args": ["x"]}, {"module_ready": None},
                {"module_ready": "("}, {"module_exit": "("}, {"module_log": "../k6.log"}, {"ready_s": 2}):
        assert "voice.take" in problems(job("v", dict(st, **bad), freq_mhz="bench")), bad
    assert "ident" in problems(job("v", dict(st, cw_gain=0), freq_mhz="bench"))       # over the Pluto's cap
    assert "ident" in problems(job("v", dict(st, cw_hz=118000000), freq_mhz="bench"))  # airband


def test_k6_slot_install_names_what_it_replaces(work, tmp_path, monkeypatch):
    """Jeff, 2026-12-27: a load knows what the K6's SPI library holds without asking"""
    st = {"do": "mod.run", "radio": "k6", "args": ["usbtrx"], "install": 23, "replaces": "USB TRX", "seconds": 90}
    assert br.check_job(job("lib", st)) == []
    argv, _, bg = br.command(job("lib", st), st, br.run_dir("lib"))
    i = argv.index("--install")
    assert argv[i:i + 3] == ["--install", "23", "--replaces=USB TRX"] and not bg
    # no name: the job goes in, and k6_install.py refuses at the radio, saying what the slot holds
    old = {k: v for k, v in st.items() if k != "replaces"}
    assert br.check_job(job("lib", old)) == []
    assert not any("--replaces" in a for a in br.command(job("lib", old), old, br.run_dir("lib"))[0])
    for bad in ("", "THIRTEEN CHAR", 15, None, "DMR\nRX"):
        assert "replaces: the slot's module by name" in problems(job("lib", dict(st, replaces=bad))), bad
    run = dict(old, replaces="USB TRX")
    del run["install"]
    assert "replaces is an install's" in problems(job("lib", run))
    # a checkout whose tool writes without looking: refused before anything reaches the radio
    monkeypatch.setattr(br, "k6_install_checks_slot", lambda co: False)
    assert "without looking at what the slot holds" in problems(job("lib", st))
    assert br.check_job(job("lib", {k: v for k, v in old.items() if k != "install"})) == []
    monkeypatch.undo()
    assert br.k6_install_checks_slot(REPO) and not br.k6_install_checks_slot(str(tmp_path))
