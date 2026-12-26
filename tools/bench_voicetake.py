#!/usr/bin/env python3
"""bench_voicetake: record a talk test that starts whenever the operator keys up (the runner's step
voice.take; Jeff, 2026-12-25).

  bench_voicetake.py OUT.wav [--seconds MAX] [--idle-s S] [--source ic7100|stdin]
                     [--cw-hz HZ --cw-gain DB --as WHO]

Jeff's rule for tests like these: "start with a 30 second recording ring buffer, with state triggering
on a statistically significant increase in signal level over a rolling five second interval. At state
transition to 'test recording,' a CW ident is sent by the receiving station to confirm start of
recording." On his card the same day he chose to send the ident in his first pause, so that it
doesn't land on his voice.

States:
  ARMED           audio goes through a RING_S ring. Each BLOCK_S block's level (dB FS) is compared
                  with the rolling BASE_S before it: median and spread (MAD). A rise of RISE_S whose
                  mean is over the median by max(MIN_RISE_DB, Z x the spread) starts the take.
  TEST RECORDING  the ring (the start of the over) and everything after it go to OUT.wav. At the
                  first pause (PAUSE_S under the baseline + PAUSE_DB) the Pluto sends AG7EW in CW on
                  --cw-hz (pluto_bench.py cw, which keeps its own band and gain rules), once.
  DONE            after --idle-s with no rise over the baseline once the last over ended, or at
                  --seconds from the start.

OUT.json beside the WAV: the states' times, the baseline at the trigger, the ident's time and
result, and the stretches of signal. The WAV stays on hamlet (somebody's voice may be in it); only
the JSON goes back. Source ic7100: the IC-7100's receive audio (parec, its USB codec), receive only:
nothing is sent to the radio. Source stdin: s16le mono at --rate (tests).
SPDX-License-Identifier: MIT"""
import argparse
import json
import os
import subprocess
import sys
import threading
import time
import wave
from collections import deque

import numpy as np

RATE = 16000
BLOCK_S = 0.05
RING_S = 30.0
BASE_S = 5.0
RISE_S = 0.5
MIN_RISE_DB = 6.0
Z = 5.0
PAUSE_S = 0.6
PAUSE_DB = 3.0
IC7100_DEVICE = "alsa_input.usb-Burr-Brown_from_TI_USB_Audio_CODEC-00.analog-stereo"
HERE = os.path.dirname(os.path.abspath(__file__))


def block_db(x):
    """level of one block, dB FS (int16 samples)"""
    x = x.astype(np.float64) / 32768.0
    return float(10.0 * np.log10(np.mean(x * x) + 1e-12))


class Trigger:
    """the state machine over block levels: feed() each block's dB, read .state and the events"""

    def __init__(self, block_s=BLOCK_S, base_s=BASE_S, rise_s=RISE_S, min_rise_db=MIN_RISE_DB, z=Z,
                 pause_s=PAUSE_S, pause_db=PAUSE_DB, idle_s=60.0):
        self.nb, self.nr = int(round(base_s / block_s)), int(round(rise_s / block_s))
        self.np, self.ni = int(round(pause_s / block_s)), int(round(idle_s / block_s))
        self.min_rise_db, self.z, self.pause_db = min_rise_db, z, pause_db
        self.hist = deque(maxlen=self.nb + self.nr)
        self.state, self.n = "ARMED", 0
        self.base = self.spread = self.thresh = None
        self.at = {}                 # event -> block index
        self.quiet = self.since = 0
        self.stretches, self.open = [], None

    def feed(self, db):
        """-> the events this block brought: "trigger", "pause", "done" """
        ev = []
        self.hist.append(db)
        if self.state == "ARMED":
            if len(self.hist) == self.hist.maxlen:
                h = np.array(self.hist)
                b, r = h[:self.nb], h[self.nb:]
                med = float(np.median(b))
                mad = float(np.median(np.abs(b - med))) * 1.4826
                if float(np.mean(r)) > med + max(self.min_rise_db, self.z * mad):
                    self.state, self.base, self.spread = "TEST RECORDING", med, mad
                    self.thresh = med + max(self.min_rise_db, self.z * mad)
                    self.at["trigger"] = self.n - self.nr + 1
                    self.open = self.at["trigger"]
                    ev.append("trigger")
        elif self.state == "TEST RECORDING":
            loud = db > self.thresh - self.pause_db
            if loud:
                self.quiet, self.since = 0, 0
                if self.open is None:
                    self.open = self.n
            else:
                self.quiet += 1
                self.since += 1
                if self.open is not None and self.quiet >= self.np:
                    self.stretches.append((self.open, self.n - self.quiet))
                    self.open = None
            if "pause" not in self.at and db < self.base + self.pause_db and self.quiet >= self.np:
                self.at["pause"] = self.n
                ev.append("pause")
            if self.since >= self.ni:
                self.state = "DONE"
                self.at["done"] = self.n
                ev.append("done")
        self.n += 1
        return ev


