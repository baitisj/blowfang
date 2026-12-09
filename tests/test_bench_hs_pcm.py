"""tools/bench_hs_pcm.py: the headset voice kept by radios/uv5rmini/mod/hspcm.c gathered from
its cable lines (whole talks, gaps, repeats, FNV-1a)."""
import base64
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "tools"))
import bench_hs_pcm as hp  # noqa: E402


def test_selftest():
    assert hp.selftest() == 0


def test_bad_fnv_is_not_whole(tmp_path):
    body = bytes(range(96))
    lines = ["hs raw 1 0 " + base64.b64encode(body[:48]).decode(),
             "hs raw 1 48 " + base64.b64encode(body[48:]).decode(),
             "hs raw end talk=1 n=96 fnv=%08x" % (hp.fnv1a(body) ^ 1)]
    r = hp.gather(lines, str(tmp_path))
    assert r[0]["bytes"] == 96 and not r[0]["whole"]


def test_fnv_matches_module():
    # mod/hspcm.c's FNV-1a: offset basis 2166136261, prime 16777619
    assert hp.fnv1a(b"") == 0x811C9DC5
    assert hp.fnv1a(b"a") == 0xE40C292C
