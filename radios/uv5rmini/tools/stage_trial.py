#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Stage the trial of the Mini update core for the bench runner (run on hamlet, sends nothing).

    python3 stage_trial.py --core core.bin --commit SHA --battery "Jeff: full, on the charger"
                           [--now stock|n39|system] [--work ~/blowfang-work] [--checkout WORKTREE]
                           [--key-file ~/.config/sotto/k6-mod.key | --unkeyed] [--boot]

It puts under WORK/uv5rmini/images
  mini-native-n39.ufw   the public N39 build (UV-5R_MINI_RADIO_MOD, pinned commit), fetched if
                        missing and checked by its SHA-256
  trial1-SHA.ufw, trial2-SHA.ufw
                        N39 with the trial build of the core behind it (core.bin: CI's artifact
                        uv5rmini-trial-core, or `make -C radios/uv5rmini/core trial`), stamps 1
                        and 2, each proved by check-trial
and under WORK/runs/mini-trial-SHA jobs for `bench_runner.py submit` (flashes are a local
submit, and each needs Jeff's go): 0-all.json, the three flashes below in one job, or one by one

  1-n39.json     armed: waits for stock's update mode (power on with PTT-A and = held), sends
                 N39, then reads N39's telemetry
  2-trial1.json  no hands: trial image 1 through N39's own listener
  3-trial2.json  armed: waits for OUR core (the screen reads BLOWFANG / UPDATE / TRIAL 1 /
                 READY), sends trial image 2 through it; N39's telemetry afterwards proves the
                 core, the hand-over, the bootloader and the loader
  4-trials.json  2 and 3 in one job, for a radio that already runs N39

When core.bin carries a system image behind the trial core (`mini_image.py join --trial`: CI's
artifact uv5rmini-trial-system), the system is what trial image 1 starts, once, and the jobs
after 1-n39.json are instead

  5-system.json  no hands: trial image 1 through N39's own listener; the system image starts
                 by itself (BLOWFANG and its build number on the screen) and its report line is read
  6-back.json    no hands: reads the report again, asks the system image to restart into our
                 core, sends trial image 2 through the core; N39's telemetry afterwards
  7-keys.json    armed, sends nothing but "BFID": for up to 40 minutes it writes down the
                 lines the system image says at every change of its keys, while a person
                 presses them (the radio is lit, says PRESS KEYS and shows the key that is
                 down); both PTTs held together end it
  8-next.json    no hands, for a radio that runs a system image now: reads its report, asks it
                 to restart into our core, sends trial image 1 through the core; the new
                 system image starts by itself and its report line is read. One system image
                 to the next without the public firmware in between

THE MODULE KEY. A system image that takes RAM modules (image 4 on) is built with a
placeholder where the module key belongs, and refuses every module while it is there. This
script writes the key in (--key-file: 32 hex digits, the key the other radios' images are
keyed with; it is never printed) and makes the system image's checksums right again, so the
staged images differ from CI's build in those 16 bytes and the head's two checksums, and the
blob's SHA-256 after keying is printed for the record. Without a key file nothing is staged,
unless --unkeyed says the image is meant to refuse modules.

Trial image 1 (an odd stamp) enters our core by itself at the first start after its own update
(core/trial_auto.c: the loader's result record in RAM), so the armed wait of the third flash
ends at once and nobody has to be at the radio. If the record does not live through the
restart, N39 starts instead and the armed wait is for the power-on with PTT-A and = held, as
before. Either way no telemetry is asked between trial image 1 and trial image 2: N39 may not
be the one running. Trial image 2 (an even stamp) starts N39 again.

IDENTIFY BEFORE FLASH. The bench runner refuses a flash of a radio that has not said who it is
earlier in the same job (docs/bench-runner.md). So the job with the armed N39 flash first asks
what the radio runs now (--now: stock answers the CPS ident through kplug.read, N39 its
telemetry, a system image its report) and only then waits for the update mode; the flashes after
it are covered by the flash before them or by a telemetry read. 3-trial2.json alone meets a
radio that trial image 1 left in our core, which answers pings and names no model: it starts
with mini.identify as a recovery, which the runner writes down as one. If N39 is the one
running instead, use 4-trials.json, which reads its telemetry first.

The images carry Baofeng's bootloader and resources (as the public N39 image does): they stay
on hamlet and are never committed or uploaded.
"""
import argparse
import hashlib
import json
import os
import sys
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mini_image as mi  # noqa: E402

N39_COMMIT = "743e0c10e98eb677c8e93c51d9e440e45d152890"
N39_SHA256 = "3de41f7a594b1bf2f16f2228809e387bcb3042cb0b9c0e5731f85402835db5fa"
N39_URL = ("https://raw.githubusercontent.com/jakegarrett13-afk/UV-5R_MINI_RADIO_MOD/"
           f"{N39_COMMIT}/firmware/mini-native-n39.ufw")
ARMED_S = 2400


def sha(b):
    return hashlib.sha256(b).hexdigest()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--core", required=True, help="the trial build's core.bin")
    ap.add_argument("--commit", required=True, help="the commit core.bin was built from (7+ hex)")
    ap.add_argument("--battery", required=True, help="Jeff's word on the battery, for the jobs")
    ap.add_argument("--now", choices=("stock", "n39", "system"), default="stock",
                    help="what the radio runs before the armed N39 flash, so that job can identify it first:"
                         " Baofeng's firmware (the CPS ident), N39 (its telemetry) or a BLOWFANG system image"
                         " (its report); default stock")
    ap.add_argument("--work", default=os.path.expanduser("~/blowfang-work"))
    ap.add_argument("--checkout", default=None, help="the jobs' checkout (default: WORK/worktrees/main)")
    ap.add_argument("--key-file", default="~/.config/sotto/k6-mod.key",
                    help="the module key for a system image that takes RAM modules (32 hex digits)")
    ap.add_argument("--unkeyed", action="store_true",
                    help="stage such an image without a key: it will refuse every module")
    ap.add_argument("--boot", action="store_true",
                    help="the odd image's stamp 5: the system image starts at every power-on (image 10 on)")
    a = ap.parse_args()
    short = a.commit[:7]
    images = os.path.join(a.work, "uv5rmini", "images")
    runs = os.path.join(a.work, "runs", f"mini-trial-{short}")
    os.makedirs(images, exist_ok=True)
    os.makedirs(runs, exist_ok=True)

    n39 = os.path.join(images, "mini-native-n39.ufw")
    if not os.path.isfile(n39):
        print(f"fetching {N39_URL}")
        data = urllib.request.urlopen(N39_URL, timeout=60).read()
        if sha(data) != N39_SHA256:
            raise SystemExit(f"the fetched N39 image hashes to {sha(data)}, not the pinned one: nothing kept")
        with open(n39, "wb") as f:
            f.write(data)
    base = open(n39, "rb").read()
    if sha(base) != N39_SHA256:
        raise SystemExit(f"{n39} is not the pinned N39 image")
    if not mi.selftest(base):
        raise SystemExit("the packer does not rebuild N39 from its own app.bin: nothing staged")
    core = open(a.core, "rb").read()
    print(f"core.bin {len(core)} bytes sha256 {sha(core)} (commit {short})")
    system = mi.trial_system(core)
    if system:
        if not system[0]:
            raise SystemExit(f"the system image behind the core would not be started: {system[1]}")
        print(system[1])
        if mi.wants_key(core) and a.unkeyed:
            print("NOT KEYED (--unkeyed): this system image will refuse every RAM module")
        elif mi.wants_key(core):
            kf = os.path.expanduser(a.key_file)
            if not os.path.isfile(kf):
                raise SystemExit(f"the system image takes RAM modules and there is no module key at {a.key_file}: "
                                 "nothing staged (--unkeyed stages an image that refuses every module)")
            core = mi.key_blob(core, mi.read_key(kf))
            system = mi.trial_system(core)
            if not system[0] or mi.wants_key(core):
                raise SystemExit(f"the keyed system image would not be started: {system[1]}")
            print(f"KEYED with the module key in {a.key_file}: core.bin with the key hashes to {sha(core)}")

    made = {}
    for stamp in (1, 2):
        real = 5 if stamp == 1 and a.boot else stamp     # TRIAL_BOOT_SYSTEM with the odd stamp
        ufw, _, facts = mi.trial(base, core, real)
        ok, text = mi.check_trial(base, ufw)
        if not ok:
            raise SystemExit(f"trial image {real} fails its own check: {text}")
        name = f"trial{real}-{short}.ufw"
        with open(os.path.join(images, name), "wb") as f:
            f.write(ufw)
        made[stamp] = (name, sha(ufw))
        print(f"images/{name}: {len(ufw)} bytes sha256 {sha(ufw)} ({text})")

    checkout = a.checkout or os.path.join(a.work, "worktrees", "main")

    def job(name, minutes, *steps):
        j = {"id": f"mini-trial-{short}-{name}", "who": "mini", "freq_mhz": "bench", "minutes": minutes,
             "checkout": checkout, "steps": list(steps)}
        path = os.path.join(runs, f"{name}.json")
        with open(path, "w") as f:
            json.dump(j, f, indent=1)
            f.write("\n")
        return path

    def trial_step(stamp, **kw):
        name, digest = made[stamp]
        return dict({"do": "mini.flash", "kind": "trial", "image": f"images/{name}", "sha256": digest,
                     "commit": a.commit, "battery": a.battery}, **kw)

    settle = {"do": "wait", "seconds": 30}
    diag = {"do": "mini.diag"}
    # identify before flash (the runner's gate): what the radio runs now says who it is, before
    # the armed wait for its update mode begins
    who = {
        "stock": {"do": "kplug.read", "radio": "uv5rmini", "args": ["--ident", "color", "--model", "UV-5R Mini"]},
        "n39": diag,
        "system": {"do": "mini.system", "ask": "id"},
    }[a.now]
    in_core = {"do": "mini.identify",
               "recovery": "trial image 1 left the radio in our update core, which answers only pings"}
    first = [who, {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw", "sha256": N39_SHA256,
              "battery": a.battery, "wait_s": ARMED_S, "timeout": ARMED_S + 500}, settle, diag]
    second = [trial_step(1, via="n39"), settle]
    third = [trial_step(2, wait_s=ARMED_S, timeout=ARMED_S + 500), settle, diag]
    if system:
        report = {"do": "mini.system", "ask": "id"}
        paths = [
            job("1-n39", 58, *first),
            job("5-system", 15, diag, trial_step(1, via="n39"), {"do": "wait", "seconds": 15}, report),
            job("6-back", 20, report, {"do": "mini.system", "ask": "update"},
                trial_step(2, wait_s=60, timeout=660), settle, diag),
            job("7-keys", 45, report, {"do": "mini.system", "ask": "watch", "seconds": ARMED_S,
                                       "timeout": ARMED_S + 40}),
            job("8-next", 20, report, {"do": "mini.system", "ask": "update"},
                trial_step(1, wait_s=60, timeout=660), {"do": "wait", "seconds": 15}, report),
        ]
        print("jobs (the flashes each a local submit, on Jeff's go; 5-system and 8-next leave the system image"
              " running, 6-back ends in N39, 7-keys only listens):")
    else:
        paths = [
            job("0-all", 140, *first, *second, *third),
            job("1-n39", 58, *first),
            job("2-trial1", 15, diag, *second),
            job("3-trial2", 58, in_core, *third),
            job("4-trials", 75, diag, *second, *third),
        ]
        print("jobs (each a local submit, on Jeff's go; 0-all is 1, 2 and 3 in one, 4-trials is 2 and 3):")
    for p in paths:
        print(f"  ~/blowfang-work/bin/bench_runner.py submit {p}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
