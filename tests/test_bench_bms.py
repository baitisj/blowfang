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


def test_an_eco_worthy_bmc_battery_reads_with_its_own_protocol(tmp_path):
    """Jeff's repeater battery from 2026-12-15 evening advertises "ECO46B0" with service 0001
    (0002 write, 0003 notify): the Eco-Worthy BMC protocol, not JBD"""
    out = tmp_path / "bms.json"
    o = bb.options(["read", str(out), "--name", "BATT_46B0", "--listen", "0", "--reads", "2", "--every", "1"])
    si = bb.StandIn(eco=True, soc=61)
    assert bb.main_read(o, si) == 0
    res = json.loads(out.read_text())
    assert res["protocol"] == "eco" and res["soc"] == 61
    assert [e["cmd"] for e in res["eco"]] == [
        0x00,
        0x11,
        0xF5,
        0x40,
        0x21,
        0x20,
        0x21,
        0x20,
        0x22,
    ]
    assert all(w in bb.ECO_READS.values() for w in si.writes)


def test_eco_worthy_frames_recorded_from_a_150_ah_pack_decode():
    """answers of a 12 V 150 Ah Eco-Worthy pack (BMC-04S001, V02) as recorded in aiobmsble's tests"""
    battery = bytes.fromhex("aa211a4a33000082fbffff2a64e4f70000f04902000300231a1a1a2c1a9108")
    status = bytes.fromhex("aa200f0000000080008000000000000000002f01")
    assert bb.EcoFramer().feed(battery + status) == [battery, status]
    b = bb.eco_battery(battery)
    assert (b["voltage_v"], b["current_a"], b["soc_pct"], b["remaining_ah"], b["full_ah"], b["cycles"]) == (
        13.13, -1.15, 42, 63.46, 150.0, 3)
    s = bb.eco_status(status)
    assert s["charge_fet"] and s["discharge_fet"] and not s["heater"] and s["alarms"] == []


def test_only_eco_worthy_read_requests_are_ever_written():
    assert sorted(bb.ECO_READS) == [
        0x00,
        0x11,
        0x20,
        0x21,
        0x22,
        0x40,
        0xF5,
    ]
    assert all(r.startswith(b"\xaa") and r[2] == 0 and len(r) == 5 for r in bb.ECO_READS.values())
