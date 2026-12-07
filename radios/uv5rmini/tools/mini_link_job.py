#!/usr/bin/env python3
"""mini_link_job.py: the K6 <-> Mini <-> Bluetooth link test as ONE bench job (Jeff 12-07: "More
automation is good!").

  mini_link_job.py write [OUTDIR] [--id ID] [--who WHO] [--frames N] [--every S] [--checkout DIR]
                         [--batt FILE --ble FILE]
  mini_link_job.py selftest

`write` builds the two RAM modules the test needs with mini_mod.py (the battery reading, and
the Bluetooth module with the 440.850 link in it; $PI32V2_BIN and $JL_LIBA as for any module
build), puts them and JOB.json in OUTDIR (default ~/blowfang-work/runs/mini-link-COMMIT) and
says the one command that runs it: bench_runner.py submit OUTDIR/JOB.json. Nothing is flashed;
the image on the radio stays (image 6 on: its transmit gate carries the Mini's overs).

What the job does, start to end, with no hands and no step by a person:
   1  the Mini's report line (which image, its battery in volts) and the battery module, at rest
   2  the K6's link module (c/k6/mod/minilink.c) over the K6's cable, in the background: it
      listens on 440.850 and echoes every data packet as "E:" and the data
   3  waits for the K6's "ml start" (no K6: the job ends here, and nothing was ever keyed)
   4  ble.kiss in the background: hamlet's Bluetooth adapter, which waits for the Mini's module
      to say that it advertises and listens on 440.850, then connects and writes "PING 01" ..
      one every --every seconds. Each goes Mini -> 440.850 -> K6 and comes back K6 -> 440.850
      -> Mini -> Bluetooth as "E:PING 01"
   5  the Bluetooth link module onto the Mini (about four minutes of upload), which runs until
      its seconds are over and returns
   6  waits for the Bluetooth side's result: every echo back, or the job fails
   7  waits for the K6's "ml end" (it returns 90 s after the last packet it heard), then the
      battery module again and the report line

Who transmits: the Mini and the K6, on 440.850 MHz only, each over with AG7EW in MCW, both with
the amplifier off (the chip's leak carries a bench's length; ML_PA 0, BLE_LINK_PA 0). Who
receives: the K6, the Mini, and hamlet's Bluetooth adapter on 2.4 GHz. The Bluetooth side
names no address but the Mini's own.
SPDX-License-Identifier: MIT"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.realpath(os.path.join(HERE, "..", "..", ".."))
LINK_HZ = 440850000
K6_SECONDS = 540            # the K6 listens this long: over the Mini's upload and the session (mod.run: 600 at most)
K6_QUIET_S = 90             # and returns this long after the last packet it heard: more than the gap
                            # between two frames when the Bluetooth link is lost and found again between them
K6_LOAD_S = 30              # at most, from the K6 step's start to its "ml start"
UPLOAD_S = 300              # the Bluetooth module's upload at 9600 baud, generously (measured: about 180)
FRAMES_MAX, EVERY_MIN, EVERY_MAX = 6, 10, 20


def work():
    return os.path.realpath(os.path.expanduser(os.environ.get("BLOWFANG_WORK", "~/blowfang-work")))


def sha256(path):
    return hashlib.sha256(open(path, "rb").read()).hexdigest()


def times(frames, every):
    """-> (the Bluetooth session's cap, the Mini module's run): the Mini's module outlives the
    session, and the K6 listens over the Mini's upload and all of it"""
    session = (frames - 1) * every + 30 + 30          # the frames, the answers' wait, scans and one link lost
    run_s = session + 20
    if UPLOAD_S + run_s + 30 > K6_SECONDS:
        raise ValueError(f"{frames} frames {every} s apart need {session} s: with the Mini's upload more than"
                         f" the K6 module's {K6_SECONDS} s of listening")
    return session, run_s


def build(out, name, src, args):
    """one module with mini_mod.py build -> its path"""
    path = os.path.join(out, name)
    subprocess.run([sys.executable, os.path.join(HERE, "mini_mod.py"), "build",
                    os.path.join(REPO, "radios", "uv5rmini", "mod", src), *args, "-o", path], check=True)
    return path


def ble_build_args(run_s):
    return ["--level", "3",
            "-D", "BLE_LINK",
            "-D", f"BLE_SECONDS={run_s}",
            "--jl-lib", "btctrler.a",
            "--jl-lib", "cpu.a:p33.c.o"]


