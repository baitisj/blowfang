#!/usr/bin/env python3
"""A PigAlarm release folder for the web flasher's PigAlarm profile (web/flasher/?profile=pigalarm):
the K6's alarm and receiver modules, the Mini's relay app and the P4's merged images, unsigned and
with the owner settings unset, and one manifest that gives every file's SHA-256.

  python3 tools/pigalarm_release.py OUT --version 1.0 \\
      [--mini-app pignus16.m5u] [--p4-rev3 pigalarm-rev3_x.bin] [--p4-rev1 pigalarm-rev1_3.bin] \\
      [--blowfang-tag pigalarm-v1.0] [--pigalarm-tag pigalarm-v1.0]

The K6 modules are built here from c/k6/mod (pigalarm.c for slot 25, pig16alrx.c for slot 22), as
k6_install.py bundle builds its modules. The Mini app (CI's mini_mod.py build of mod/pignus.c
-D PIG_16FSK=1) and the P4 images (pigalarm's CI, idf.py merge-bin, written at 0x0) are taken as
built: give the files you have, and the manifest lists only those.

Nothing here is keyed or signed: the page signs each module with the owner's key as it sends it,
after writing the owner's call sign and repeater into the relay's and the receiver's settings
block (c/common/pigcfg.h). Manifest format 2 (format 1 is k6_install.py bundle's K6-only one).
SPDX-License-Identifier: MIT"""
import argparse
import hashlib
import json
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, ROOT)
from modem import k6mod, pigcfg  # noqa: E402

K6_MIN_LEVEL = 18        # the alarm declares 18; the receiver refuses it below that (ph_check)
MINI_MIN_IMAGE = 8       # the relay's Bluetooth (module level 5)
# slot 25 first: the receiver looks there on every packet (PigAlarm's install order, 2026-12-19)
K6_MODULES = [(25, "pigalarm", False), (22, "pig16alrx", True)]
P4 = dict(chip="esp32p4", flash=dict(mode="dio", freq="80m", size="32MB"),
          nvs="0x810000: past the image, so a flash keeps the P4's settings; never erase the whole chip")


class ReleaseError(Exception):
    pass


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def git_head():
    try:
        return subprocess.run(["git", "-C", ROOT, "rev-parse", "--short=12", "HEAD"], capture_output=True,
                              text=True, check=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        return ""


def make(out, version, mini_app=None, p4_rev3=None, p4_rev1=None, blowfang_tag="", pigalarm_tag="", log=print):
    os.makedirs(out, exist_ok=True)
    files = {}

    def put(name, data):
        with open(os.path.join(out, name), "wb") as f:
            f.write(data)
        files[name] = sha256(data)

    library = []
    for slot, name, settings in K6_MODULES:
        src = os.path.join(ROOT, "c", "k6", "mod", name + ".c")
        code = k6mod.build(src)[0]
        if settings:
            v = pigcfg.read(code)          # one block, unset: the page writes the owner's
            if v["set"]:
                raise ReleaseError(f"{name}: its settings block is already set")
        f = f"mod-{name}.bin"
        put(f, code)
        library.append(dict(slot=slot, kind="module", file=f, name=k6mod.module_name(code) or name.upper(),
                            level=k6mod.source_level(src), settings=settings))
    m = dict(format=2, bundle="pigalarm", version=version, build=git_head(),
             tags=dict(blowfang=blowfang_tag, pigalarm=pigalarm_tag),
             k6=dict(min_level=K6_MIN_LEVEL, library=library))
    if mini_app:
        app = open(mini_app, "rb").read()
        v = pigcfg.read(app)
        if v["set"]:
            raise ReleaseError(f"{mini_app}: its settings block is already set (ship it unset)")
        put("mini-pignus16.m5u", app)
        m["mini"] = dict(min_image=MINI_MIN_IMAGE, app=dict(slot=4, name="PIGALARM", file="mini-pignus16.m5u",
                                                            settings=True))
    images = {}
    for profile, path in (("rev3_x", p4_rev3), ("rev1_3", p4_rev1)):
        if path:
            f = f"pigalarm-{profile}.bin"
            put(f, open(path, "rb").read())
            images[profile] = dict(file=f, offset=0)
    if images:
        m["p4"] = dict(P4, images=images)
    m["sha256"] = files
    with open(os.path.join(out, "manifest.json"), "w") as f:
        json.dump(m, f, indent=1)
    log(f"{out}: PigAlarm {version}, {len(files)} files (K6 slots 25 and 22"
        + (", the Mini's app 4" if mini_app else "") + (f", P4 {' and '.join(images)}" if images else "") + ")")
    return m


def main(argv=None, log=print):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("out")
    ap.add_argument("--version", required=True)
    ap.add_argument("--mini-app")
    ap.add_argument("--p4-rev3")
    ap.add_argument("--p4-rev1")
    ap.add_argument("--blowfang-tag", default="")
    ap.add_argument("--pigalarm-tag", default="")
    a = ap.parse_args(argv)
    try:
        make(a.out, a.version, a.mini_app, a.p4_rev3, a.p4_rev1, a.blowfang_tag, a.pigalarm_tag, log=log)
    except (ReleaseError, pigcfg.PigCfgError, OSError) as e:
        log(f"pigalarm_release: {e}")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
