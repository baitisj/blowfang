#!/usr/bin/env python3
"""Static checks of built firmware images and RAM modules, from their machine code
(tools/fwcheck/README.md): the worst-case stack depth, and what the code can write.

    python3 tools/fw_check.py uv21-base               every check of one target (tools/fwcheck/targets.py)
    python3 tools/fw_check.py uv21-base --only stack  just the stack (or --only writes)
    python3 tools/fw_check.py uv21-base --build       run the target's build first
    python3 tools/fw_check.py --list                  the targets
    python3 tools/fw_check.py --selftest              the checker's own tests on hand-written code (no compiler)

A module target builds each module's ELF (as the radio's builder does, kept this time) and checks it
against the room its base leaves (the base target's result). Exit status 1 when any check fails;
every failure names the instruction it is about. Needs llvm-objdump (and clang/ld.lld for modules).
SPDX-License-Identifier: MIT
"""
import argparse
import os
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

from fwcheck import stack, thumb, writes  # noqa: E402
from fwcheck.targets import TARGETS  # noqa: E402


def run_build(t):
    if t.get("build"):
        subprocess.run(t["build"], shell=True, check=True, cwd=ROOT)


def check_image(name, t, only, out):
    if "elfs" in t:
        return check_images(name, t, only, out)
    path = os.path.join(ROOT, t["elf"])
    if not os.path.exists(path):
        return [f"{t['elf']} not built (run: {t.get('build', '?')})"], {}
    prog = thumb.Program(path, mcpu=t.get("mcpu"))
    fails, result = [], {}
    if only in (None, "stack") and "stack" in t:
        out(f"{name}: stack")
        f, result = stack.check_base(prog, t["stack"], out)
        fails += f
    if only in (None, "writes") and "writes" in t:
        out(f"{name}: writes")
        fails += writes.check(writes.Image(prog), t["writes"], out)
    return fails, result


def check_images(name, t, only, out):
    """a radio whose build makes several images that all take modules: each checked, and the
    modules get the least room any of them leaves (and the deepest API call of any)"""
    import glob
    paths = sorted(glob.glob(os.path.join(ROOT, t["elfs"])))
    if len(paths) < t.get("min_images", 1):
        return [f"only {len(paths)} images match {t['elfs']} (run: {t.get('build', '?')})"], {}
    fails, rooms, apis, costs = [], [], [], {}
    for path in paths:
        one = dict(t, elf=os.path.relpath(path, ROOT))
        del one["elfs"]
        f, result = check_image(f"{name} {os.path.basename(path)}", one, only, out)
        fails += [f"{os.path.basename(path)}: {x}" for x in f]
        if "module_room" in result:
            rooms.append((result["module_room"], os.path.basename(path)))
            apis.append(result["api_depth"])
            for o, d in result.get("api_costs", {}).items():
                costs[o] = max(costs.get(o, 0), d)
    result = {}
    if rooms:
        least = min(rooms)
        result = {"module_room": least[0], "api_depth": max(apis), "api_costs": costs}
        out(f"{name}: a module has {least[0]} B on every image (least on {least[1]}), API calls up to {max(apis)} B")
    return fails, result


def check_modules(name, t, only, out):
    from fwcheck import modules
    fails = []
    base = t.get("base")
    room, api, costs = t.get("room"), t.get("api_depth", 0), {}
    if base:
        f, result = check_image(base, TARGETS[base], "stack", lambda s: None)
        if f:
            return [f"{base} (the base): {x}" for x in f]
        room, api, costs = result["module_room"], result["api_depth"], result.get("api_costs", {})
    srcs = modules.sources(t["sources"], t["entry"])
    skip = set(t.get("skip", {}))
    srcs = [s for s in srcs if os.path.basename(s) not in skip]
    if len(srcs) < t.get("min_modules", 1):
        return [f"only {len(srcs)} module sources in {t['sources']}: the check saw too little"]
    out(f"{name}: {len(srcs)} modules; each has {room} B of stack, the base's API calls up to {api} B"
        + (f" (from {base})" if base else f" ({t.get('room_why', '')})"))
    rows, notes = [], []
    with tempfile.TemporaryDirectory() as d:
        for src in srcs:
            rel = os.path.relpath(src, ROOT)
            try:
                elf = modules.build_elf(t["builder"], src, d, t.get("defines", {}).get(os.path.basename(src), ()))
            except subprocess.CalledProcessError:
                fails.append(f"{rel}: doesn't build")
                continue
            prog = thumb.Program(elf, mcpu=modules.mcpu(t["builder"]))
            if only in (None, "stack"):
                f, depth = stack.check_module(prog, t["entry"], room, api, out, t.get("stack", {}).get(
                    os.path.basename(src), {}), api_costs=costs)
                if t.get("stack_report_only"):
                    notes += [f"{rel}: {x}" for x in f]
                else:
                    fails += [f"{rel}: {x}" for x in f]
                rows.append((depth, rel))
            if only in (None, "writes") and "writes" in t:
                rules = dict(t["writes"])
                rules.update(t.get("writes_for", {}).get(os.path.basename(src), {}))
                lines = []
                f = writes.check(writes.Image(prog), rules, lines.append)
                fails += [f"{rel}: {x}" for x in f]
    if rows:
        rows.sort(reverse=True)
        out("  deepest: " + ", ".join(f"{os.path.basename(r)} {d} B" for d, r in rows[:5]))
        over = sum(1 for d, r in rows if d > room)
        out(f"  {len(rows) - over} of {len(rows)} modules within {room} B")
    if notes:
        out(f"  stack, reported only ({t['stack_report_only']}):")
        for x in notes:
            out(f"    {x}")
    return fails


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("targets", nargs="*")
    p.add_argument("--only", choices=["stack", "writes"])
    p.add_argument("--build", action="store_true")
    p.add_argument("--list", action="store_true")
    p.add_argument("--selftest", action="store_true")
    a = p.parse_args(argv)
    if a.selftest:
        from fwcheck import selftest
        return selftest.main()
    if a.list or not a.targets:
        for n, t in TARGETS.items():
            print(f"{n:22} {t.get('elf') or t.get('elfs') or t.get('sources')}")
        return 0
    bad = 0
    for n in a.targets:
        t = TARGETS.get(n)
        if t is None:
            print(f"no target {n} (--list)")
            return 2
        if a.build:
            run_build(t)
        if "sources" in t:
            fails = check_modules(n, t, a.only, print)
        else:
            fails, _ = check_image(n, t, a.only, print)
        if fails:
            bad = 1
            print(f"{n}: FAILED")
            for x in fails:
                print(f"  - {x}")
        else:
            print(f"{n}: ok")
    return bad


if __name__ == "__main__":
    sys.exit(main())
