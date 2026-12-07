#!/usr/bin/env python3
"""SURF for the UV-5R Mini (radios/uv5rmini/mod/surf.c) run on the PC: its screens and its lines.

    python3 radios/uv5rmini/tools/mini_surf_host.py check          the scenes against mod/host/screens/
    python3 radios/uv5rmini/tools/mini_surf_host.py shots DIR [N]  the scenes' screens as PNGs, N times the size
    python3 radios/uv5rmini/tools/mini_surf_host.py update         write mod/host/screens/ anew

The module's C is built with the PC's compiler against mod/host/mod_host.c, which stands in for
the image: a screen kept as pixels, a clock, scripted keys and a made-up band. That is quick (a
minute of SURF in well under a second) and exact to the pixel, so the layout, the keys and the
text are tested here; the instruction simulator (system/emu_system.py --surf) runs the real
module on the real image, and the radio has the last word on the receiver.
SPDX-License-Identifier: MIT"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
MOD = os.path.join(HERE, "..", "mod")
SCREENS = os.path.join(MOD, "host", "screens")
sys.path.insert(0, os.path.join(HERE, "..", "..", "..", "tools"))
import screen_grab  # noqa: E402  (tools/screen_grab.py: PNGs without a library)

# the made-up band: a strong carrier 350 kHz up, a keyed one 150 kHz down, a weak one at the
# window's lower edge, one outside the window until it is zoomed out
BAND = ["--carrier", "441200000:200", "--carrier", "440700000:170:3000:5000", "--carrier", "439900000:135",
        "--carrier", "442500000:160"]
SCENES = {
    # a sweep with a keyed carrier on the wake channel: bars, the history strip, WAKE HEARD
    "sweep": {
        "args": ["--ms", "45000", *BAND, "--carrier", "440850000:190:6000:9000"],
        "shots": {"start": 2000, "bars": 12000, "wake": 44000},
        "lines": ["surf 70cm 440.850 25k", "wake 440.8500 -80 -1", "end sw="],
        "end": "end 440850 ",
    },
    # the keys: the upper PTT jumps to the peak above and it plays (RX), 3 zooms out, a held #
    # is TUNE and 4 4 6 are typed
    "keys": {
        "args": ["--ms", "40000", *BAND, "--key", "10000:10150:1FF", "--key", "20000:20150:31",
                 "--key", "28000:29300:10", "--key", "30000:30150:23", "--key", "30500:30650:23",
                 "--key", "31000:31150:21"],
        "shots": {"parked": 18000, "zoomed": 27000, "tune": 33000},
        "lines": ["surf 70cm 440.850 25k", "end sw="],
        "end": "end 441200 ",
    },
    # UP held (it repeats), the lower PTT (the next band), the side key with no peak below, MENU
    "more": {
        "args": ["--ms", "30000", *BAND, "--key", "9000:10200:02", "--key", "14000:14150:2FF",
                 "--key", "22000:22150:D0", "--key", "26000:26150:03"],
        "shots": {"up": 12000, "band": 20000},
        "lines": ["surf 70cm 440.850 25k", "sel ", "end sw="],
        "end": "end ",
    },
}


def build(out):
    cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        raise SystemExit("no C compiler on this PC (cc)")
    r = subprocess.run([cc, "-O1", "-Wall", "-Wextra", "-Werror", "-o", out,
                        os.path.join(MOD, "host", "mod_host.c"), os.path.join(MOD, "surf.c")],
                       capture_output=True, text=True)
    if r.returncode:
        raise SystemExit("the module does not build on the PC:\n" + r.stderr)


def ppm(path):
    """a P6 file -> {y: [5-6-5 pixels]}"""
    data = open(path, "rb").read()
    head = data.split(b"\n", 3)
    w, h = map(int, head[1].split())
    px = head[3]
    return {y: [(px[3 * (y * w + x)] * 31 // 255) << 11 | (px[3 * (y * w + x) + 1] * 63 // 255) << 5
                | px[3 * (y * w + x) + 2] * 31 // 255 for x in range(w)] for y in range(h)}


def run(exe, scene, d):
    """(the module's lines, {shot: pixels})"""
    args = list(scene["args"])
    for name, ms in scene["shots"].items():
        args += ["--shot", f"{ms}:{os.path.join(d, name + '.ppm')}"]
    r = subprocess.run([exe, *args], capture_output=True, text=True, timeout=120)
    if r.returncode:
        raise SystemExit(f"the module's run failed ({r.returncode}):\n{r.stdout}{r.stderr}")
    return r.stdout.splitlines(), {name: ppm(os.path.join(d, name + ".ppm")) for name in scene["shots"]}


def rgb_rows(px):
    return [[screen_grab.rgb(c) for c in px[y]] for y in range(128)]


def main(argv):
    if len(argv) < 2 or argv[1] not in ("check", "shots", "update") or (argv[1] == "shots" and len(argv) < 3):
        print(__doc__)
        return 2
    bad = []
    with tempfile.TemporaryDirectory() as d:
        exe = os.path.join(d, "mod_host")
        build(exe)
        for sname, scene in SCENES.items():
            lines, shots = run(exe, scene, d)
            said = [ln[8:] for ln in lines[:-1]]
            at = 0
            for want in scene["lines"]:
                hit = next((k for k in range(at, len(said)) if said[k].startswith(want)), None)
                if hit is None:
                    bad.append(f"{sname}: no line '{want}...' (in order) among {said}")
                    break
                at = hit + 1
            if not lines or not lines[-1].startswith(scene["end"]):
                bad.append(f"{sname}: it ended with {lines[-1:]}, not '{scene['end']}...'")
            for name, px in shots.items():
                f = f"surf-{sname}-{name}.png"
                if argv[1] == "shots":
                    os.makedirs(argv[2], exist_ok=True)
                    screen_grab.png(os.path.join(argv[2], f), px, int(argv[3]) if len(argv) > 3 else 3, 128, 128)
                elif argv[1] == "update":
                    os.makedirs(SCREENS, exist_ok=True)
                    screen_grab.png(os.path.join(SCREENS, f), px, 1, 128, 128)
                else:
                    g = os.path.join(SCREENS, f)
                    if not os.path.exists(g):
                        bad.append(f"{f}: no such screen in mod/host/screens (update writes them)")
                    elif screen_grab.read_png(g) != rgb_rows(px):
                        bad.append(f"{f}: the screen is not the one kept (shots DIR shows the new one)")
            print(f"{sname}: {len(said)} lines, {lines[-1] if lines else ''}")
    for b in bad:
        print("FAIL", b)
    print("FAILED" if bad else {"check": "PASS", "shots": "written", "update": "updated"}[argv[1]])
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
