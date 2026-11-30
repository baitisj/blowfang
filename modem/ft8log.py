"""ft8wf's log on the host (c/k6/mod/ft8wf.c, ft8sweep.c; docs/k6-ft8-wspr.md): its rows back
from the `w` lines, and the K6's own receiver (c/k6/ft8/ft8k.c, built for the host) run over them.
tools/k6_ft8.py and modem/ft8sweep.py read logs through this. MIT licence."""
import base64
import os
import re
import subprocess
import sys
import tempfile

FLOOR = 0x44          # two bins at the floor (4 = the quantiser's noise level)


def parse(path):
    """-> (start fields {nb, f, inv, ...}, rows as bytes, lost rows)"""
    with open(path, errors="replace") as f:
        return parse_lines(f)


def parse_lines(lines):
    """parse, from the lines themselves"""
    start, rows, lost, seq = None, bytearray(), 0, 0
    for ln in lines:
        m = re.search(r"ft8wf (start|gain) (.*)$", ln)
        if m:
            kv = dict(kv.split("=", 1) for kv in m.group(2).split() if "=" in kv)
            if m.group(1) == "start":
                start, rows, lost, seq = kv, bytearray(), 0, 0
            elif start is not None:
                start.update({"gain_" + k if k in start else k: v for k, v in kv.items()})
            continue
        m = re.search(r"(?:^|say )w (\d+) ([A-Za-z0-9+/=]+)\s*$", ln)
        if not m or start is None:
            continue
        rb = int(start["nb"]) // 2
        n = int(m.group(1))
        try:
            b = base64.b64decode(m.group(2), validate=True)
        except ValueError:
            continue
        if len(b) != 2 * rb or n < seq:
            continue
        if n > seq:                                 # lines lost on the link
            rows += bytes([FLOOR]) * (rb * (n - seq))
            lost += n - seq
        rows += b
        seq = n + 2
    if start is None:
        sys.exit("no 'ft8wf start' line in the log")
    return start, bytes(rows), lost


def decode(start, rows, thr=None):
    """-> [dict(text, f, snr, t, score, iters)] from ft8k_host wf"""
    from sim.k6digi import ft8_wav
    nb, f = int(start["nb"]), int(start.get("f", 1500))
    with tempfile.NamedTemporaryFile(suffix=".wf", delete=False) as fh:
        fh.write(rows)
        name = fh.name
    try:
        cmd = [ft8_wav.host(), "wf", name, str(nb)] + (["thr=%d" % thr] if thr is not None else [])
        out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
    finally:
        os.unlink(name)
    res = []
    for line in out.splitlines():
        p = line.split(None, 5)
        row, b = int(p[0]), int(p[1])
        res.append(dict(t=row * 0.08, f=f + (b - nb // 2) * 6.25, snr=int(p[2]),
                        score=int(p[3]), iters=int(p[4]), text=p[5] if len(p) > 5 else ""))
    return res


def unpack(rows, nb):
    """rows -> list of per-row bin levels (low nibble = even bin)"""
    rb = nb // 2
    out = []
    for i in range(0, len(rows) - rb + 1, rb):
        r = rows[i:i + rb]
        out.append([v for b in r for v in (b & 15, b >> 4)])
    return out
