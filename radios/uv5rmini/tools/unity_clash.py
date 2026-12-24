#!/usr/bin/env python3
"""File-scope names two groups of C files both define, for modules built as one translation
unit (mod/chatkbd.c: ble.c and mod/bt/* with chat.c). C quietly merges two tentative
definitions of one name (`static u32 t_start;` in each) into one variable, which ended the
first keyboard chat run on the radio at once (job mini-chatkbd-8e7e9a6-a, 2026-12-08); a
second function of one name at least fails the build. A rough reading of top-level `static`
lines (no preprocessor), so it may name too many, never too few of those written plainly.
Each side is its files and every file they #include "..." (followed whatever the #if around
it); files both sides reach (shared headers, guarded) are left out of the comparison.

  python3 tools/unity_clash.py mod/ble.c -- mod/chat.c

Exit 1 and the names when the groups share one."""
import os
import re
import sys


def names(files):
    out = {}
    for f in files:
        depth = 0
        text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), open(f, errors="replace").read(), flags=re.S)
        for ln in text.splitlines():
            s = re.sub(r"//.*", "", ln)
            s = re.sub(r'"(?:\\.|[^"\\])*"', '""', s)
            if depth == 0 and re.match(r"\s*static\b", s):
                head = s.split("=")[0]
                if "(" in head:
                    m = re.search(r"([A-Za-z_]\w*)\s*\(", head)
                    if m:
                        out.setdefault(m.group(1), f)
                else:
                    body = re.sub(r"\[[^\]]*\]", "", s.split(";")[0])
                    body = re.sub(r"=[^,]*", "", body)
                    for part in body.split(","):
                        m = re.findall(r"[A-Za-z_]\w*", part)
                        if m and m[-1] != "struct":
                            out.setdefault(m[-1], f)
            depth += s.count("{") - s.count("}")
    return out


def closure(roots):
    seen, todo = [], [os.path.normpath(r) for r in roots]
    while todo:
        f = todo.pop(0)
        if f in seen or not os.path.exists(f):
            continue
        seen.append(f)
        for inc in re.findall(r'^\s*#\s*include\s+"([^"]+)"', open(f, errors="replace").read(), re.M):
            todo.append(os.path.normpath(os.path.join(os.path.dirname(f), inc)))
    return seen


def main(argv):
    if "--" not in argv:
        print(__doc__)
        return 2
    k = argv.index("--")
    fa, fb = closure(argv[:k]), closure(argv[k + 1:])
    a, b = names([f for f in fa if f not in fb]), names([f for f in fb if f not in fa])
    both = sorted(set(a) & set(b))
    for n in both:
        print(f"unity_clash: {n} is defined in {a[n]} and in {b[n]}")
    if not both:
        print(f"unity_clash: none ({len(a)} and {len(b)} file-scope names)")
    return 1 if both else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
