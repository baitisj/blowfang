"""chirp1: a LoRa-style chirp (CSS) modem inside the voice channel, and the K6's first test of it
(docs/k6-chirp.md). Our own code from the public description of chirp spread spectrum: no LoRa
code is used, and nothing here talks to a LoRa radio.

A symbol is a linear audio sweep of BW Hz from F0 Hz, cyclically shifted: symbol s starts s/N of
the way up and wraps to F0. N = 2^SF symbols, each T = N / BW long (SF7 at 2.4 kHz: 128 symbols
of 53.3 ms, 7 bits each). The receiver multiplies by the conjugate of the unshifted sweep (the
"dechirp"): symbol s becomes a tone at s / T (before the wrap) and (s - N) / T (after it), and an
FFT over one symbol finds it.

The packet: PRE_UP unshifted upchirps (timing and offset), the two SYNC symbols, DOWN downchirps,
then DATA known symbols (a seeded sequence, so the reader can count symbol errors).

The test (chirp1): the Pluto sends packets on a grid of SLOT_S slots, at a ladder of levels
(STEPS dB below its base gain, and one step with the Pluto silent), and the K6's RAM module
c/k6/mod/chirpcap.c records the start of each slot from PA11 (the beep pin read as a converter
on the chip's audio output) and dumps it on its serial line. kinds:
  fm   an FM audio chirp (the tone at FM_DEV Hz), for the K6's FM receiver (AF select 1)
  fmo  the same at LIN_DEV Hz, LIN_OFF Hz above the K6's frequency, for its linear baseband (AF select 4 with
       the TX DSP on): the FM's two first sidebands land at fa + LIN_OFF and fa - LIN_OFF
  rf   a true RF chirp (the carrier itself sweeps F0..F0+BW above the K6's frequency: only a
       flat, DC-coupled transmitter such as the Pluto can send it), for the linear baseband

  python3 -m modem.chirp wav OUT.wav [--kind fm] [--seed 0]     one packet's track as audio
  python3 -m modem.chirp report K6LOG... [--json OUT]            decode a run's captures
  python3 -m modem.chirp split K6LOG OUT [--per 12]              its lines in parts (OUT-00.txt ...)
SPDX-License-Identifier: MIT
"""
import argparse
import json
import re
import sys

import numpy as np

BW = 2400.0
F0 = 300.0
SF = 7
N = 1 << SF
T = N / BW
PRE_UP = 8
SYNC = (24, 104)
DOWN = 2
DATA = 10
FM_DEV = 2500.0
LIN_OFF = 150.0
LIN_DEV = 1200.0             # fmo: less deviation, less of the sweep's low end in the higher sidebands

# the test's grid (the module's #defines must agree: tests/test_k6_chirpcap.py checks them)
SLOT_S = 6.0                 # a slot: capture, then the K6 dumps it
PKT_AT = 0.45                # the packet's start in its slot (the capture starts with the slot)
LEAD_S = 2.0                 # the cue (the Pluto's opening ID) ends; slot 0 starts this much later
CUE_LEVEL = 2.0              # the opening and closing IDs: 6 dB over the base level, for the K6's cue
STEPS = tuple(range(0, -44, -4))   # dB below the base gain; None (below) = the Pluto silent
BASE_GAIN = -70.0            # about -88 dBm at the K6 (fsk24: gain -60 -> -79, -70 -> -88 dBm); -80 in
                             # chirp1fm put the cue under the K6's RSSI floor (-101 to -111 dBm)
ROUNDS = 4
RAMP_S = 0.003               # the packet's level ramps up and down this long (no splatter)


def xorshift(seed):
    s = (0x9E3779B9 ^ (seed * 0x85EBCA6B)) & 0xFFFFFFFF or 1
    while True:
        s ^= (s << 13) & 0xFFFFFFFF
        s ^= s >> 17
        s ^= (s << 5) & 0xFFFFFFFF
        yield s


def data_symbols(seed, n=DATA):
    g = xorshift(seed)
    return [next(g) >> 8 & (N - 1) for _ in range(n)]


