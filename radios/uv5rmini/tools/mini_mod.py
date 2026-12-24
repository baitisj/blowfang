#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""UV-5R Mini RAM modules: build one, sign it, send it over the cable and run it
(radios/uv5rmini/mod/mini_mod.h, radios/uv5rmini/system/arena.c, c/common/mod_core.h).

    python3 mini_mod.py build ../mod/hello.c -o hello.m5u      (needs the pi32v2 compiler:
                                                                PI32V2_BIN, as the Makefiles)
    python3 mini_mod.py sign hello.m5u -o hello.m5m [--key-file F] [--serial N]
    python3 mini_mod.py lines hello.m5m                        the cable lines, for a look
    python3 mini_mod.py data table.bin -o table.m5d [--key-file F] [--serial N]
                                                               data an app keeps beside it (image 10)
    python3 mini_mod.py selftest                               no compiler, no radio

A module is built for the arena's address in RAM (module.ld), so, unlike the other radios'
modules, it is not position-independent and may have statics that change. `build` writes it
unsigned: mod_core's image (magic M5M) with serial 0 and a tag of zeros, which no radio takes.
`sign` gives it a serial (the time, unless --serial says one: the radio wants each newer than
the last it ran since it started) and the SipHash-2-4 tag under the module key the radio's
image was keyed with when it was staged for the flash (tools/mini_image.py key). So the
compiler is needed where modules are built, and the key only where they are sent.

`tools/mini_system.py PORT mod FILE` signs (an unsigned file), sends and runs one.

