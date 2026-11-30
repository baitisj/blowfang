"""FT8 sensitivity sweep on the K6, receive only (docs/k6-ft8-wspr.md "FT8 sweep").

The Pluto sends standard FT8 frames on 440.850 at a ladder of levels; the K6 runs ft8sweep
(c/k6/mod/ft8sweep.c: ft8wf for 20 minutes), which streams its waterfall; the host decodes it
with the K6's own receiver (tools/k6_ft8.py decode). No grid and no cue: every frame says what it
is, so a decode needs no timing.

  "CQ AG7EW +05"    kind usb (CQ) or fm (DE), round 1, step index 5
  "DE AG7EW R+05"   kind fm, round 2 (the R)

- usb: the Pluto's carrier itself moves through the FT8 tones, 1475-1525 Hz above 440.850 (a
  single-sideband transmitter, which the K6's IF tap hears as it would off air).
- fm: an FM carrier on 440.850 with the FT8 audio at FM_DEV peak deviation: the K6's window
  (1400-1600 Hz above the carrier) holds its first sideband, J1(beta 1.8), 4.7 dB under the
  carrier. The way an FM radio (the K6's own ft8tx) sends FT8.

Levels: BLOCKS (the Pluto's own attenuator, one transmission each, ID first and last) times
DIGITAL (in the samples), 15 steps of 4 dB from the base gain down 56 dB. Before the blocks, a
check transmission of three steady tones finds where the Pluto's carrier lands in the K6's
window (offset_from_rows); the frames move by minus that, so they sit in the window's middle.

  python3 -m modem.ft8sweep report LOG... [--plan PLAN.json] [--json OUT.json]
  python3 -m modem.ft8sweep texts           the frames' texts, as sent and as the decoder reads

MIT licence."""
import argparse
import json
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)

CALL = "AG7EW"
KINDS = ("usb", "fm")
TOKEN = {"usb": "CQ", "fm": "DE"}
BLOCKS = (0, -20, -40)             # dB: the Pluto's attenuator, relative to the base gain
DIGITAL = (0, -4, -8, -12, -16)    # dB: in the samples, inside a block
ROUNDS = 2
BASE_GAIN = -48.0                  # the Pluto at -48 dB: about -67 dBm at the K6
PLUTO_TO_K6_DB = -18.7             # K6 dBm = Pluto gain + this (fsk24 sweep: -60 read -79,
                                   # -70 read -88; chirp1lin3: -40 read -59)
SLOT_S = 15.0
LEAD_S = 0.5                       # the frame starts this far into its slot (as WSJT-X)
F0 = 1475.0                        # the lowest tone, Hz over the carrier: 1475-1525 Hz, the
                                   # middle of ft8wf's 1400-1600 Hz window
FM_DEV = 2700.0                    # peak deviation of the fm frames: beta 1.8 at 1500 Hz
CAL_TONES = (1500.0, 1340.0, 1660.0)   # Hz over the carrier: each covers +-100 Hz of offset
CAL_TONE_S = 8.0
CAL_EDGE_S = 1.0                   # skipped at each end of a tone when reading it back
SILENT_SLOTS = 1                   # a silent slot at each block's end: false decodes show there
TEXT_RE = re.compile(r"^(CQ|DE) " + CALL + r" (R?)\+(\d\d)$")


def steps():
    """-> [(index, block dB, digital dB)], strongest first"""
    out = []
    for b in BLOCKS:
        for d in DIGITAL:
            out.append((len(out), b, d))
    return out


def text(kind, rnd, idx):
    return "%s %s %s+%02d" % (TOKEN[kind], CALL, "R" if rnd == 2 else "", idx)


def label(t):
    """a decoded text -> (kind, round, index), or None for anything else"""
    m = TEXT_RE.match(t.strip())
    if not m:
        return None
    return ("usb" if m.group(1) == "CQ" else "fm", 2 if m.group(2) else 1, int(m.group(3)))


def plan(base_gain=BASE_GAIN, rounds=ROUNDS):
    """-> [block dict(gain, frames=[dict(kind, round, index, step, digital, text) or None for a
    silent slot])], in the order they go out"""
    out, rounds = [], rounds or ROUNDS
    for b in BLOCKS:
        frames = []
        for rnd in range(1, rounds + 1):
            for idx, bb, d in steps():
                if bb != b:
                    continue
                for kind in KINDS:
                    frames.append(dict(kind=kind, round=rnd, index=idx, step=b + d, digital=d,
                                       text=text(kind, rnd, idx)))
        frames += [None] * SILENT_SLOTS
        out.append(dict(gain=base_gain + b, frames=frames))
    return out


def frame_track(kind, txt, fs, offset_hz=0.0):
    """one 15 s slot: (frequency over the carrier in Hz, amplitude 0..1) at fs"""
    from sim.k6digi import ft8ref
    _, tones = ft8ref.encode(txt)
    ph, env = ft8ref.gfsk_phase(tones, fs, F0)
    n = int(round(SLOT_S * fs))
    s = int(round(LEAD_S * fs))
    f = np.full(n, offset_hz)
    a = np.zeros(n)
    if kind == "usb":
        inst = np.diff(ph, append=ph[-1] + (ph[-1] - ph[-2])) * fs / (2 * np.pi)
        f[s:s + len(ph)] = inst + offset_hz
        a[s:s + len(ph)] = env
    else:
        f[s:s + len(ph)] = offset_hz + FM_DEV * env * np.cos(ph)
        a[s:s + len(ph)] = 1.0
    return f, a