def symbols(seed):
    """the packet: [(direction, shift)]"""
    return ([("up", 0)] * PRE_UP + [("up", s) for s in SYNC] + [("down", 0)] * DOWN
            + [("up", s) for s in data_symbols(seed)])


def sweep(direction, s, fs, n=None):
    """the instantaneous audio frequency of one symbol, n samples at fs (n None: round(T * fs))"""
    n = int(round(T * fs)) if n is None else n
    u = np.arange(n) / fs / T
    if direction == "up":
        return F0 + BW * np.mod(u + s / N, 1.0)
    return F0 + BW * (1.0 - u)


def freq(seed, fs):
    """the packet's audio frequency, sample by sample (symbol starts rounded to the sample)"""
    syms = symbols(seed)
    edges = np.round(np.arange(len(syms) + 1) * T * fs).astype(int)
    return np.concatenate([sweep(d, s, fs, edges[i + 1] - edges[i]) for i, (d, s) in enumerate(syms)])


def phase(f, fs):
    return 2 * np.pi * np.cumsum(f) / fs


def packet(kind, seed, fs=48000):
    """-> the transmitter's frequency track in Hz (as tools/pluto_bench.py streams it)"""
    f = freq(seed, fs)
    if kind == "fm":
        return FM_DEV * np.cos(phase(f, fs))
    if kind == "fmo":
        return LIN_OFF + LIN_DEV * np.cos(phase(f, fs))
    if kind == "rf":
        return f.copy()
    raise ValueError(kind)


def audio(seed, fs):
    """the packet as audio (what an FM receiver gives back from kind fm), full scale 1"""
    return np.cos(phase(freq(seed, fs), fs))