def job(jid, who, checkout, batt, ble, frames, every, run_s, session, wk=None):
    """the job's dict; batt and ble are the built modules' paths, run_s what the Bluetooth module
    was built to run for (BLE_SECONDS)"""
    rd = os.path.join(wk or work(), "runs", "queue", jid)
    batt_step = {"do": "mini.system", "ask": "mod", "module": batt, "sha256": sha256(batt), "seconds": 10}
    return {
        "id": jid,
        "who": who,
        "freq_mhz": LINK_HZ / 1e6,
        "minutes": 20,
        "checkout": checkout,
        "take_serial": True,
        "steps": [
            {"do": "mini.system", "ask": "id"},
            dict(batt_step),
            {"do": "mod.run", "radio": "k6", "args": ["minilink", f"ML_SECONDS={K6_SECONDS}", f"ML_QUIET_S={K6_QUIET_S}"],
             "seconds": K6_SECONDS + K6_LOAD_S, "background": True},
            {"do": "wait", "pattern": f"ml start hz={LINK_HZ}", "file": "k6mod.log", "seconds": K6_LOAD_S + 30},
            {"do": "ble.kiss", "args": ["link", os.path.join(rd, "ble.json"),
                                        "--frames", str(frames),
                                        "--every", str(every),
                                        "--after", "30",
                                        "--seconds", str(session),
                                        "--start-file", "mini-system.out",
                                        "--start-pattern", f"ble link on {LINK_HZ}",
                                        "--start-wait", str(UPLOAD_S + 30)],
             "background": True},
            {"do": "mini.system", "ask": "mod", "module": ble, "sha256": sha256(ble), "seconds": run_s + 30,
             "timeout": run_s + 60 + UPLOAD_S},
            {"do": "wait", "pattern": '"pass": true', "file": "ble.json", "seconds": 30},
            {"do": "wait", "pattern": "ml end", "file": "k6mod.log", "seconds": K6_SECONDS},
            dict(batt_step),
            {"do": "mini.system", "ask": "id"},
        ],
    }


def head(repo):
    try:
        return subprocess.run(["git", "-C", repo, "rev-parse", "--short=7", "HEAD"], capture_output=True, text=True,
                              timeout=30, check=True).stdout.strip()
    except (OSError, subprocess.SubprocessError):
        return "nogit"


def write(o):
    session, run_s = times(o.frames, o.every)
    commit = head(REPO)
    out = os.path.realpath(os.path.expanduser(o.out or os.path.join(work(), "runs", f"mini-link-{commit}")))
    if not (out + os.sep).startswith(work() + os.sep):
        sys.exit(f"{out}: the job's files go under {work()} (the runner takes modules from there)")
    os.makedirs(out, exist_ok=True)
    if o.batt:
        batt, ble = (os.path.realpath(os.path.expanduser(p)) for p in (o.batt, o.ble))
    else:
        batt = build(out, "batt.m5u", "batt.c", [])
        ble = build(out, f"blelink-{run_s}.m5u", "ble.c", ble_build_args(run_s))
    jid = o.id or f"mini-link-{commit}"
    j = job(jid, o.who, os.path.realpath(os.path.expanduser(o.checkout or REPO)), batt, ble, o.frames, o.every,
            run_s, session)
    path = os.path.join(out, "JOB.json")
    with open(path, "w") as f:
        json.dump(j, f, indent=1)
    print(f"batt     {os.path.getsize(batt)} B {sha256(batt)}")
    print(f"blelink  {os.path.getsize(ble)} B {sha256(ble)}  (BLE_SECONDS={run_s})")
    print(f"job {jid}: {o.frames} frames {o.every} s apart, about {(UPLOAD_S + run_s) // 60} minutes in all")
    print(f"run it:  {os.path.join(work(), 'bin', 'bench_runner.py')} submit {path}")
    return 0


