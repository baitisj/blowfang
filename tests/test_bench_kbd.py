"""tools/bench_kbd.py: the stand-in BLE keyboard for the runner's ble.kbd step, its parts that need
no Bluetooth (keys, reports, the passkey and typed lines off the radio's output, the verdict, a
session against a played radio)."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bench_kbd as bk  # noqa: E402


def test_selftest_passes():
    assert bk.selftest() == 0


def test_reports_type_every_character_of_the_default_line():
    rs = bk.reports("AG7EW 73", caps_twice=False)
    assert len(rs) == 16
    assert rs[0] == bytes([2, 0, 0x04, 0, 0, 0, 0, 0])          # Shift + a
    assert all(r == bytes(8) for r in rs[1::2])


def test_only_our_radios_get_a_passkey():
    assert bk.addr_of_path("/org/bluez/hci0/dev_C2_46_4D_49_4E_01") in bk.OURS
    assert bk.addr_of_path("/org/bluez/hci0/dev_11_22_33_44_55_66") not in bk.OURS
