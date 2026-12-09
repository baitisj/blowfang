#!/usr/bin/env python3
"""bench_battery: the bench radios' battery voltage, read from what each radio already prints on
its cable (Jeff, 2026-11-30: read every active radio every 10 minutes, log it per radio, warn early
on a falling trend, never flash on a low battery). The bench runner calls check() every 10 minutes
while it is idle and right before and after each job; a flash step is refused on a LOW reading.

  bench_battery.py read RADIO [--port DEV] [--seconds S]   one reading now, printed (read only)
  bench_battery.py show                                    the last reading of each radio, and the
                                                           trend over the last hour

Where each reading comes from (a port is only opened when no other process has it open, and only
read; the radios print these lines on their own, except the UV-380, which is asked):

  k6      "K6 CFG ... batt=MV"   the pager's report, every 10 s while VOICE MSG idles, and
          "K6 BATT mv=MV bars=B" EXPLORE's own line, every 10 s, from the image after 2026-12-02 (an
                                 older image says nothing about its battery in EXPLORE: UNKNOWN,
                                 "in EXPLORE")
  uv21    "bat_adc=N bars=B"     its next image's "alive" lines (every 10 s in SURF and while
                                 sotto is armed): the ADC counts and the radio's own bars, as no
                                 volts calibration exists yet, so its state comes from the bars
                                 (0 LOW, 1 WARN). Beside them an estimate in volts (est_mv): the
                                 counts through the firmware's default calibration point (2537
                                 counts = 7.60 V, the old Rust port's flash_map.rs default), not measured on this
                                 radio; state/battery-limits.json "uv21": {"cal_raw": N} sets the
                                 radio's own. Before that image, any line at all only shows the
                                 radio is up (SILENT if none)
  rt950   "bat X.X V"            its SURF image, every 10 s, on the Radtel cable (found by its USB
                                 ids as the rt950 steps find it, or $RT950_CABLE)
  uv380   "tune ... batt=MV"     its probe image's answer to "tune" (a query that changes nothing),
                                 written once on its USB serial: OpenRTX's own low-passed battery
                                 reading. An image from before 2026-11-30 answers without batt=
                                 (UNKNOWN). A job's uv380.cmd steps put the same line in its logs
  uv5rmini "BFSY n rf=... bat=N" its BLOWFANG system image's report, asked with "BFID" at 9600 baud
                                 (image 7 on): the board's battery divider through the chip's
                                 10-bit converter. Volts on the stock firmware's own scale: its
                                 voltage screen shows (N >> 2) x 0.0435 V, so N x 87 / 8 mV (a
                                 two-cell pack; a fact about the stock firmware, not yet checked
                                 with a meter on our radio). Its state goes by N >> 2, the number
                                 the stock firmware compares with six marks in the radio's
                                 calibration (140 145 155 165 183 205 on ours, 6.09 to 8.92 V):
                                 LOW under 150 (6.53 V), WARN under 160 (6.96 V) (our own levels,
                                 between its second and fourth mark; state/battery-limits.json
                                 "uv5rmini": {"low_n8": N, "warn_n8": N} sets others). Under
                                 6.31 V the image itself keys with the amplifier off only. An older
                                 image answers without bat= (UNKNOWN); the update core and the
                                 stock firmware say nothing to "BFID" (UNKNOWN, no line)

States: OK, CHARGER (above the charger level: on charge or just off it, so it says little about the
battery), WARN (below the warn level, or falling fast enough to reach the low level within
TREND_LEAD_MIN), LOW (below the low level: no flash; an RT-950 flash also needs a fresh reading),
UNKNOWN (no reading: never taken as OK), SILENT (UV-21: no line at all, the radio may be off or
browned out), MISSING (a radio on its own USB serial, the UV-380, that answered before and is no
longer on USB: off, flat or unplugged; "seen" in battery.json says when it last was). The four radios that read volts run on 7.4 V two-cell packs, so one set of levels for them, overridden
per radio in state/battery-limits.json.

Files ($BLOWFANG_WORK/state): battery/RADIO.csv (utc, mV or empty, state, why, ADC counts, bars),
battery.json (the last reading of each radio, which the inbox's status.json carries). A reading is
a dict: {"mv": N} (K6, RT-950, UV-380), {"adc": N, "bars": B, "est_mv": N} (UV-21) or
{"adc": N, "n8": N >> 2, "mv": N * 87 // 8} (UV-5R Mini).
SPDX-License-Identifier: MIT"""
import argparse
import csv
import json
import os
import re
import sys
import time
from datetime import datetime, timezone