def selftest():
    """the job as the runner's own checks see it (tools/bench_runner.py), with stand-in modules"""
    import importlib.util
    import tempfile
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    session, run_s = times(4, 15)
    check("four frames 15 s apart: the Mini's module outlives the session, the K6 listens over the upload and all of it",
          session == 105 and run_s == 125 and UPLOAD_S + run_s + 30 <= K6_SECONDS <= 600 - K6_LOAD_S)
    try:
        times(FRAMES_MAX, EVERY_MAX)
        ok = True
    except ValueError:
        ok = False
    check("the most a job may ask for (six frames 20 s apart) still fits the K6's listening", ok)
    check("the Bluetooth module's build: image 6's transmitter, the link, its seconds, JieLi's controller",
          ble_build_args(155) == ["--level", "3", "-D", "BLE_LINK", "-D", "BLE_SECONDS=155", "--jl-lib", "btctrler.a",
                                  "--jl-lib", "cpu.a:p33.c.o"])
    old = {k: os.environ.get(k) for k in ("BLOWFANG_WORK", "BLOWFANG_REPO")}
    with tempfile.TemporaryDirectory() as wk:
        wk = os.path.realpath(wk)
        os.environ.update(BLOWFANG_WORK=wk, BLOWFANG_REPO=REPO)
        try:
            spec = importlib.util.spec_from_file_location("bench_runner", os.path.join(REPO, "tools", "bench_runner.py"))
            br = sys.modules.get("bench_runner")
            if br is None:
                br = importlib.util.module_from_spec(spec)
                sys.modules["bench_runner"] = br
                spec.loader.exec_module(br)
            out = os.path.join(wk, "runs", "mini-link-test")
            os.makedirs(out)
            batt, ble = os.path.join(out, "batt.m5u"), os.path.join(out, "blelink.m5u")
            open(batt, "wb").write(b"batt")
            open(ble, "wb").write(b"ble" * 16000)
            j = job("mini-link-test", "mini", REPO, batt, ble, 4, 15, run_s, session, wk=wk)
            probs = br.check_job(j)
            check("the runner takes the job as it is written" + (": " + " | ".join(probs) if probs else ""), not probs)
            dos = [s["do"] + ("/" + s["ask"] if "ask" in s else "") for s in j["steps"]]
            check("its order: report, battery, the K6's module, its word, the Bluetooth central armed, the Mini's"
                  " module, the result, the K6's end, battery, report",
                  dos == ["mini.system/id", "mini.system/mod", "mod.run", "wait", "ble.kiss", "mini.system/mod",
                          "wait", "wait", "mini.system/mod", "mini.system/id"])
            k6 = j["steps"].index(next(s for s in j["steps"] if s["do"] == "mod.run"))
            kiss = j["steps"].index(next(s for s in j["steps"] if s["do"] == "ble.kiss"))
            check("the central is armed, and the Mini's module loaded, only after the K6 has said it listens",
                  k6 < kiss and j["steps"][kiss - 1] == {"do": "wait", "pattern": "ml start hz=440850000",
                                                         "file": "k6mod.log", "seconds": 60}
                  and not any(s.get("continue_on_error") for s in j["steps"]))
            check("the central waits for the Mini's own word, and the job fails unless every echo came back",
                  "--start-pattern" in j["steps"][kiss]["args"] and j["steps"][kiss]["background"]
                  and j["steps"][kiss + 2] == {"do": "wait", "pattern": '"pass": true', "file": "ble.json", "seconds": 30})
            check("the K6 listens over the upload, and returns once the far end has been quiet for longer than a"
                  " lost link takes to come back between two frames",
                  j["steps"][k6]["args"] == ["minilink", "ML_SECONDS=540", "ML_QUIET_S=90"]
                  and K6_QUIET_S > EVERY_MAX + 30 + 20)
            check("no flash, no Pluto, no IC-7100, and the claim is the link's channel",
                  all(s["do"] in ("mini.system", "wait", "mod.run", "ble.kiss") for s in j["steps"])
                  and j["freq_mhz"] == 440.85)
            j2 = job("mini-link-test", "mini", REPO, batt, ble, 4, 15, run_s, session, wk=wk)
            j2["freq_mhz"] = "bench"
            check("without the claim on 440.850 the runner refuses it", any("claims that channel" in p for p in br.check_job(j2)))
        finally:
            for k, v in old.items():
                if v is None:
                    os.environ.pop(k, None)
                else:
                    os.environ[k] = v
    print("FAILED" if bad else "PASS")
    return 1 if bad else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    w = sub.add_parser("write")
    w.add_argument("out", nargs="?")
    w.add_argument("--id")
    w.add_argument("--who", default="mini")
    w.add_argument("--frames", type=int, default=4)
    w.add_argument("--every", type=int, default=15, help="seconds between frames (a round trip takes about 7)")
    w.add_argument("--checkout", help="the job's checkout (default: this one)")
    w.add_argument("--batt", help="a built battery module, with --ble: nothing is built")
    w.add_argument("--ble", help="a built Bluetooth link module (BLE_SECONDS as this tool would build it)")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "selftest":
        return selftest()
    if not 1 <= o.frames <= FRAMES_MAX or not EVERY_MIN <= o.every <= EVERY_MAX:
        ap.error(f"--frames 1..{FRAMES_MAX}, --every {EVERY_MIN}..{EVERY_MAX}")
    if bool(o.batt) != bool(o.ble):
        ap.error("--batt and --ble go together")
    try:
        return write(o)
    except ValueError as e:
        ap.error(str(e))


if __name__ == "__main__":
    sys.exit(main())