def plan(lin=False, rounds=None):
    """-> [(slot, step dB or None, kind)]: every step in turn (and the silent one), round after
    round, so slow changes spread over all the steps"""
    kinds = ("fmo", "rf") if lin else ("fm",)
    rounds = rounds or (ROUNDS // len(kinds))
    each = [(st, k) for k in kinds for st in STEPS + (None,)]
    out = []
    for _ in range(rounds):
        for st, k in each:
            out.append((len(out), st, k))
    return out


def slots_track(lin=False, fs=48000, rounds=None):
    """-> track (Hz), level (linear against the base gain), segs [(t0 s, slot, step, kind)] with
    t = 0 at slot 0's start. Nothing is sent outside the packets (level 0: the Pluto silent)"""
    pl = plan(lin, rounds)
    n_slot = int(round(SLOT_S * fs))
    track = np.zeros(n_slot * len(pl))
    level = np.zeros(len(track))
    ramp = int(RAMP_S * fs)
    segs = []
    for k, st, kind in pl:
        a = k * n_slot + int(round(PKT_AT * fs))
        segs.append((a / fs, k, st, kind))
        if st is None:
            continue
        x = packet(kind, k, fs)
        track[a:a + len(x)] = x
        env = np.ones(len(x))
        env[:ramp] = np.linspace(0, 1, ramp)
        env[-ramp:] = np.linspace(1, 0, ramp)
        level[a:a + len(x)] = 10 ** (st / 20) * env
    return track, level, segs


# ---- the K6's lines ----
IMA_STEPS = (7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80,
             88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
             598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749,
             3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487,
             12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767)


def ima_decode(data):
    """4-bit IMA ADPCM, a byte's low four bits first (the module's coder) -> samples"""
    out, pred, index = [], 0, 0
    for b in data:
        for c in (b & 15, b >> 4):
            step = IMA_STEPS[index]
            q = (step >> 3) + (step if c & 4 else 0) + (step >> 1 if c & 2 else 0) + (step >> 2 if c & 1 else 0)
            pred = max(-32768, min(32767, pred - q if c & 8 else pred + q))
            index = max(0, min(88, index + (2 * (c & 3) + 2 if c & 4 else -1)))
            out.append(pred)
    return out


def say_lines(text):
    out = []
    for ln in text.splitlines():
        m = re.search(r"K6 MOD say (.*)$", ln)
        out.append(m.group(1).rstrip() if m else ln.strip())
    return out


def signed(v, bits=8):
    return v - (1 << bits) if v >= 1 << (bits - 1) else v


def captures(lines):
    """chirpcap's lines -> ({start keys}, [capture dict]): each capture's samples (the converter's
    counts, its scaling undone), slot, rate, RSSI before (rs) and mid-capture (rm), lines lost"""
    head, caps, cur, data = {}, [], None, bytearray()

    def close():
        if cur is not None:
            x = np.array(ima_decode(bytes(data)), float) / (1 << cur["g"])
            cur["x"] = x[: cur["n"]] if len(x) >= cur["n"] else np.concatenate([x, np.zeros(cur["n"] - len(x))])
            cur["fs"] = cur["n"] / (cur["t"] * 1e-4) if cur["t"] else None
            caps.append(cur)

    for ln in lines:
        m = re.fullmatch(r"chirp start (.*)", ln)
        if m:
            head = {k: v for k, v in (kv.split("=") for kv in m.group(1).split())}
            continue
        m = re.fullmatch(r"chirp s ([0-9a-f]{2}) (.*)", ln)
        if m:
            close()
            kv = {k: int(v, 16) for k, v in (p.split("=") for p in m.group(2).split())}
            cur = {"slot": int(m.group(1), 16), "g": kv["g"], "n": kv["n"], "t": kv["t"], "over": kv["over"],
                   "rs": -kv["rs"], "rm": -kv["rm"], "late": kv.get("at", 0), "short": 0}
            data = bytearray()
            continue
        m = re.fullmatch(r"c ([0-9a-f]{2}) ([0-9a-f]{4}) ((?:[0-9a-f]{2})+)", ln)
        if m and cur is not None and int(m.group(1), 16) == cur["slot"]:
            at = int(m.group(2), 16)
            if at > len(data):
                cur["short"] += 1
                data += bytes(at - len(data))
            data[at:] = bytes.fromhex(m.group(3))
    close()
    return head, caps


def split(lines, per=12):
    """a K6 log's lines -> texts of `per` slots each holding chirpcap's lines as logged (time
    stamps kept), the run's head lines in the first: a run's log is about 1.7 MB, over the bench
    inbox's 512 KB a returned file"""
    out = [[]]
    for raw in lines:
        ln = say_lines(raw)[0] if raw.strip() else ""
        if not (ln.startswith("chirp ") or re.fullmatch(r"c [0-9a-f]{2} [0-9a-f]{4} [0-9a-f]+", ln)):
            continue
        raw = raw.rstrip("\n")            # the logger's time stamp stays: the run's timing
        m = re.match(r"(?:chirp s|c) ([0-9a-f]{2}) ", ln)
        if m:
            k = int(m.group(1), 16) // per
            while len(out) <= k:
                out.append([])
            out[k].append(raw)
        else:
            out[0 if not out[-1] or ln.startswith(("chirp start", "chirp ready", "chirp cue", "chirp no"))
                else -1].append(raw)
    return ["\n".join(o) + "\n" for o in out if o]


# ---- the receiver (offline) ----
def analytic(x):
    from scipy.signal import hilbert
    x = np.asarray(x, float)
    return hilbert(x - np.mean(x))


def template(fs, n_sym=PRE_UP + len(SYNC) + DOWN):  # (a coherent head: tests)
    """the packet's known head (preamble, sync, downchirps) as an analytic signal"""
    syms = symbols(0)[:n_sym]
    edges = np.round(np.arange(len(syms) + 1) * T * fs).astype(int)
    f = np.concatenate([sweep(d, s, fs, edges[i + 1] - edges[i]) for i, (d, s) in enumerate(syms)])
    return np.exp(1j * phase(f, fs))


def find_start(xa, fs):
    """the packet's start (samples) by matching its known head symbol by symbol, the matches'
    powers added (not one long coherent match: a few Hz of carrier offset on the linear path turn
    the phase over within the head) -> (start, peak over median)"""
    from scipy.signal import fftconvolve
    m = int(round(T * fs))
    head = symbols(0)[:PRE_UP + len(SYNC) + DOWN]
    power = {}
    for d, s in set(head):
        h = np.exp(1j * phase(sweep(d, s, fs, m), fs))
        power[(d, s)] = np.abs(fftconvolve(xa, np.conj(h[::-1]), mode="valid")) ** 2
    span = int(round((len(head) - 1) * T * fs))
    n = len(next(iter(power.values()))) - span
    if n <= 0:
        return 0, 0.0
    c = np.zeros(n)
    for i, key in enumerate(head):
        a = int(round(i * T * fs))
        c += power[key][a:a + n]
    k = int(np.argmax(c))
    return k, float(c[k] / (np.median(c) + 1e-12))


def symbol_energy(xa, fs, start, i):
    """symbol i of a packet starting at sample start: dechirped, -> E[0..N-1] (both of the tone's
    places, before and after the wrap, added)"""
    a = int(round(start + i * T * fs))
    m = int(round(T * fs))
    seg = xa[a:a + m]
    if len(seg) < m:
        seg = np.concatenate([seg, np.zeros(m - len(seg), complex)])
    ref = np.exp(-1j * phase(sweep("up", 0, fs, m), fs))
    X = np.abs(np.fft.fft(seg * ref)) ** 2
    k = np.arange(N)
    return X[k % m] + X[(k - N) % m]


def peaks(e, two):
    """the preamble's offset(s): its strongest bin, and with two the strongest 4 or more away
    (kind fmo's second sideband)"""
    p1 = int(np.argmax(e))
    if not two:
        return [p1]
    d = (np.arange(N) - p1) % N
    e2 = np.where((d < 4) | (d > N - 4), -1, e)
    return [p1, int(np.argmax(e2))]


def decode(x, fs, kind="fm", start=None):
    """one capture -> {start, score, offsets, sync, got [DATA], (with start given: that start)}"""
    xa = analytic(x)
    score = None
    if start is None:
        start, score = find_start(xa, fs)
    e_pre = sum(symbol_energy(xa, fs, start, i) for i in range(PRE_UP))
    offs = peaks(e_pre, kind == "fmo")

    def sym(i):
        e = symbol_energy(xa, fs, start, i)
        m = sum(np.roll(e, -o) for o in offs)            # m[s] = sum of e[s + o]
        return int(np.argmax(m))
    sync = [sym(PRE_UP + j) for j in range(len(SYNC))]
    first = PRE_UP + len(SYNC) + DOWN
    return {"start": int(start), "score": score, "offsets": offs, "sync": sync,
            "sync_ok": sync == list(SYNC), "got": [sym(first + j) for j in range(DATA)]}


def errors(got, slot):
    return sum(a != b for a, b in zip(got, data_symbols(slot)))


def report(caps, lin=False, rounds=None):
    """-> rows per (step, kind): packets, symbol error rate with the packet found blind and with
    the run's own timing (the median start of the strong slots), RSSI mid-packet"""
    pl = {k: (st, kind) for k, st, kind in plan(lin, rounds)}
    res = []
    for c in caps:
        if c["slot"] not in pl or not c["fs"]:
            continue
        st, kind = pl[c["slot"]]
        d = decode(c["x"], c["fs"], kind if kind != "rf" else "rf")
        res.append({"slot": c["slot"], "step": st, "kind": kind, "fs": c["fs"], "rm": c["rm"], "rs": c["rs"],
                    "over": c["over"], "short": c["short"], "blind": d})
    # the run's timing: a packet starts at the same place in every capture (both ends keep the
    # grid from one cue), so the strong slots' median start serves the weak ones
    strong = [r["blind"]["start"] / r["fs"] for r in res if r["step"] is not None and r["step"] >= -12
              and r["blind"]["sync_ok"]]
    t_pkt = float(np.median(strong)) if strong else PKT_AT
    for r in res:
        c = next(c for c in caps if c["slot"] == r["slot"])
        r["genie"] = decode(c["x"], c["fs"], r["kind"], start=int(round(t_pkt * r["fs"])))
    rows = {}
    for r in res:
        key = (r["kind"], r["step"])
        row = rows.setdefault(key, {"kind": r["kind"], "step": r["step"], "packets": 0, "syms": 0, "err_blind": 0,
                                    "err_genie": 0, "sync_blind": 0, "rm": [], "over": 0, "short": 0})
        row["packets"] += 1
        row["syms"] += DATA
        row["err_blind"] += errors(r["blind"]["got"], r["slot"])
        row["err_genie"] += errors(r["genie"]["got"], r["slot"])
        row["sync_blind"] += r["blind"]["sync_ok"]
        row["rm"].append(r["rm"])
        row["over"] += r["over"]
        row["short"] += r["short"]
    out = []
    for key in sorted(rows, key=lambda k: (k[0], -999 if k[1] is None else -k[1])):
        row = rows[key]
        row["ser_blind"] = row["err_blind"] / row["syms"]
        row["ser_genie"] = row["err_genie"] / row["syms"]
        row["rm"] = float(np.median(row["rm"]))
        out.append(row)
    return {"t_pkt": t_pkt, "rows": out, "slots": [{k: v for k, v in r.items()} for r in res]}


def table(rep):
    head = ["kind | step dB | packets | SER blind | SER run timing | sync found | RSSI mid (dBm) | clipped | lines lost",
            "--- | --- | --- | --- | --- | --- | --- | --- | ---"]
    for r in rep["rows"]:
        st = "silent" if r["step"] is None else f"{r['step']}"
        head.append(f"{r['kind']} | {st} | {r['packets']} | {r['ser_blind']:.0%} | {r['ser_genie']:.0%} | "
                    f"{r['sync_blind']}/{r['packets']} | {r['rm']:.0f} | {r['over']} | {r['short']}")
    return "\n".join(head)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawTextHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("wav")
    w.add_argument("out")
    w.add_argument("--kind", default="fm", choices=("fm",))
    w.add_argument("--seed", type=int, default=0)
    w.add_argument("--fs", type=int, default=8000)
    r = sub.add_parser("report")
    r.add_argument("log", nargs="+", help="the K6 log, or the parts split wrote (in any order)")
    r.add_argument("--json")
    s = sub.add_parser("split", help="the log's chirpcap lines in parts of --per slots: OUT-00.txt, ...")
    s.add_argument("log")
    s.add_argument("out")
    s.add_argument("--per", type=int, default=12)
    a = ap.parse_args(argv)
    if a.cmd == "wav":
        import soundfile as sf
        sf.write(a.out, 0.5 * audio(a.seed, a.fs), a.fs, subtype="PCM_16")
        return 0
    if a.cmd == "split":
        with open(a.log, errors="replace") as f:
            parts = split(f.read().splitlines(), a.per)
        for i, t in enumerate(parts):
            with open(f"{a.out}-{i:02d}.txt", "w") as f:
                f.write(t)
        print(f"{len(parts)} parts: {a.out}-00.txt ...")
        return 0
    text = ""
    for p in a.log:
        with open(p, errors="replace") as f:
            text += f.read() + "\n"
    head, caps = captures(say_lines(text))
    caps.sort(key=lambda c: c["slot"])
    lin = head.get("sel") == "4"
    rep = report(caps, lin=lin)
    print(f"chirpcap: {len(caps)} captures, AF select {head.get('sel')}, packet at {rep['t_pkt']:.3f} s in its slot")
    print(table(rep))
    if a.json:
        def clean(o):
            if isinstance(o, dict):
                return {k: clean(v) for k, v in o.items()}
            if isinstance(o, (list, tuple)):
                return [clean(v) for v in o]
            if isinstance(o, (np.integer,)):
                return int(o)
            if isinstance(o, (np.floating,)):
                return float(o)
            return o
        with open(a.json, "w") as f:
            json.dump(clean(rep), f, indent=1)
    return 0


if __name__ == "__main__":
    sys.exit(main())