Image 10 keeps apps in the settings flash (system/store.c): a module sent with `send` (BFML,
BFMD, no BFMR) and kept with "BFMS n NAME", and data for it (`data`: magic M5D, its length, a
serial, the bytes, the SipHash-2-4 tag under the same key) sent the same way and kept with
"BFMS n" behind the module; `tools/mini_system.py PORT store N NAME FILE [DATA]` does both.
"""
import argparse
import glob
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
sys.path.insert(0, ROOT)
from modem import picmod  # noqa: E402  (the shared signer: SipHash-2-4, mod_core's image)
sys.path.insert(0, HERE)
import pi32_lint  # noqa: E402  (the linked code looked over for the compiler's known faults)

MAGIC = b"M5M"
LEVEL = 1                  # the level a module needs when nothing is said: image 4 runs it
LEVEL_MAX = 8              # the newest image's (mod/mini_mod.h MM_LEVEL): 2 = image 5, hop;
                           # 3 = image 6, the guarded transmitter; 4 = image 7, the radio's
                           # own power limit and its battery; 5 = image 8, Bluetooth in the image;
                           # 6 = image 9, sotto squish in the image and bus_retime;
                           # 7 = image 10, apps in the settings flash and their data (app_data);
                           # 8 = image 14, the preferences (setting)
HDR, TAG = picmod.HDR, picmod.TAG
MOD_DIR = os.path.join(HERE, "..", "mod")
KEY_FILE = "~/.config/sotto/k6-mod.key"
# fw-AC63_BT_SDK at the commit CI fetches (.github/workflows/uv5rmini.yml JL_SDK_COMMIT)
JL_SHA256 = {
    "cpu.a": "ab64317f6f697a804b7c672f5215e5e92d37b9926c19e3714e989b8a02101c4c",
    "btctrler.a": "f63db0097b5d41096b3228ca038898f317694d6d293d1ba48beddfab85778869",
    "crypto_toolbox_Osize.a": "fd52fcc04f5d060fbcdf31dc26f83de4da6df1f7fcad860342312070e4636751",
    "media.a": "dba153b525eb654fd055a4a0e130471f148f835319960bdf28188b7da228a4e9",
}
CHUNK = 96                 # bytes a "BFMD" line carries (the image takes up to 128)
CFLAGS = [
    "--target=pi32v2",
    "-Os",
    "-ffreestanding",
    "-fno-builtin",
    "-ffunction-sections",
    "-fdata-sections",
    "-Wall",
    "-Werror",
]


def arena():
    """(address, size) from mod/mm_arena.h, the one place they are written"""
    text = open(os.path.join(MOD_DIR, "mm_arena.h")).read()
    get = lambda name: int(re.search(r"#define " + name + r"\s+(\w+)", text).group(1), 0)  # noqa: E731
    return get("MM_ARENA"), get("MM_ARENA_SIZE")


def toolchain():
    b = os.environ.get("PI32V2_BIN") or os.path.expanduser("~/tc/pi32v2-llvm-23.1.8-5-linux-x64/bin")
    if not os.path.exists(os.path.join(b, "clang")):
        raise SystemExit(f"no pi32v2 compiler in {b}: set PI32V2_BIN")
    return b


def run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f"{os.path.basename(cmd[0])} failed:\n{r.stdout}{r.stderr}")
    return r.stdout


def jl_libs(names, tmp):
    """JieLi archives by name (btctrler.a), or one member of one (cpu.a:p33.c.o, taken out into
    tmp), from $JL_LIBA (fw-AC63_BT_SDK cpu/br23/liba at the pinned commit; fetched, never
    committed), each archive checked against its pinned SHA-256. A member alone keeps the link
    from pulling in the rest of its archive for references the optimiser drops later."""
    d = os.environ.get("JL_LIBA") or os.path.expanduser("~/jieli/liba")
    out = []
    for n in names:
        lib, _, member = n.partition(":")
        f = os.path.join(d, lib)
        if lib not in JL_SHA256:
            raise SystemExit(f"{lib}: not a JieLi archive this tool knows (JL_SHA256)")
        if not os.path.exists(f):
            raise SystemExit(f"no {f}: set JL_LIBA to fw-AC63_BT_SDK's cpu/br23/liba")
        if hashlib.sha256(open(f, "rb").read()).hexdigest() != JL_SHA256[lib]:
            raise SystemExit(f"{f} is not the pinned {lib}")
        if member:
            run([os.path.join(toolchain(), "llvm-ar"), "x", "--output", tmp, f, member])
            f = os.path.join(tmp, member)
        out.append(f)
    return out


def build(src, defines=(), level=LEVEL, libs=(), keep_elf=None, opt="s"):
    """C source -> the unsigned image, and what the link says: (image, facts). `level`: the
    image level the module needs; it goes into the module's head (an older image refuses it)
    and to the source as MM_NEED_LEVEL. `libs`: JieLi archives linked behind it (jl_libs),
    their bitcode optimised together with the module's own code. facts["lint"]: what
    pi32_lint found in the linked code (the compiler's known faults; nothing, in a sound
    module). `keep_elf`: a place for a copy of the linked ELF. facts["ovl"]: the constants the
    module keeps out of its image (section .mm_ovl, mod/module.ld), b"" for most modules: they
    go to the radio as the app's data (`data`), and the module loads them with api->app_data.
    `opt`: the optimisation level (-Os by default; 2 for a module whose time goes in a few loops,
    larger code for fewer spills: mod/fstv.c)."""
    if not LEVEL <= level <= LEVEL_MAX:
        raise SystemExit(f"a module's level is {LEVEL} to {LEVEL_MAX}")
    defines = [*defines, f"MM_NEED_LEVEL={level}"]
    tc = toolchain()
    base, size = arena()
    with tempfile.TemporaryDirectory() as d:
        ld = os.path.join(d, "module.ld")
        run([os.path.join(tc, "clang"), "-E", "-P", "-x", "c", "-I", MOD_DIR, os.path.join(MOD_DIR, "module.ld"),
             "-o", ld])
        objs = []
        for k, f in enumerate([src, os.path.join(MOD_DIR, "mm_crt.c")]):
            o = os.path.join(d, f"m{k}.o")
            # with JieLi's archives the module is bitcode too, so that the link sees its
            # constants (config_btctler_*) and drops what they switch off
            lto = ["-flto"] if libs else []
            # mod/libc/: string.h's declarations for shared C written for a C library
            flags = [x if x != "-Os" else "-O" + opt for x in CFLAGS]
            run([os.path.join(tc, "clang"), *flags, *lto, "-I", MOD_DIR, "-isystem", os.path.join(MOD_DIR, "libc"),
                 *["-D" + x for x in defines], "-c", f,
                 "-o", o])
            objs.append(o)
        elf, raw = os.path.join(d, "mod.elf"), os.path.join(d, "mod.bin")
        # the compiler's own helpers last (64-bit division for sotto's full encoder, mod/hsfull.c):
        # an archive, so a module that calls none of them links as before
        rt = glob.glob(os.path.join(tc, "..", "lib", "clang", "*", "lib", "pi32v2", "libclang_rt.builtins.a"))
        run([os.path.join(tc, "ld.lld"), "-T", ld, "--gc-sections",
             "--plugin-opt=-pi32v2-large-program", *objs, *jl_libs(libs, d), *rt[:1], "-o", elf])
        run([os.path.join(tc, "llvm-objcopy"), "-O", "binary", "-j", ".text", elf, raw])
        code = open(raw, "rb").read()
        ovl_raw = os.path.join(d, "ovl.bin")
        run([os.path.join(tc, "llvm-objcopy"), "-O", "binary", "-j", ".mm_ovl", elf, ovl_raw])
        ovl = open(ovl_raw, "rb").read() if os.path.exists(ovl_raw) else b""
        found = pi32_lint.lint(run([os.path.join(tc, "llvm-objdump"), "-d", "--no-show-raw-insn", elf]))
        if keep_elf:
            shutil.copyfile(elf, keep_elf)
        syms = {}
        for line in run([os.path.join(tc, "llvm-nm"), elf]).splitlines():
            parts = line.split()
            if len(parts) == 3:
                syms[parts[2]] = int(parts[0], 16)
    start = base + HDR
    if syms["__mm_image_start"] != start or syms["__mm_image_end"] - start != len(code):
        raise SystemExit("the linked module is not one piece at the arena's start")
    entry = syms["mm_entry"] - start
    if not 0 <= entry < len(code) or entry & 1 or len(code) > 0xFFFF:
        raise SystemExit(f"entry {entry:#x} or code length {len(code)} cannot go into the image's head")
    if syms["__mm_bss_end"] > base + size:
        raise SystemExit(f"the module's statics end at {syms['__mm_bss_end']:#x}, past the arena")
    top = max(syms["__mm_bss_end"], syms.get("__mm_ovl_end", 0))
    if top > base + size:
        raise SystemExit(f"the module's kept-out constants end at {top:#x}, past the arena")
    if len(ovl) != syms.get("__mm_ovl_end", 0) - syms.get("__mm_ovl_start", 0):
        raise SystemExit("the kept-out constants (.mm_ovl) are not one piece behind the statics")
    facts = {"code": len(code), "entry": entry, "statics": syms["__mm_bss_end"] - syms["__mm_bss_start"],
             "ram_left": base + size - top, "ovl": ovl}
    facts["level"] = level
    facts["lint"] = found
    return unsigned(code, entry, level), facts


def unsigned(code, entry, level=LEVEL):
    img = picmod.signed_image(code, entry, 0, bytes(16), MAGIC, level=level)
    return img[:-TAG] + bytes(TAG)


def parts(img):
    """(code, entry, serial) of an image, signed or not"""
    if len(img) < HDR + 2 + TAG or img[:3] != MAGIC or img[3] != picmod.ABI:
        raise ValueError("not a Mini module image (M5M)")
    n, entry, serial = struct.unpack_from("<HHI", img, 4)
    if HDR + n + TAG != len(img) or entry >= n or entry & 1:
        raise ValueError("the image's head does not fit its length")
    return img[HDR:HDR + n], entry, serial


def is_signed(img):
    return parts(img)[2] != 0 and img[-TAG:] != bytes(TAG)


def sign(img, key, serial=None):
    code, entry, _ = parts(img)
    if serial is None:
        serial = int(time.time())
    if not 0 < serial <= 0xFFFFFFFF:
        raise ValueError("the serial is 1 to 0xFFFFFFFF")
    return picmod.signed_image(code, entry, serial, key, MAGIC, level=img[12])   # the level it was built for


def crc16(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = (crc << 1 ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


DATA_MAGIC = b"M5D"


def data_blob(data, key, serial=None):
    """data an app keeps beside it in the settings flash (image 10, system/store.c): 16 bytes of
    head (M5D, ABI, its length, a serial), the data, the SipHash-2-4 tag of both under the key"""
    if serial is None:
        serial = int(time.time())
    if not 0 < serial <= 0xFFFFFFFF:
        raise ValueError("the serial is 1 to 0xFFFFFFFF")
    head = DATA_MAGIC + bytes([picmod.ABI]) + struct.pack("<III", len(data), serial, 0)
    signed = head + bytes(data)
    return signed + struct.pack("<Q", picmod.siphash24(key, signed))


def is_data(img):
    return img[:3] == DATA_MAGIC


def lines(img):
    """the upload as the image's loader reads it: each line wants its answer before the next"""
    out = [f"BFML {len(img):04X}"]
    for off in range(0, len(img), CHUNK):
        part = img[off:off + CHUNK]
        out.append(f"BFMD {off:04X} {part.hex().upper()} {crc16(part):04X}")
    out.append("BFMR")
    return out


