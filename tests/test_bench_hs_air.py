"""tools/bench_hs_air.py: the Mini's sotto packets against what the Pluto heard"""
import json
import os
import subprocess
import sys

TOOLS = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools")
sys.path.insert(0, TOOLS)
import bench_hs_air as hs_air  # noqa: E402


def test_selftest_passes():
    assert subprocess.run([sys.executable, os.path.join(TOOLS, "bench_hs_air.py"), "selftest"]).returncode == 0


def test_check_writes_counts_and_bitstreams(tmp_path):
    sf = bytes(range(36))
    (tmp_path / "mini.log").write_text("hs air seq=7 first=0 n=6 " + sf.hex() + "\n")
    (tmp_path / "heard.jsonl").write_text(json.dumps({"utc": "x", "seq": 7, "data": (bytes([83, 0, 0, 6]) + sf).hex()}) + "\n")
    rc = hs_air.main(["check", "--mini", str(tmp_path / "mini.log"), "--heard", str(tmp_path / "heard.jsonl"),
                      "--out", str(tmp_path / "o.json"), "--bits", str(tmp_path / "b")])
    assert rc == 0
    assert json.loads((tmp_path / "o.json").read_text())["sf_heard"] == 6
    assert (tmp_path / "b.air.bit").read_bytes() == sf == (tmp_path / "b.radio.bit").read_bytes()


def test_no_heard_file_fails(tmp_path):
    (tmp_path / "mini.log").write_text("hs air seq=1 first=0 n=1 000102030405\n")
    assert hs_air.main(["check", "--mini", str(tmp_path / "mini.log"), "--heard", str(tmp_path / "none.jsonl")]) == 1
