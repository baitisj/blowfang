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