class Failed(Exception):
    pass


def _answers(port, buf, end):
    """the lines the radio says until `end`"""
    while time.monotonic() < end:
        buf.extend(port.read(256))
        while b"\n" in buf:
            raw, _, rest = bytes(buf).partition(b"\n")
            buf[:] = rest
            yield raw.decode("ascii", "replace").strip()


def _follow(port, buf, end, out, running):
    """A module's run on the cable until `end`: its own lines go to `out`, each with the UTC time
    it came. Returns (how, value, its lines, whether it was seen running): how is "end", "no",
    "hung", or None when `end` came first."""
    own = []
    for ln in _answers(port, buf, end):
        m = re.match(r"BFSY \d+ mod (run|end|no|hung) (-?[0-9A-F]+)$", ln)
        if not m:
            if running and re.match(r"BFSY \d+ wdog late ", ln):
                out(f"   image: {ln}")              # the watchdog's reason, just before it restarts
                continue
            if running and ln.startswith("BFSY "):
                continue                            # the image's own line (its report as it comes back up)
            if running and ln and not ln.startswith("BFM"):      # (the cable's echo of BFMR, BFMX)
                own.append(ln)
                now = time.time()                   # UTC, to the ms: a level test lines these up
                out(f"   module {time.strftime('%H:%M:%S', time.gmtime(now))}.{int(now * 1000) % 1000:03d}: {ln}")
            continue
        what, value = m.group(1), m.group(2)
        if what == "run":
            running = True
            out(f"   running, serial {value}")
        elif what == "no":
            return "no", int(value), [], running
        else:
            # ("hung": the image came back up after the watchdog; its report line is not the module's)
            return what, int(value, 16), own, running
    return None, 0, own, running