RADIOS = ("k6", "uv21", "rt950", "uv380", "uv5rmini")
BAUD = 115200
BAUDS = {"uv5rmini": 9600}    # the Mini's system image speaks 9600 on its K-plug
READ_S = 25.0                 # the K6 CFG, UV-21 alive and RT-950 bat lines each come every 10 s
EVERY_S = 600                 # Jeff: every 10 minutes
STALE_S = 30 * 60             # a reading older than this says nothing for a flash
TREND_S = 3600                # the trend's window
TREND_MIN_N = 3
TREND_MIN_SPAN_S = 20 * 60
TREND_LEAD_MIN = 60           # WARN when the trend reaches LOW within this many minutes
LIMITS = {"warn_mv": 7200, "low_mv": 7000, "charger_mv": 8300}
UV21_CAL_RAW = 2537           # the UV-21 firmware's default: these counts are 7.60 V (no radio's own yet)
UV21_CAL_MV = 7600
MINI_LIMITS = {"warn_n8": 160, "low_n8": 150}   # on the stock firmware's 8-bit scale (reading >> 2)
MINI_UV_PER_N8 = 43500        # the stock firmware's voltage screen: 0.0435 V a count of that scale
MINI_TX_MIN_MV = 6310         # under it the Mini's image keys with the amplifier off only (rf.h)

REPORT = {"k6": "K6 CFG", "uv21": "alive", "uv380": "tune "}   # the line that would carry it
ASK = {"uv380": b"tune\r\n", "uv5rmini": b"BFID\r\n"}     # a radio that prints it only when asked
# a radio whose cable's DTR and RTS must stay low when the port opens (as its own tools open it,
# radios/uv5rmini/tools/mini_system.py): pyserial raises both by default, and on the Mini that
# ended the idle screensaver module in a watchdog restart (12-09)
LINES_LOW = (
    "uv5rmini",
)
RE_MINI = re.compile(r"(^|\s)BFSY \d+ rf=")              # the Mini's report line (maybe log-prefixed), not its rx or module lines
RE_MINI_BAT = re.compile(r"\bbat=(\d{1,4})\b")            # the converter's ten bits, decimal
RE_BATT = re.compile(r"\bbatt=(\d{3,5})\b")              # mV: the K6's and the UV-380's batt=
RE_K6BATT = re.compile(r"^K6 BATT mv=(\d{3,5})\b")         # EXPLORE's line (image after 2026-12-02)
RE_TUNE = re.compile(r"(^|\s)tune lvl=")                  # the UV-380's tune line (maybe log-prefixed)
RE_ADC = re.compile(r"\bbat_adc=(\d{1,4})\b")             # the UV-21's raw counts
RE_BARS = re.compile(r"\bbars=(\d)\b")
RE_VOLT = re.compile(r"\bbat (\d{1,2}\.\d{1,3}) ?V\b")    # the RT-950 SURF line


def work():
    return os.environ.get("BLOWFANG_WORK", os.path.expanduser("~/blowfang-work"))


def state_dir(*p):
    return os.path.join(work(), "state", *p)


