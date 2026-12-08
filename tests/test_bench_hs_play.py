"""tools/bench_hs_play.py: link packets for mod/hsplay.c and the heard-vs-PC comparison."""
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bench_hs_play as bp  # noqa: E402


def test_selftest_passes():
    assert bp.selftest() == 0


def test_packets_match_hssotto_layout():
    pk = bp.packets(bytes(6 * 13))
    assert [d[3] for d in pk] == [6, 6, 1]
    assert [d[1] | d[2] << 8 for d in pk] == [0, 6, 12]