def stop(port, out=print, wait_s=12.0):
    """Asks the module that runs to stop ("BFMX") and follows it to its end: ("end", what it
    returned, its last lines), ("hung", the serial, lines) when it would not stop and the watchdog
    ended it, or ("none", 0, []) when nothing answered: no module was running."""
    buf = bytearray()
    port.write(b"BFMX\r\n")
    port.flush()
    how, value, own, _ = _follow(port, buf, time.monotonic() + wait_s, out, True)
    return (how, value, own) if how in ("end", "hung") else ("none", 0, [])


def upload(port, img, out=print, run_s=120.0, line_s=2.0, tries=3, stay=False):
    """Sends the image and runs it (run_s: how long its run may take; each of its lines goes to
    `out` with the UTC time it came). Returns (how it ended, value, the module's own lines):
    ("end", what the module returned, lines), ("no", the refusal's code, []), or ("hung",
    the serial the image said after it came back up, lines). With `stay`, a module still running
    after run_s is left running: ("running", 0, its lines so far); `stop` ends it later. Failed
    when the radio does not answer or will not take a line. port: an open pyserial port at 9600
    (or a stand-in)."""
    buf = bytearray()
    said = _said(port, buf)
    send(port, img, buf, said, line_s, tries)
    port.write(b"BFMR\r\n")
    port.flush()
    how, value, own, running = _follow(port, buf, time.monotonic() + run_s, out, False)
    if how:
        return how, value, own
    if running and stay:
        return "running", 0, own
    raise Failed("the module did not end and the image did not come back" if running
                 else "no answer to BFMR")


def _said(port, buf):
    def said(pattern, end):
        for ln in _answers(port, buf, end):
            m = re.match(r"BFSY \d+ " + pattern + "$", ln)
            if m:
                return m
        return None
    return said


