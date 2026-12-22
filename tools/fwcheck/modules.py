"""RAM modules as ELF files, for the checks: the same compile and link as the radio's own builder
(modem/picmod.py build, with the radio's flags from modem/k6mod.py, uv21mod.py or uv380mod.py),
linked once at address 0 and kept, where the builder throws its ELF away after taking the bytes.
SPDX-License-Identifier: MIT
"""
import glob
import re
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)


def builder(name):
    """the radio's module builder: k6mod, uv21mod or uv380mod (modem/)"""
    import importlib
    return importlib.import_module(f"modem.{name}")


def flags_for(b, src, table=None):
    from modem import picmod
    cflags = list(b.CFLAGS)
    if table is not None:
        pass
    opt = picmod.source_opt(src)
    return [("-O" + opt) if f == "-Os" else f for f in cflags]


def mcpu(builder_name):
    """the core the radio's modules are built for (-mcpu= in its flags)"""
    for f in builder(builder_name).CFLAGS:
        if f.startswith("-mcpu="):
            return f.split("=", 1)[1]
    return None


def build_elf(builder_name, src, out_dir, defines=()):
    """src -> path of its module ELF (linked at 0) in out_dir"""
    b = builder(builder_name)
    os.makedirs(out_dir, exist_ok=True)
    stem = os.path.splitext(os.path.basename(src))[0]
    if defines:
        stem += "-" + "-".join(d.replace("=", "_").replace(",", "_") for d in defines)
    obj = os.path.join(out_dir, stem + ".o")
    elf = os.path.join(out_dir, stem + ".elf")
    cflags = flags_for(b, src) + ["-D" + d for d in defines]
    subprocess.run(["clang", *cflags, "-c", src, "-o", obj], check=True)
    subprocess.run(["ld.lld", "-T", b.LINK, "--defsym", "MODULE_BASE=0", "--gc-sections", "--no-undefined",
                    obj, "-o", elf], check=True)
    return elf


def sources(pattern, entry):
    """module sources matching pattern (from the top of the repository) that define entry"""
    out = []
    for p in sorted(glob.glob(os.path.join(ROOT, pattern))):
        text = open(p, errors="replace").read()
        # its own entry, or another module's source included with its own settings (a variant)
        if f"{entry}(" in text or re.search(r'^\s*#\s*include\s+"[^"]+\.c"', text, re.M):
            out.append(p)
    return out