def block_track(block, fs, offset_hz=0.0):
    """a block's slots back to back: (frequency Hz, amplitude) at fs"""
    fs_, as_ = [], []
    n = int(round(SLOT_S * fs))
    for fr in block["frames"]:
        if fr is None:
            fs_.append(np.full(n, offset_hz))
            as_.append(np.zeros(n))
            continue
        f, a = frame_track(fr["kind"], fr["text"], fs, offset_hz)
        fs_.append(f)
        as_.append(a * 10 ** (fr["digital"] / 20.0))
    return np.concatenate(fs_), np.concatenate(as_)


def cal_track(fs):
    """the check: each CAL_TONES tone for CAL_TONE_S, full level"""
    n = int(round(CAL_TONE_S * fs))
    return (np.concatenate([np.full(n, f) for f in CAL_TONES]), np.ones(n * len(CAL_TONES)))


def offset_from_rows(rows, nb, f_centre, start_row, row_s=0.08):
    """where the check's tones landed: rows (bytes, nb/2 a row, as tools/k6_ft8.parse gives),
    start_row the row at which the first tone began -> (offset Hz or None, [per tone: dict]).
    A tone counts when its bin stands 4 steps (6 dB) over the row's median for its middle, and
    not in an edge bin; the one standing highest wins."""
    from modem import ft8log
    lv = np.array(ft8log.unpack(rows, nb), float) if rows else np.zeros((0, nb))
    per = []
    best = None
    for k, ft in enumerate(CAL_TONES):
        a = start_row + int(round((k * CAL_TONE_S + CAL_EDGE_S) / row_s))
        b = start_row + int(round(((k + 1) * CAL_TONE_S - CAL_EDGE_S) / row_s))
        blk = lv[max(0, a):max(0, min(b, len(lv)))]
        if len(blk) < 10:
            per.append(dict(tone=ft, rows=len(blk)))
            continue
        m = blk.mean(axis=0)
        j = int(np.argmax(m))
        con = float(m[j] - np.median(m))
        # the peak's centre between neighbours (log steps, roughly parabolic)
        frac = 0.0
        if 0 < j < nb - 1:
            den = m[j - 1] - 2 * m[j] + m[j + 1]
            if den < 0:
                frac = float(np.clip(0.5 * (m[j - 1] - m[j + 1]) / den, -0.5, 0.5))
        heard = f_centre + (j + frac - nb // 2) * 6.25
        d = dict(tone=ft, rows=len(blk), bin=j, heard=round(heard, 1), contrast=round(con, 1),
                 offset=round(heard - ft, 1))
        per.append(d)
        # a peak in an edge bin may be a tone past the edge: it can't place one
        if con >= 4 and 0 < j < nb - 1 and (best is None or con > best["contrast"]):
            best = d
    return (best["offset"] if best else None), per


# ---- reading a run ----
def st_lines(lines):
    """the status lines -> [dict(t, rssi, flo, lost, ...)] (t: the module's seconds)"""
    out = []
    for ln in lines:
        m = re.search(r"ft8wf st (.*)$", ln)
        if not m:
            continue
        kv = dict(x.split("=", 1) for x in m.group(1).split() if "=" in x)
        try:
            out.append({k: int(v) for k, v in kv.items()})
        except ValueError:
            continue
    return out


def report(logs, plan_doc=None, thr=None):
    """-> dict(rows=[per step], other=[decodes that aren't ours], cal, ...)"""
    from modem import ft8log
    text_all = []
    for p in sorted(logs):                  # PREFIX-00.txt, -01 ...: in order
        with open(p, errors="replace") as f:
            text_all += f.read().splitlines()
    start, rows, lost = ft8log.parse_lines(text_all)
    decs = ft8log.decode(start, rows, thr)
    sts = st_lines(text_all)
    base = (plan_doc or {}).get("base_gain", BASE_GAIN)
    sent = {}
    for blk in (plan_doc or {}).get("blocks") or plan(base):
        for fr in blk["frames"]:
            if fr:
                sent[(fr["kind"], fr["round"], fr["index"])] = dict(fr, gain=blk["gain"])
    got, other = {}, []
    for d in decs:
        lab = label(d["text"])
        if lab is None or lab not in sent:
            other.append(d)
            continue
        got.setdefault(lab, []).append(d)
    # the module's clock against the plan's: frame k of a block starts at the block's start
    # + k slots; a decode's t is its frame's start in the module's seconds
    t_of = {}
    for blk in (plan_doc or {}).get("blocks") or []:
        if blk.get("t0") is None:
            continue
        for k, fr in enumerate(blk["frames"]):
            if fr:
                t_of[(fr["kind"], fr["round"], fr["index"])] = blk["t0"] + k * SLOT_S + LEAD_S
    shift = [t_of[lab] - ds[0]["t"] for lab, ds in got.items() if lab in t_of]
    shift = float(np.median(shift)) if shift else None
    rows_out = []
    for idx, b, d in steps():
        r = dict(index=idx, step=b + d, gain=base + b, digital=d,
                 dbm=round(base + b + d + PLUTO_TO_K6_DB, 1))
        for kind in KINDS:
            n_sent = sum(1 for (k, rn, i) in sent if k == kind and i == idx)
            hits = [got[(kind, rn, idx)][0] for rn in (1, 2) if (kind, rn, idx) in got]
            r[kind] = "%d/%d" % (len(hits), n_sent)
            r[kind + "_snr"] = [h["snr"] for h in hits]
            rs = []
            if shift is not None:
                for rn in (1, 2):
                    t0 = t_of.get((kind, rn, idx))
                    if t0 is None:
                        continue
                    a, z = t0 - shift + 1.0, t0 - shift + 12.0
                    rs += [s["rssi"] for s in sts if "rssi" in s and a <= s.get("t", -1) <= z]
            r[kind + "_rssi"] = rs
        rows_out.append(r)
    edge = {}
    for kind in KINDS:
        hit = [tuple(int(x) for x in r[kind].split("/")) + (r["dbm"],) for r in rows_out]
        edge[kind] = dict(last_any=min((db for h, n, db in hit if h), default=None),
                          last_all=min((db for h, n, db in hit if n and h == n), default=None))
    return dict(start=start, rows_lost=lost, n_rows=len(rows) // (int(start["nb"]) // 2),
                decodes=len(decs), steps=rows_out, other=other, edge=edge, clock_shift=shift,
                cal=(plan_doc or {}).get("cal"), base_gain=base)


def table(rep):
    out = ["ft8 sweep: %d rows (%.0f s), %d lost on the link, %d decodes; base gain %g dB" % (
        rep["n_rows"], rep["n_rows"] * 0.08, rep["rows_lost"], rep["decodes"], rep["base_gain"])]
    cal = rep.get("cal") or {}
    if cal:
        out.append("check tones: offset %s Hz (%s)" % (cal.get("offset"), "; ".join(
            "%g: %s" % (p["tone"], "bin %s contrast %s" % (p.get("bin"), p.get("contrast")))
            for p in cal.get("tones", []))))
    out.append("step dB  Pluto  ~K6 dBm   usb  snr        rssi        fm   snr        rssi")
    for r in rep["steps"]:
        def cell(k):
            rs = r[k + "_rssi"]
            return "%4s  %-9s  %-10s" % (r[k], ",".join(map(str, r[k + "_snr"])) or "-",
                                         ("%d..%d" % (min(rs), max(rs))) if rs else "-")
        out.append("%6d  %5g  %7.1f  %s  %s" % (r["step"], r["gain"] + r["digital"], r["dbm"],
                                                cell("usb"), cell("fm")))
    for k, e in rep["edge"].items():
        out.append("%s: weakest with any decode %s dBm, weakest with all %s dBm (Pluto scale)" % (
            k, e["last_any"], e["last_all"]))
    for d in rep["other"]:
        out.append("other decode t=%.1f f=%.1f s=%d %r" % (d["t"], d["f"], d["snr"], d["text"]))
    return "\n".join(out)


def split(lines, max_bytes=300_000):
    """the K6's ft8wf lines (and the logger's time stamps) in parts under max_bytes each"""
    keep = [ln for ln in lines if "ft8wf" in ln or re.search(r"(?:^|say )w \d+ ", ln)]
    parts, cur, size = [], [], 0
    for ln in keep:
        if cur and size + len(ln) + 1 > max_bytes:
            parts.append("\n".join(cur) + "\n")
            cur, size = [], 0
        cur.append(ln)
        size += len(ln) + 1
    if cur:
        parts.append("\n".join(cur) + "\n")
    return parts


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("report", help="decode a run's log (or its parts) and tabulate it")
    r.add_argument("logs", nargs="+")
    r.add_argument("--plan", help="the plan the Pluto wrote (PREFIX.plan.json): times and the check")
    r.add_argument("--thr", type=int, default=None)
    r.add_argument("--json", help="write the report here")
    sub.add_parser("texts", help="the frames' texts")
    a = ap.parse_args(argv)
    if a.cmd == "texts":
        from sim.k6digi import ft8ref
        for blk in plan():
            for fr in blk["frames"]:
                if fr:
                    b, _ = ft8ref.encode(fr["text"])
                    print("%-4s r%d %2d  %-16s -> %s" % (fr["kind"], fr["round"], fr["index"],
                                                         fr["text"], ft8ref.unpack_text(b)))
        return
    doc = json.load(open(a.plan)) if a.plan else None
    rep = report(a.logs, doc, a.thr)
    print(table(rep))
    if a.json:
        with open(a.json, "w") as f:
            json.dump(rep, f, indent=1)


if __name__ == "__main__":
    main()