def send(port, img, buf=None, said=None, line_s=2.0, tries=3):
    """Sends `img` into the arena line by line (BFML, BFMD), each line again until it is taken,
    and asks for nothing more: BFMR runs it, "BFMS n" keeps it (image 10). Failed when the radio
    does not answer or will not take a line."""
    buf = bytearray() if buf is None else buf
    said = said or _said(port, buf)
    ups = lines(img)
    sent = 0
    for ln in ups[:-1]:
        for _ in range(tries):
            port.write((ln + "\r\n").encode())
            port.flush()
            kind = "ml" if ln.startswith("BFML") else "md"
            m = said(kind + r" ([0-9A-F]{5}) (ok|no)", time.monotonic() + line_s)
            if m and m.group(2) == "ok":
                want = len(img) if kind == "ml" else min(sent + CHUNK, len(img))
                if int(m.group(1), 16) != want:
                    raise Failed(f"the radio says {m.group(1)} after {ln[:10]}, not {want:05X}")
                sent = 0 if kind == "ml" else want
                break
            if m:
                raise Failed(f"the radio will not take {ln[:10]}: {m.group(0)}")
        else:
            raise Failed(f"no answer to {ln[:10]} in {tries} tries: no arena image on the cable?")


def store(port, img, slot, name="", line_s=2.0, tries=3, keep_s=20.0):
    """Sends a module or data (`data_blob`) and keeps it as app `slot` (1..7) in the settings
    flash (image 10): the length kept, or Failed with the image's refusal"""
    buf = bytearray()
    said = _said(port, buf)
    send(port, img, buf, said, line_s, tries)
    port.write(f"BFMS {slot}{' ' + name if name else ''}\r\n".encode())
    port.flush()
    m = said(rf"ms {slot} (ok ([0-9A-F]{{6}})|no (-\d+))", time.monotonic() + keep_s)
    if not m:
        raise Failed(f"no answer to BFMS {slot}: an image before 10?")
    if m.group(3):
        raise Failed(f"app {slot} not kept: {m.group(3)} ({STORE_REFUSALS.get(int(m.group(3)), 'a code this tool does not know')})")
    return int(m.group(2), 16)


def apps(port, wait_s=3.0):
    """the apps kept (image 10): {slot: name}, "-" for none; None when nothing answered"""
    buf = bytearray()
    port.write(b"BFMQ\r\n")
    port.flush()
    m = _said(port, buf)(r"apps((?: \d=\S+)+)", time.monotonic() + wait_s)
    if not m:
        return None
    return {int(k): v for k, v in (x.split("=", 1) for x in m.group(1).split())}


def launch(port, slot, out=print, run_s=120.0, stay=False):
    """runs app `slot` as the launcher does ("BFMA n"): as `upload` returns, or ("no", code, [])"""
    buf = bytearray()
    port.write(f"BFMA {slot}\r\n".encode())
    port.flush()
    m = _said(port, buf)(rf"app {slot} (no (-\d+)|\S+)", time.monotonic() + 5.0)
    if not m:
        raise Failed(f"no answer to BFMA {slot}: an image before 10?")
    if m.group(2):
        return "no", int(m.group(2)), []
    how, value, own, running = _follow(port, buf, time.monotonic() + run_s, out, False)
    if how:
        return how, value, own
    if running and stay:
        return "running", 0, own
    raise Failed("the app did not end and the image did not come back")


STORE_REFUSALS = {-1: "nothing whole was loaded first", -3: "its head is wrong for this image", -4: "the tag is "
                  "wrong: not signed with this radio's key", -5: "this image has no module key", -7: "the upper "
                  "megabyte of the settings flash was not blank the first time: never written", -8: "the flash "
                  "did not take an erase or a write", -9: "the flash read back wrong", -10: "no app in that place "
                  "(data goes behind an app)", -11: "too large for its place", -12: "not a place 1 to 7, or data "
                  "there already (keep the module again first)"}
REFUSALS = {-1: "not all of it arrived", -3: "its head is wrong for this image", -4: "the tag is wrong: not signed "
            "with this radio's key", -5: "this image has no module key (it was not keyed when it was staged)",
            -6: "its serial is not newer than the last module this radio ran"}


