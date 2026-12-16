"""tools/bench_bms.py: the battery BMS reader for the runner's ble.bms step, its parts that need no
Bluetooth (the JBD frames, the decoder, a session against a stand-in battery)."""
import json
import os
import sys

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bench_bms as bb  # noqa: E402


def test_selftest_passes():
    assert bb.selftest() == 0


def test_only_read_requests_are_ever_written():
    assert sorted(bb.READS) == [
        0x03,
        0x04,
        0x05,
    ]
    assert all(r.startswith(b"\xdd\xa5") and r.endswith(b"\x77") and len(r) == 7 for r in bb.READS.values())


def test_a_low_battery_decodes_with_its_protection_bits():
    f = bytearray(bb.sample_basic(soc=9))
    f[4 + 17] |= 0x02                        # cell undervoltage
    body = f[2:-3]
    f[-3:-1] = ((0x10000 - sum(body)) & 0xFFFF).to_bytes(2, "big")
    b = bb.jbd_basic(bytes(f))
    assert b["soc_pct"] == 9 and b["protection_names"] == ["cell undervoltage"]


def test_a_battery_not_of_jeffs_is_refused():
    with pytest.raises(SystemExit):
        bb.options(["read", "x.json", "--name", "BATT_0000"])


def test_the_address_keeps_only_its_makers_prefix(tmp_path):
    assert bb.prefix_only("a5:c2:37:31:29:c3") == "A5:C2:37:XX:XX:XX"
    assert bb.mask("seen 11:22:33:44:55:66 here") == "seen XX:XX:XX:XX:XX:XX here"


def test_a_session_writes_its_findings(tmp_path):
    out = tmp_path / "bms.json"
    o = bb.options(["read", str(out), "--name", "BATT_29C3", "--listen", "0", "--reads", "1"])
    si = bb.StandIn(soc=55)
    assert bb.main_read(o, si) == 0
    res = json.loads(out.read_text())
    assert res["protocol"] == "jbd" and res["soc"] == 55
    assert [e["cmd"] for e in res["jbd"]] == [
        3,
        4,
        5,
    ]
    assert res["jbd"][1]["cells_v"] == [3.333, 3.335, 3.334, 3.332]
