"""tools/bench_ble.py: the Bluetooth central for the runner's ble.kiss step, against a stand-in for
the radio (no Bluetooth, no bleak): the session, its result, and what never gets into a log."""
import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import bench_ble as bb  # noqa: E402

MINI = bb.OURS[0]


def test_its_own_selftest_passes(capsys):
    assert bb.selftest() == 0
    assert capsys.readouterr().out.rstrip().endswith("PASS")


def test_no_address_but_our_radios_reaches_a_log_or_the_result(tmp_path, capsys):
    """BlueZ's errors name devices and the adapter: masked in the lines and in the result's file"""
    class Rude(bb.StandIn):
        async def find(self, timeout):
            self.finds += 1
            if self.finds == 1:
                raise RuntimeError(f"org.bluez.Error.Failed: /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF via"
                                   f" 22:33:44:55:66:77 for {MINI}")
            return "radio"

    out = tmp_path / "ble.json"
    o = bb.options(["link", str(out), "--frames", "1", "--every", "5", "--scan", "1"])


    assert bb.main_link(o, Rude()) == 0
    text = out.read_text() + capsys.readouterr().out
    assert "AA_BB" not in text and "22:33:44" not in text and "XX:XX:XX:XX:XX:XX" in text and MINI in text
    res = json.loads(out.read_text())
    assert res["pass"] and res["radio"] == MINI and len(res["errors"]) == 1


def test_the_result_says_what_was_sent_and_what_came_back(tmp_path):
    out = tmp_path / "ble.json"
    assert bb.main_link(bb.options(["link", str(out), "--frames", "1", "--every", "5", "--text", "HELLO %d",
                                    "--expect", "E:HELLO %d"]), bb.StandIn()) == 0
    res = json.loads(out.read_text())
    assert [s["text"] for s in res["sent"]] == ["HELLO 1"]
    assert [f["text"] for f in res["frames"]] == ["E:HELLO 1"]
    assert len(res["notifications"]) == 2 and res["links"] == 1 and res["answers"] == res["want"] == 1
    assert "1 of 1 answers" in res["why"]


def test_a_text_too_long_for_a_link_packet_is_refused():
    for bad in (["--text", "X" * 40 + "%d"], ["--text", "caf\u00e9 %d"], ["--expect", "%d %d"]):
        try:
            bb.options(["link", "o.json", *bad])
        except SystemExit:
            continue
        raise AssertionError(f"accepted {bad}")