def selftest():
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    code = bytes(range(200)) + bytes(57)
    img = unsigned(code, 12)
    key = bytes(range(16))
    check("an unsigned image: the head, the code, a tag of zeros, serial 0",
          img[:4] == b"M5M\x01" and parts(img) == (code, 12, 0) and not is_signed(img) and len(img) == 16 + 257 + 8)
    s = sign(img, key, 77)
    check("signed: the serial in the head, the tag SipHash-2-4 of head and code",
          is_signed(s) and parts(s) == (code, 12, 77)
          and struct.unpack("<Q", s[-8:])[0] == picmod.siphash24(key, s[:-8]) and sign(s, key, 77) == s)
    check("a serial from the clock when none is given", parts(sign(img, key))[2] > 1_700_000_000)
    ls = lines(s)
    check("the cable lines: the length, 96 bytes a line with their CRC, the run",
          ls[0] == "BFML 0119" and ls[-1] == "BFMR" and len(ls) == 5 and ls[1].startswith("BFMD 0000 4D354D01")
          and all(len(x) <= 4 + 1 + 4 + 1 + 192 + 1 + 4 for x in ls)
          and bytes.fromhex("".join(x.split()[2] for x in ls[1:-1])) == s
          and ls[2].split()[1] == "0060" and ls[1].split()[3] == f"{crc16(s[:96]):04X}")
    for wrong in (b"M5M\x01" + bytes(8), b"U2M\x01" + img[4:], img[:-1]):
        try:
            parts(wrong)
            check("a wrong image is told", False)
        except ValueError:
            pass

    class Radio:
        """a stand-in for the arena image on a cable that echoes"""

        def __init__(self, how="end", deaf=0, lose=()):
            self.how, self.deaf, self.lose = how, deaf, set(lose)
            self.pending, self.got, self.want, self.n = b"", bytearray(), 0, 0
            self.apps = {}

        def write(self, data):
            self.pending += data
            ln = data.decode().strip()
            self.n += 1
            if self.n <= self.deaf or self.n in self.lose:
                return
            if ln.startswith("BFML"):
                self.want, self.got = int(ln.split()[1], 16), bytearray()
                self.say(f"ml {self.want:05X} ok")
            elif ln.startswith("BFMD"):
                _, off, data_hex, crc = ln.split()
                part = bytes.fromhex(data_hex)
                if int(off, 16) == len(self.got) and int(crc, 16) == crc16(part):
                    self.got += part
                    self.say(f"md {len(self.got):05X} ok")
                elif int(off, 16) + len(part) == len(self.got):
                    self.say(f"md {len(self.got):05X} ok")
                else:
                    self.say(f"md {len(self.got):05X} no")
            elif ln.startswith("BFMS "):
                slot = int(ln.split()[1])
                if not self.got or (is_data(self.got) and slot not in self.apps):
                    self.say(f"ms {slot} no -10")
                    return
                if not is_data(self.got):
                    self.apps[slot] = (ln.split() + ["-"])[2].upper()
                self.say(f"ms {slot} ok {len(self.got):06X}")
            elif ln == "BFMQ":
                self.say("apps" + "".join(f" {i}={self.apps.get(i, '-')}" for i in range(1, 8)))
            elif ln.startswith("BFMA "):
                slot = int(ln.split()[1])
                if slot not in self.apps:
                    self.say(f"app {slot} no -10")
                    return
                self.say(f"app {slot} {self.apps[slot]}")
                self.say("mod run 0000004D")
                self.say("mod end 00005AFE")
            elif ln == "BFMR":
                if self.how == "no":
                    self.say("mod no -4")
                    return
                self.say("mod run 0000004D")
                self.pending += b"hello from a module\r\nrf 4829\r\n"
                if self.how == "end":
                    self.say("mod end 00005AFE")
                elif self.how == "hung":
                    self.say("4 rf=4829 r30=BFF1 key=FF ptt=0", raw=True)
                    self.say("mod hung 0000004D")

        def say(self, text, raw=False):
            self.pending += (("BFSY " if raw else "BFSY 4 ") + text + "\r\n").encode()

        def flush(self):
            pass

        def read(self, n):
            out, self.pending = self.pending[:n], self.pending[n:]
            if not out:
                time.sleep(0.005)
            return out

    quiet = lambda *_: None  # noqa: E731
    r = Radio()
    got = upload(r, s, quiet, 0.5, 0.1)
    check("an upload: every byte arrives, the module's lines and what it returned come back",
          bytes(r.got) == s and got == ("end", 0x5AFE, ["hello from a module", "rf 4829"]))
    r = Radio(lose={3})
    got = upload(r, s, quiet, 0.5, 0.05)
    check("a line the radio did not hear is sent again", bytes(r.got) == s and got[0] == "end" and r.n == len(ls) + 1)
    check("a refusal is a refusal, with its code", upload(Radio("no"), s, quiet, 0.5, 0.1) == ("no", -4, []))
    got = upload(Radio("hung"), s, quiet, 0.5, 0.1)
    check("a module the watchdog ended: the image says so when it is back up",
          got == ("hung", 0x4D, ["hello from a module", "rf 4829"]))
    for how, deaf in (("silent", 99), ("lost", 0)):
        try:
            upload(Radio(how, deaf), s, quiet, 0.2, 0.05, 2)
            check("no radio, or a module that never ends, is a failure", False)
        except Failed:
            pass
    check("the arena's place is read from the header", arena() == (0x10000, 0x16000))
    blob = data_blob(bytes(range(100)), key, 9)
    check("data: M5D, its length, the serial, the bytes, the tag of all that",
          blob[:4] == b"M5D\x01" and struct.unpack_from("<III", blob, 4) == (100, 9, 0) and blob[16:-8] == bytes(range(100))
          and struct.unpack("<Q", blob[-8:])[0] == picmod.siphash24(key, blob[:-8]) and is_data(blob) and not is_data(s))
    r = Radio()
    check("an app kept: the module, then its data, and the list says so",
          store(r, s, 3, "hello", 0.1) == len(s) and store(r, blob, 3, line_s=0.1) == len(blob)
          and apps(r, 0.3) == {1: "-", 2: "-", 3: "HELLO", 4: "-", 5: "-", 6: "-", 7: "-"})
    try:
        store(Radio(), blob, 4, line_s=0.1)
        check("data for a place with no app is refused", False)
    except Failed as e:
        check("data for a place with no app is refused", "-10" in str(e))
    check("an app run as the launcher runs it", launch(r, 3, quiet, 0.5) == ("end", 0x5AFE, [])
          and launch(r, 5, quiet, 0.5) == ("no", -10, []))
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def station_defines(call):
    """Generate both the Mini link ID and PigAlarm's low-bit-first tone sequence."""
    if not re.fullmatch(r"[A-Z0-9]{5}", call):
        raise ValueError("the Mini link packet has exactly five alphanumeric callsign bytes")
    codes = dict(zip("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", (
        ".- -... -.-. -.. . ..-. --. .... .. .--- -.- .-.. -- -. --- .--. --.- .-. ... - ..- ...- .-- -..- -.--"
        " --.. ----- .---- ..--- ...-- ....- ..... -.... --... ---.. ----."
    ).split()))
    letters = [codes[c] for c in call]
    ids = [int("1" + s.replace(".", "0").replace("-", "1"), 2) for s in letters]
    units = "".join("0".join("1" if dot == "." else "111" for dot in s) + "000" for s in letters)
    words = [hex(int(units[i:i+32][::-1], 2)) + "u" for i in range(0, len(units), 32)]
    # Leave 200 ms for the lead within link_many_now's 2900 ms ID budget.
    unit_ms = min(48, 2700 // len(units))
    return [f'ML_CALL="{call}"', f'CHAT_CALL="{call}-5"', f"LINK_MCW_UNIT_MS={unit_ms}u",
            "LINK_ID_CODES={" + ",".join(map(str, ids)) + "}", f"P16_CW_N={len(units)}",
            "P16_CW_WORDS={" + ",".join(words) + "}"]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("src")
    b.add_argument("--callsign", help="five-character Mini link ID for chatimg, hsduplex and pignus (16-FSK)")
    b.add_argument("-o", "--out", required=True)
    b.add_argument("-D", dest="defines", action="append", default=[])
    b.add_argument("--jl-lib", dest="libs", action="append", default=[],
                   help="a JieLi archive, or ARCHIVE:MEMBER, to link behind the module (btctrler.a, cpu.a:p33.c.o), from $JL_LIBA")
    b.add_argument("--level", type=int, default=LEVEL,
                   help=f"the image level the module needs ({LEVEL}: image 4 on; 2: image 5 on, hop; "
                        f"3: image 6 on, tx_on; 4: image 7 on, tx_pa_max and batt; 5: image 8 on, bt; "
                        f"6: image 9 on, enc and bus_retime; 7: image 10 on, app_data; {LEVEL_MAX}: image 14 on, setting)")
    b.add_argument("--lint", choices=["fail", "expect", "off"], default="fail",
                   help="what to do when the linked code shows one of the compiler's known faults "
                        "(pi32_lint.py): fail (no file is written), expect (a test module that "
                        "carries one on purpose: the build fails if none is found), off")
    b.add_argument("--elf", help="keep a copy of the linked ELF here")
    b.add_argument("--opt", choices=["s", "z", "1", "2", "3"], default="s",
                   help="the compiler's optimisation level: -Os (default) or another")
    b.add_argument("--ovl", help="the constants kept out of the image (.mm_ovl), raw, here: the app's data"
                                 " (sign it with `data`); a module that has some needs this")
    s = sub.add_parser("sign")
    s.add_argument("image")
    s.add_argument("-o", "--out", required=True)
    s.add_argument("--key-file", default=KEY_FILE)
    s.add_argument("--serial", type=lambda x: int(x, 0))
    d = sub.add_parser("data")
    d.add_argument("data")
    d.add_argument("-o", "--out", required=True)
    d.add_argument("--key-file", default=KEY_FILE)
    d.add_argument("--serial", type=lambda x: int(x, 0))
    ln = sub.add_parser("lines")
    ln.add_argument("image")
    sub.add_parser("selftest")
    a = ap.parse_args()
    if a.cmd == "selftest":
        return selftest()
    if a.cmd == "build":
        if a.callsign is not None:
            src = os.path.basename(a.src)
            if src not in ("chatimg.c", "hsduplex.c", "pignus.c") or (
                    src == "pignus.c" and "PIG_16FSK=1" not in a.defines):
                ap.error("--callsign supports chatimg, hsduplex and pignus with PIG_16FSK=1")
            try:
                a.defines.extend(station_defines(a.callsign.upper()))
            except ValueError as exc:
                ap.error(str(exc))
        img, facts = build(a.src, a.defines, a.level, a.libs, a.elf, a.opt)
        found = facts["lint"]
        if found and a.lint == "fail":
            raise SystemExit(f"{a.src}: the linked code would run wrongly on the radio (pi32_lint; README "
                             f"\"Compiler faults\"), nothing written:\n{pi32_lint.report(found)}")
        if not found and a.lint == "expect":
            raise SystemExit(f"{a.src}: --lint expect, but the linked code shows none of the compiler's faults")
        if facts["ovl"] and not a.ovl:
            raise SystemExit(f"{a.src}: keeps {len(facts['ovl'])} bytes of constants out of its image: --ovl FILE")
        if a.ovl:
            open(a.ovl, "wb").write(facts["ovl"])
            print(f"{a.ovl}: {len(facts['ovl'])} bytes kept out of the image (the app's data)")
        open(a.out, "wb").write(img)
        print(f"{a.out}: {len(img)} bytes unsigned, level {facts['level']} (code {facts['code']}, entry {facts['entry']:#x}, statics "
              f"{facts['statics']}, {facts['ram_left']} bytes of the arena left for it)")
        if found and a.lint == "expect":
            print(f"{a.out}: carries {len(found)} of the compiler's faults, as expected:\n{pi32_lint.report(found)}")
        return 0
    if a.cmd == "data":
        out = data_blob(open(a.data, "rb").read(), picmod.read_key(a.key_file), a.serial)
        open(a.out, "wb").write(out)
        print(f"{a.out}: {len(out)} bytes, {len(out) - 24} of data, signed")
        return 0
    img = open(a.image, "rb").read()
    if a.cmd == "sign":
        out = sign(img, picmod.read_key(a.key_file), a.serial)
        open(a.out, "wb").write(out)
        print(f"{a.out}: {len(out)} bytes, serial {parts(out)[2]}")
        return 0
    print("\n".join(lines(img)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
