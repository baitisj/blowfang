"""PigAlarm's per-owner settings block (c/common/pigcfg.h): the call sign, the repeater's input and
PL (the Mini's relay, radios/uv5rmini/mod/pignus.c -D PIG_16FSK=1) and the repeater's output (the
K6's receiver, c/k6/mod/pig16alrx.c). Jeff 2026-12-22, for the release: "Move to settings first",
so one set of release files serves every owner.

Each module carries one 28-byte block, found by its magic "PIGCFG1\\0". The release ships it unset
(sum 0) and the module then runs on the defaults (AG7EW, 440.850 MHz, PL 100.0 Hz, 145.750 MHz).
The installer writes the owner's values and the sum into the module's code bytes before it signs
them, as it writes the owner's key into an image. This file is that step for Python; the web
flasher does the same in JavaScript.

  python -m modem.pigcfg show MODULE
  python -m modem.pigcfg set MODULE OUT --call KD7ABC --up 442.100 --down 146.880 --pl 103.5

MODULE is the module's unsigned code (k6mod.build's bytes, or mini_mod.py build's image). --pl 0
means no PL. Frequencies are in MHz (a number above 10,000 is taken as Hz).
SPDX-License-Identifier: MIT"""
import argparse
import re
import struct
import sys

MAGIC = b"PIGCFG1\0"
SIZE = 28
CALL_MAX = 7
UP = (420_000_000, 450_000_000)       # the Mini sends on 70 cm only (the image's tx_on)
DOWN = (18_000_000, 1_300_000_000)    # the K6's receiver
PL = (670, 2541)                      # tenths of a Hz; 0 for none
DEFAULTS = dict(call="AG7EW", up_hz=440_850_000, down_hz=145_750_000, pl_dhz=1000)


class PigCfgError(ValueError):
    pass


def checksum(block):
    """pigcfg.h's pigcfg_sum: bytes 8..25, each times its place, from 0x5047; never 0"""
    s = 0x5047
    for i in range(8, 26):
        s += block[i] * (i - 7)
    s &= 0xFFFF
    return s or 1


def find(code):
    """the block's offset in a module's code: exactly one, 4-byte aligned"""
    hits = [m.start() for m in re.finditer(re.escape(MAGIC), bytes(code))]
    if len(hits) != 1:
        raise PigCfgError(f"{len(hits)} settings blocks in the module (want 1): "
                          "is this pignus -D PIG_16FSK=1 or pig16alrx?")
    off = hits[0]
    if off % 4 or off + SIZE > len(code):
        raise PigCfgError(f"the settings block at {off} is misplaced")
    return off


def check(call, up_hz, down_hz, pl_dhz):
    call = call.upper()
    if not re.fullmatch(r"[A-Z0-9/]{3,7}", call) or not re.search(r"[0-9]", call):
        raise PigCfgError(f"call sign {call!r}: 3 to 7 of A-Z, 0-9 and /, with a digit")
    if not UP[0] <= up_hz <= UP[1]:
        raise PigCfgError(f"repeater input {up_hz} Hz: the Mini sends on 420-450 MHz only")
    if not DOWN[0] <= down_hz <= DOWN[1]:
        raise PigCfgError(f"repeater output {down_hz} Hz: outside the K6's 18-1300 MHz")
    if pl_dhz and not PL[0] <= pl_dhz <= PL[1]:
        raise PigCfgError(f"PL {pl_dhz / 10} Hz: 67.0 to 254.1 Hz, or 0 for none")
    return call


def read(code):
    """the block's values, and whether they are set (a good sum) or the module's defaults"""
    off = find(code)
    b = bytes(code[off:off + SIZE])
    call = b[8:16].split(b"\0")[0].decode("ascii", "replace")
    up, down, pl, s = struct.unpack_from("<IIHH", b, 16)
    good = s != 0 and s == checksum(b)
    try:
        check(call, up, down, pl)
    except PigCfgError:
        good = False
    return dict(call=call, up_hz=up, down_hz=down, pl_dhz=pl, set=good, offset=off)


def write(code, call, up_hz, down_hz, pl_dhz):
    """a copy of the module's code with the owner's values and the sum in its block"""
    call = check(call, int(up_hz), int(down_hz), int(pl_dhz))
    out = bytearray(code)
    off = find(out)
    b = bytearray(out[off:off + SIZE])
    b[8:16] = call.encode("ascii").ljust(8, b"\0")
    struct.pack_into("<IIH", b, 16, int(up_hz), int(down_hz), int(pl_dhz))
    struct.pack_into("<H", b, 26, checksum(b))
    out[off:off + SIZE] = b
    return bytes(out)


def hz(text):
    v = float(text)
    return int(round(v if v > 10_000 else v * 1e6))


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("show")
    s.add_argument("module")
    w = sub.add_parser("set")
    w.add_argument("module")
    w.add_argument("out")
    w.add_argument("--call", required=True)
    w.add_argument("--up", type=hz, required=True, help="the repeater's input, MHz (the Mini sends here)")
    w.add_argument("--down", type=hz, required=True, help="the repeater's output, MHz (the K6 listens here)")
    w.add_argument("--pl", type=float, required=True, help="the input's PL in Hz, 0 for none")
    a = ap.parse_args(argv)
    try:
        code = open(a.module, "rb").read()
        if a.cmd == "show":
            v = read(code)
        else:
            out = write(code, a.call, a.up, a.down, int(round(a.pl * 10)))
            open(a.out, "wb").write(out)
            v = read(out)
    except PigCfgError as e:
        print(f"pigcfg: {e}", file=sys.stderr)
        return 1
    print(f"call={v['call']} up={v['up_hz']} down={v['down_hz']} pl={v['pl_dhz'] / 10:.1f} "
          f"{'set' if v['set'] else 'unset (the defaults run)'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