def write_wav(path, rate):
    w = wave.open(path, "wb")
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(rate)
    return w


def send_ident(a, out):
    """the Pluto's CW ident (pluto_bench.py cw keeps its own band, gain and lock rules)"""
    cmd = [sys.executable, os.path.join(HERE, "pluto_bench.py"), "--as", a.who, "cw", "AG7EW",
           "--hz", str(a.cw_hz), "--gain", str(a.cw_gain), "--wpm", "20"]
    t0 = time.time()
    p = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    out.update({"ident_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(t0)), "ident_rc": p.returncode,
                "ident_out": (p.stdout + p.stderr).strip().splitlines()[-3:]})
    print(f"ident sent rc={p.returncode}", flush=True)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("out")
    ap.add_argument("--seconds", type=float, default=1800.0, help="the most, from the start (armed included)")
    ap.add_argument("--idle-s", type=float, default=60.0, help="DONE after this long with no signal")
    ap.add_argument("--source", choices=("ic7100", "stdin"), default="ic7100")
    ap.add_argument("--rate", type=int, default=RATE)
    ap.add_argument("--cw-hz", type=int, default=0, help="the Pluto's ident here at the first pause (0: none)")
    ap.add_argument("--cw-gain", type=float, default=-10.0)
    ap.add_argument("--as", dest="who", default="voicetake")
    a = ap.parse_args(argv)
    blk = int(a.rate * BLOCK_S)
    if a.source == "ic7100":
        p = subprocess.Popen(["parec", f"--device={IC7100_DEVICE}", f"--rate={a.rate}", "--channels=1",
                              "--format=s16le", "--raw"], stdout=subprocess.PIPE)
        src = p.stdout
    else:
        p, src = None, sys.stdin.buffer
    ring = deque(maxlen=int(round(RING_S / BLOCK_S)))
    trig = Trigger(idle_s=a.idle_s)
    out = {"rate": a.rate, "block_s": BLOCK_S, "ring_s": RING_S, "base_s": BASE_S,
           "start_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}
    w, t_start, ident, ring_first = None, time.time(), None, 0
    print("ARMED", flush=True)
    try:
        while trig.state != "DONE" and time.time() - t_start < a.seconds:
            raw = src.read(2 * blk)
            if not raw or len(raw) < 2 * blk:
                break
            x = np.frombuffer(raw, np.int16)
            ev = trig.feed(block_db(x))
            if w is None:
                ring.append(raw)
            else:
                w.writeframes(raw)
            if "trigger" in ev:
                w = write_wav(a.out, a.rate)
                ring_first = trig.n - len(ring)
                for r in ring:
                    w.writeframes(r)
                ring.clear()
                out.update({"trigger_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
                            "baseline_dbfs": round(trig.base, 1), "spread_db": round(trig.spread, 2),
                            "threshold_dbfs": round(trig.thresh, 1)})
                print(f"TEST RECORDING: baseline {trig.base:.1f} dB FS, threshold {trig.thresh:.1f}", flush=True)
            if "pause" in ev and a.cw_hz and ident is None:
                ident = threading.Thread(target=send_ident, args=(a, out), daemon=True)
                ident.start()
            if "done" in ev:
                print("DONE", flush=True)
    except KeyboardInterrupt:                # the runner stops the take (the module ended, a cancel)
        out["stopped"] = "interrupted"
        print("STOPPED", flush=True)
    finally:
        if p:
            p.terminate()
        if w:
            w.close()
        if ident:
            ident.join(timeout=130)
    out["state"] = trig.state
    out["wav_from_block"] = ring_first
    out["seconds"] = round(time.time() - t_start, 1)
    out["stretches_s"] = [(round((s - ring_first) * BLOCK_S, 2), round((e - s + 1) * BLOCK_S, 2))
                          for s, e in trig.stretches]
    for k in ("trigger", "pause", "done"):
        if k in trig.at:
            out[f"{k}_s_in_wav"] = round((trig.at[k] - ring_first) * BLOCK_S, 2)
    json.dump(out, open(os.path.splitext(a.out)[0] + ".json", "w"), indent=1)
    print(json.dumps({k: out[k] for k in out if k != "ident_out"}), flush=True)
    return 0 if "trigger_utc" in out else 2


if __name__ == "__main__":
    sys.exit(main())
