"""tools/bench_hfp.py: the stand-in Hands-Free headset for the runner's bt.hf step, its parts that
need no Bluetooth (the tone plan, AT answers, the verdict on the radio's lines, a session that
never finds the radio's start line)."""
import json
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bench_hfp as bh  # noqa: E402


def test_selftest_passes():
    assert bh.selftest() == 0


def test_the_slc_script_is_hfp_order():
    assert [c.split("=")[0].rstrip("?") for c in bh.AT_SLC] == [
        "AT+BRSF",
        "AT+CIND",
        "AT+CIND",
        "AT+CMER",
    ]


def test_no_start_line_fails_with_a_reason(tmp_path):
    log = tmp_path / "mini-system.out"
    log.write_text("hs host start level=5\n")
    out = tmp_path / "hf.json"
    o = bh.options(["headset", str(out), "--log", str(log), "--start-wait", "0", "--seconds", "5"])
    assert bh.main_headset(o) == 1
    res = json.loads(out.read_text())
    assert not res["pass"] and "hag st=00000001" in res["why"]


def test_a_played_session_is_judged_on_the_radio_lines(tmp_path):
    log = tmp_path / "mini-system.out"
    lines = ["hag st=00000001", "hs ev ready", "hs ev talk"]
    lines += [f"hs pcm sec={i} n=8000 rms={r} peak=9000 lost=0" for i, r in
              enumerate([6000, 6900, 6800, 100, 90, 3000, 6700, 6600], 1)]
    lines += ["hs ev stop"]
    log.write_text("\n".join(lines) + "\n")
    out = tmp_path / "hf.json"

    async def played(o, sess):
        sess.res["at_ok"] = True
        sess.res["sco"] = {"mtu": 48, "sent": 144000, "got": 144000, "got_rms": 3.0}

    o = bh.options(["headset", str(out), "--log", str(log), "--start-wait", "1"])
    assert bh.main_headset(o, run=played) == 0
    assert json.loads(out.read_text())["radio_rate"] == 8000


def test_a_listened_play_is_judged_on_the_play_lines(tmp_path):
    log = tmp_path / "mini-system.out"
    lines = [
        "hag st=00000001",
        "hs ev ready",
        "hs rx first=0 n=6 rssi=-120",
        "hs play sf=40 got=40",
        "hs play end sf=40 dec=1800/2900 us under=480 hash=0d746bb0"   # (lowercase, as the radio prints it),
    ]
    log.write_text("\n".join(lines) + "\n")
    out = tmp_path / "hf.json"

    async def listened(o, sess):
        sess.res["at_ok"] = True
        secs = [{"n": 8000, "rms": r, "tone1k": 0.0, "tone400": 0.0} for r in [1.0, 2500.0, 2200.0, 1.0]]
        sess.res["sco"] = {"mtu": 48, "sent": 64000, "got": 64000, "got_rms": 1700.0, "heard_secs": secs}

    args = ["headset", str(out), "--log", str(log), "--start-wait", "1", "--listen"]
    assert bh.main_headset(bh.options(args + ["--play-hash", "0d746bb0"]), run=listened) == 0
    res = json.loads(out.read_text())
    assert res["play"]["sf"] == 40 and res["heard_loud_secs"] == 2
    assert bh.main_headset(bh.options(args + ["--play-hash", "12345678"]), run=listened) == 1
    assert "hash" in json.loads(out.read_text())["why"]


def test_talks_option():
    import argparse
    import pytest
    assert bh.o_talks(argparse.Namespace()) == 1                 # callers without --talks
    o = bh.options(["headset", "out.json", "--log", "x.log", "--radio-opens", "--talks", "2"])
    assert bh.o_talks(o) == 2
    with pytest.raises(SystemExit):
        bh.options(["headset", "out.json", "--log", "x.log", "--talks", "9"])