def utcnow(t=None):
    return datetime.fromtimestamp(time.time() if t is None else t, timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_utc(s):
    return datetime.strptime(s, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=timezone.utc).timestamp()


def limits(radio):
    try:
        over = json.load(open(state_dir("battery-limits.json"))).get(radio, {})
    except (OSError, ValueError, AttributeError):
        over = {}
    return dict(LIMITS, **{k: int(v) for k, v in over.items() if k in LIMITS})


def uv21_cal_raw():
    try:
        v = int(json.load(open(state_dir("battery-limits.json"))).get("uv21", {}).get("cal_raw", 0))
    except (OSError, ValueError, AttributeError, TypeError):
        v = 0
    return v if v > 0 else UV21_CAL_RAW


def parse(radio, line):
    """the battery reading one line of the radio's output carries, or None"""
    if radio == "k6":
        m = RE_BATT.search(line) if "K6 CFG" in line else RE_K6BATT.search(line)
        if not m or int(m.group(1)) <= 0:
            return None
        r = {"mv": int(m.group(1))}
        b = RE_BARS.search(line)
        return dict(r, bars=int(b.group(1))) if b else r
    if radio == "uv21":
        m = RE_ADC.search(line)
        if not m:
            return None
        b = RE_BARS.search(line)
        adc = int(m.group(1))
        return {"adc": adc, "bars": int(b.group(1)) if b else None,
                "est_mv": int(round(adc * UV21_CAL_MV / uv21_cal_raw()))}
    if radio == "rt950":
        m = RE_VOLT.search(line)
        return {"mv": int(round(float(m.group(1)) * 1000))} if m else None
    if radio == "uv380":
        m = RE_BATT.search(line) if RE_TUNE.search(line) else None
        return {"mv": int(m.group(1))} if m and int(m.group(1)) > 0 else None
    if radio == "uv5rmini":
        m = RE_MINI_BAT.search(line) if RE_MINI.search(line) else None
        n = int(m.group(1)) if m else 0
        return {"adc": n, "n8": n >> 2, "mv": mini_mv(n)} if 0 < n <= 1023 else None
    return None


def mini_mv(adc):
    """the Mini's ten bits in millivolts, as its image reckons them (87/8 mV a count)"""
    return adc * MINI_UV_PER_N8 // 4000


def mini_limits():
    try:
        over = json.load(open(state_dir("battery-limits.json"))).get("uv5rmini", {})
    except (OSError, ValueError, AttributeError):
        over = {}
    return dict(MINI_LIMITS, **{k: int(v) for k, v in over.items() if k in MINI_LIMITS})


def read_lines(lines, radio, seconds=READ_S, clock=time.monotonic):
    """(reading or None, lines seen) from an iterator of the radio's lines (None: nothing this moment),
    stopping at the first reading or after `seconds`"""
    end, seen = clock() + seconds, 0
    for ln in lines:
        if ln is not None:
            seen += 1
            r = parse(radio, ln)
            if r is not None:
                return r, seen
            if (radio in REPORT and ln.startswith(REPORT[radio])) or (radio == "uv5rmini" and RE_MINI.search(ln)):
                return None, seen               # its report came, without the field: an older image
        if clock() >= end:
            break
    return None, seen


def serial_lines(port, ask=None, baud=BAUD, low=False):
    """the port's lines, read only (as modem.k6_harness listen opens it), after writing `ask` once
    when the radio needs asking; None while quiet. `low`: DTR and RTS held low from the open"""
    import serial                           # pyserial
    if low:
        ser = serial.Serial()
        ser.port, ser.baudrate, ser.timeout = port, baud, 0.2
        ser.dtr = ser.rts = False
        ser.open()
    else:
        ser = serial.Serial(port, baud, timeout=0.2)
    try:
        if ask:
            ser.write(ask)
        buf = b""
        while True:
            b = ser.read(256)
            if not b:
                yield None
                continue
            buf += b
            while b"\n" in buf:
                ln, buf = buf.split(b"\n", 1)
                yield ln.decode("ascii", "replace").strip()
    finally:
        ser.close()


def history(radio, since_s=TREND_S, now=None):
    """[(t, mV)] of the radio's readings in the last since_s"""
    now = time.time() if now is None else now
    out = []
    try:
        for row in csv.reader(open(state_dir("battery", radio + ".csv"))):
            if len(row) >= 2 and row[1]:
                t = parse_utc(row[0])
                if now - t <= since_s:
                    out.append((t, int(row[1])))
    except (OSError, ValueError):
        pass
    return out


def slope_mv_per_min(pts):
    """least squares over [(t, mV)], in mV per minute; None when too few or too short"""
    if len(pts) < TREND_MIN_N or pts[-1][0] - pts[0][0] < TREND_MIN_SPAN_S:
        return None
    n = len(pts)
    mt = sum(t for t, _ in pts) / n
    mv = sum(v for _, v in pts) / n
    den = sum((t - mt) ** 2 for t, _ in pts)
    return 60.0 * sum((t - mt) * (v - mv) for t, v in pts) / den if den else None


def classify(radio, r, seen, past, lim=None):
    """(state, why) for one reading. past: [(t, mV)] before it, for the trend"""
    if r is not None and "n8" in r:             # the Mini: the stock firmware's own scale and marks
        ml = mini_limits()
        txt = (f"{r['mv']} mV (reading {r['adc']} of 1023, {r['n8']} on the stock firmware's scale, 43.5 mV a "
               f"count, not yet checked with a meter; LOW under {ml['low_n8']}, WARN under {ml['warn_n8']})")
        if r["mv"] < MINI_TX_MIN_MV:
            txt += f": under {MINI_TX_MIN_MV} mV its image keys with the amplifier off only"
        if r["n8"] < ml["low_n8"]:
            return "LOW", txt + ": charge it; no flash"
        return ("WARN" if r["n8"] < ml["warn_n8"] else "OK"), txt
    lim = lim or limits(radio)
    if r is not None and "adc" in r:            # the UV-21: no volts calibration yet, its own bars
        est = f", about {r['est_mv'] / 1000:.2f} V" if r.get("est_mv") else ""
        cal = "its own calibration" if uv21_cal_raw() != UV21_CAL_RAW else "the firmware's default calibration, not measured"
        b = r.get("bars")
        txt = f"ADC {r['adc']}, {b} bars{est} ({cal}; the state goes by the bars)"
        if b is None:
            return "UNKNOWN", txt
        return ("LOW" if b == 0 else "WARN" if b == 1 else "OK"), txt
    mv = r["mv"] if r else None
    if mv is None:
        if radio == "uv21" and seen == 0:
            return "SILENT", "no line from the UV-21 at all: off, browned out or not in SURF"
        if radio == "uv380" and seen:
            return "UNKNOWN", "no batt= on its tune line: an image from before 2026-11-30"
        if radio == "uv5rmini":
            return "UNKNOWN", ("no bat= in its report: a system image before image 7" if seen else
                               "no answer to BFID: off, in its update core, or not on a BLOWFANG system image")
        return "UNKNOWN", ("no battery field in its lines" if seen else "no line from the radio")
    if mv < lim["low_mv"]:
        return "LOW", f"{mv} mV is under {lim['low_mv']}: charge it; no flash"
    if mv >= lim["charger_mv"]:
        return "CHARGER", f"{mv} mV: on the charger or just off it"
    s = slope_mv_per_min(past + [(time.time(), mv)])
    if s is not None and s < 0:
        mins = (mv - lim["low_mv"]) / -s
        if mins <= TREND_LEAD_MIN:
            return "WARN", f"{mv} mV, falling {-s:.1f} mV/min: under {lim['low_mv']} in about {mins:.0f} min"
    if mv < lim["warn_mv"]:
        return "WARN", f"{mv} mV is under {lim['warn_mv']}"
    return "OK", f"{mv} mV" + (f", {s:+.1f} mV/min" if s is not None else "")


def record(radio, r, st, why, t=None, found=None):
    """append the reading to RADIO.csv and make it battery.json's; found (its port was there, or
    the job's logs held its lines) moves "seen" on, None keeps it"""
    t = time.time() if t is None else t
    r = r or {}
    os.makedirs(state_dir("battery"), exist_ok=True)
    with open(state_dir("battery", radio + ".csv"), "a", newline="") as f:
        csv.writer(f).writerow([utcnow(t), r.get("mv", ""), st, why, r.get("adc", ""),
                                "" if r.get("bars") is None else r["bars"]])
    p = state_dir("battery.json")
    try:
        d = json.load(open(p))
    except (OSError, ValueError):
        d = {}
    seen = utcnow(t) if found or r else (d.get(radio) or {}).get("seen")
    d[radio] = dict({"utc": utcnow(t), "state": st, "why": why}, **r)
    if seen:
        d[radio]["seen"] = seen
    tmp = p + ".tmp"
    json.dump(d, open(tmp, "w"), indent=1)
    os.replace(tmp, p)


def last(radio=None):
    try:
        d = json.load(open(state_dir("battery.json")))
    except (OSError, ValueError):
        d = {}
    return d.get(radio) if radio else d


def watched(src, kept):
    """src's lines, each also kept (the last few) for what the radio was doing"""
    for ln in src:
        if ln is not None:
            kept.append(ln)
            del kept[:-20]
        yield ln


def mode_note(radio, kept):
    """what the lines say the radio is doing, when they carry no battery"""
    if radio == "k6" and any(ln.startswith("K6 EX") for ln in kept):
        return ("in EXPLORE, and the image on the radio prints no battery there (an image after"
                " 2026-12-02 prints K6 BATT every 10 s); the reading comes when it is in VOICE MSG")
    return None


NO_PORT = ("no cable known", "not on USB", "the UV-380: ")


def seen_in_csv(radio):
    """when RADIO.csv last shows its port there (a row from before battery.json kept "seen"), or None"""
    t = None
    try:
        for row in csv.reader(open(state_dir("battery", radio + ".csv"))):
            if len(row) >= 4 and not row[3].startswith(NO_PORT):
                t = row[0]
    except OSError:
        pass
    return t


def missing(radio, why_none, seen):
    """(state, why) for a radio with no port: MISSING when a radio on its own USB serial answered
    before (seen: when), else UNKNOWN"""
    why = why_none or "no cable known for it"
    if radio == "uv380" and seen:
        return "MISSING", (f"not on USB since its last answer at {seen} ({why}): off, flat or unplugged;"
                           " a battery that ran down would look like this")
    return "UNKNOWN", why


def read_radio(radio, port, busy=lambda dev: False, seconds=READ_S, lines=None, why_none=None):
    """one reading: (reading or None, state, why), recorded. port None: no cable known (UNKNOWN, or
    MISSING for a radio that was there; why_none: why there is none). busy(dev): a port another
    process holds is left alone (UNKNOWN)"""
    past = history(radio)
    found = False
    if port is None:
        r = None
        st, why = missing(radio, why_none, (last(radio) or {}).get("seen") or seen_in_csv(radio))
    elif busy(port):
        r, st, why = None, "UNKNOWN", f"its port {port} is in use"
        found = True
    else:
        kept = []
        src = lines if lines is not None else serial_lines(port, ASK.get(radio), BAUDS.get(radio, BAUD),
                                   radio in LINES_LOW)
        try:
            r, seen = read_lines(watched(src, kept), radio, seconds)
            st, why = classify(radio, r, seen, past)
            found = True
            if r is None and seen:
                why = mode_note(radio, kept) or why
        except Exception as e:                # (pyserial missing, the port gone)
            r, st, why = None, "UNKNOWN", f"{type(e).__name__}: {e}"
        finally:
            if hasattr(src, "close"):
                src.close()                   # the port shut now, not when the generator is collected
    record(radio, r, st, why, found=found)
    return r, st, why


class LogTail:
    """the lines appended to a job's log files since the last look (a radio the job holds is read
    from what its own logger or module run writes, never from its port)"""

    MAX = 1 << 20                             # at most the last 1 MB of a file each look

    def __init__(self):
        self.off = {}

    def new_lines(self, paths):
        for p in paths:
            try:
                size = os.path.getsize(p)
                start = self.off.get(p, 0)
                if size < start:              # rewritten: from the top
                    start = 0
                start = max(start, size - self.MAX)
                with open(p, "rb") as f:
                    f.seek(start)
                    data = f.read(size - start)
            except OSError:
                continue
            self.off[p] = start + len(data)
            for ln in data.decode("ascii", "replace").splitlines():
                yield ln


def read_logs(radio, tail, paths):
    """one reading from the job's logs (LogTail): the last line since the previous look that
    carries the radio's battery, recorded; UNKNOWN when none came"""
    r = None
    for ln in tail.new_lines(paths):
        r = parse(radio, ln) or r
    if r is None:
        st, why = "UNKNOWN", "a job holds its cable, and no battery line reached the job's logs since the last look"
    else:
        st, why = classify(radio, r, 1, history(radio))
        why = f"{why} (from the job's logs)"
    record(radio, r, st, why)
    return r, st, why


def flash_ok(radio, now=None, strict=False):
    """(ok, why) for a flash: refused on a fresh LOW reading; an UNKNOWN, SILENT (a radio left in
    its bootloader prints nothing, and a recovery flash must still go) or stale one lets it go
    with a note. strict (the RT-950, whose SURF prints its battery every 10 s): refused too unless
    a reading with volts in it is under STALE_S old, and that newest one isn't LOW (2026-12-02: an
    upload started at 5.7 V on a radio powered straight into its bootloader, which prints nothing,
    and the battery died during the tests after it)"""
    now = time.time() if now is None else now
    if strict:
        pts = history(radio, since_s=STALE_S, now=now)
        if not pts:
            return False, (f"no {radio} battery reading with volts in the last {STALE_S // 60} min: power it on"
                           " normally (its image prints the battery) and let the runner read it before the"
                           " bootloader, or mark the step a recovery")
        t, mv = max(pts)
        lim = limits(radio)
        if mv < lim["low_mv"]:
            return False, f"the {radio}'s battery read {mv} mV {(now - t) / 60:.0f} min ago, under {lim['low_mv']}: charge it"
        return True, f"the {radio}'s battery: {mv} mV {(now - t) / 60:.0f} min ago"
    r = last(radio)
    if not r:
        return True, f"no battery reading for the {radio} yet"
    age = now - parse_utc(r["utc"])
    if age > STALE_S:
        return True, f"the {radio}'s last battery reading is {age / 60:.0f} min old"
    if r["state"] == "LOW":
        return False, f"the {radio}'s battery reads {r['state']} ({r['why']}, {r['utc']})"
    return True, f"the {radio}'s battery: {r['state']} ({r['why']})"


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    r = sub.add_parser("read")
    r.add_argument("radio", choices=RADIOS)
    r.add_argument("--port")
    r.add_argument("--seconds", type=float, default=READ_S)
    sub.add_parser("show")
    a = ap.parse_args(argv)
    if a.cmd == "read":
        _, st, why = read_radio(a.radio, a.port, seconds=a.seconds)
        print(f"{a.radio} {st} {why}")
        return 0 if st in ("OK", "CHARGER") else 1
    for radio in RADIOS:
        x = last(radio)
        s = slope_mv_per_min(history(radio))
        print(f"{radio:6} " + (f"{x['state']:8} {x['utc']}  {x['why']}" if x else "no reading yet")
              + (f"  (hour: {s:+.1f} mV/min)" if s is not None else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
