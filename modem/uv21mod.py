"""UV-21 Pro RAM modules: build one, sign it, and load it over the cable or the air
(radios/uv21/base/umod.c, radios/uv21/mod/uv21_mod.h, c/common/mod_core.h).

  python -m modem.uv21mod build radios/uv21/mod/hello.c -o hello.u2m
  python -m modem.uv21mod build radios/uv21/mod/regsweep.c -D SW_REG=0x1F -D SW_VALS=0x1657,0xC65A \\
      -D SW_HZ=439500000 -o sweep.u2m
  python -m modem.uv21mod run /dev/ttyUSB2 radios/uv21/mod/hello.c --log run.txt
  python -m modem.uv21mod air radios/uv21/mod/hello.c -o hello.wav --cw-id AG7EW
      (over the air, for speaker and mic tests with the cable out: XL module chunks at D/2400
      for the port's sotto receiver, armed with `sotto --seconds 0` or SURF's long 0)
  python -m modem.uv21mod sotto /dev/ttyUSB2 --hz 440850000 --seconds 60 --log so.txt   ([S12] the
      port's built-in sotto 1200 receiver: `um s`, then its "so" lines)

Built with clang for the Cortex-M4 without FPU, -fropi, and checked position-independent the
same way as the K6's and the UV-380's (linked at two addresses, the bytes must match). Signed
the K6's way (Jeff 2026-11-30): mod_core's image, magic U2M, SipHash-2-4 under the module key the
radio's image was keyed with when it was flashed (uv21_kdh.py flash --key-file), and a serial
newer than the last module the radio ran this boot (--serial-file keeps them growing).
SPDX-License-Identifier: MIT
"""
import argparse
import os
import re
import struct
import sys
import time
import zlib

from . import picmod

ABI = 2                  # um_api_t's ABI (`um ?` says it); the image's header carries mod_core's
MAGIC = b"U2M"           # umod.rs MAGIC, uv21_sotto.c UV21_MOD_MAGIC: modules for this table
LEVEL = 1
HDR = picmod.HDR
TAG = picmod.TAG
ROOM = 12288              # umod.rs ROOM: header, code, tag and the module's RAM
RAM_MIN = 256             # umod.rs RAM_MIN: a module gets at least this much RAM above its image
KEY_FILE = "~/.config/sotto/k6-mod.key"
SERIAL_FILE = "~/.config/blowfang/uv21-mod-serial"
XL = 128                  # the air chunks' packet length (profile XL)
AIR_BAUD = 2400           # the sotto receiver's D/2400 rung
CHUNK = 48               # bytes a "um w" line carries
ENTRY = "um_main"
ROOT = picmod.ROOT
MOD_DIR = os.path.join(ROOT, "radios", "uv21", "mod")
LINK = os.path.join(MOD_DIR, "module.ld")
CFLAGS = [
    "--target=thumbv7em-none-eabi",
    "-mcpu=cortex-m4",
    "-mfloat-abi=soft",
    *picmod.COMMON_CFLAGS,
    "-I" + MOD_DIR,
]
# a -D setting: a C name, then a number or a list of up to 32 numbers (hex or decimal)
DEFINE = re.compile(r"[A-Z][A-Z0-9_]{0,23}=(0x[0-9A-Fa-f]{1,8}|[0-9]{1,10})(,(0x[0-9A-Fa-f]{1,8}|[0-9]{1,10})){0,31}")


def build(src, defines=()):
    """C source and -D settings ("NAME=VALUE") -> (code bytes, entry offset)."""
    for d in defines:
        if not DEFINE.fullmatch(d):
            raise ValueError(f"-D {d}: NAME=number or NAME=n1,n2,... (hex or decimal)")
    return picmod.build(src, cflags=CFLAGS + ["-D" + d for d in defines], link=LINK, entry_sym=ENTRY)


def image(code, entry, serial, key, level=LEVEL):
    """mod_core's image: the 16-byte header (U2M, 1, code length, entry offset into the code,
    serial, level), the code and its SipHash-2-4 tag under key"""
    code = bytes(code)
    if entry >= len(code) or entry & 1:
        raise ValueError("bad entry offset")
    n = HDR + len(code) + TAG
    if n > ROOM - RAM_MIN:
        raise ValueError(f"module {n} bytes: {ROOM - RAM_MIN} at most (the rest is its RAM)")
    return picmod.signed_image(code, entry, serial, key, MAGIC, level=level)


def air_packets(img, xfer):
    """The image as the K6's whitened 0xAB module chunks in XL packets (c/common/mod_rx.h takes
    them in the sotto receiver's listen)"""
    from . import k6mod
    return k6mod.packets(img, xfer, XL)


def air_audio(img, xfer, copies=2, rate=48000, level=0.5, cw_id=None, extra=()):
    """The chunks, each sent copies times, as D/2400 audio for a transmitter's FM input (the
    sotto receiver's rung; modem.k6 tx's PHY and preambles). extra: more modem.k6 tx options."""
    import argparse
    from . import k6
    p = argparse.ArgumentParser()
    k6._tx_opts(p)
    a = p.parse_args(["--phy", "D", "--baud", str(AIR_BAUD), "--payload", "XL", "--rate", str(rate),
                      "--level", str(level), *(["--cw-id", cw_id] if cw_id else []), *extra])
    return k6.build_audio(air_packets(img, xfer) * copies, a, a.rate), a.rate


def crc16_xmodem(data):
    crc = 0
    for b in data:
        crc ^= b << 8
        for _ in range(8):
            crc = (crc << 1 ^ 0x1021) & 0xFFFF if crc & 0x8000 else (crc << 1) & 0xFFFF
    return crc


def lines(img):
    """The upload, as the console lines umod.rs reads (each wants its "um ok" before the next)"""
    out = [f"um b {len(img):04x}"]
    for off in range(0, len(img), CHUNK):
        part = img[off:off + CHUNK]
        out.append(f"um w {off:04x} {part.hex()} {crc16_xmodem(part):04x}")
    out.append(f"um r {zlib.crc32(img) & 0xFFFFFFFF:08x}")
    return out


class Failed(Exception):
    pass


def upload(port, img, log=print, run_timeout=120.0, line_timeout=2.0, tries=8):
    """Sends the image and runs it; returns (the module's lines, its return value). port: an open
    pyserial port at 115200 (the radio in SURF). Each line is sent up to `tries` times: a line the
    radio got wrong changes nothing there (it answers "um bad ..."), and on 2026-12-25 the UV-21's
    cable garbled a third of the lines for a while (bad hex), more than 3 tries could ride out."""
    rest = [b""]          # what came after the answer (a module's first lines follow "um run")

    def answer(want, timeout):
        end, buf = time.time() + timeout, b""
        while time.time() < end:
            buf += port.read(port.in_waiting or 1)
            while b"\n" in buf:
                ln, buf = buf.split(b"\n", 1)
                t = ln.decode("ascii", "replace").strip()
                if t.startswith("um "):
                    rest[0] = buf
                    return t
        return None

    ups = lines(img)
    for ln in ups[:-1]:
        for _ in range(tries):
            port.write((ln + "\n").encode())
            got = answer("um ", line_timeout)
            if got and got.startswith("um ok"):
                break
            log(f"retry: {ln[:16]} -> {got}")
        else:
            raise Failed(f"no 'um ok' for {ln[:24]}")
    port.write((ups[-1] + "\n").encode())
    got = answer("um ", line_timeout)
    if got != "um run":
        raise Failed(f"run refused: {got}")
    out, end, buf = [], time.time() + run_timeout, rest[0]
    while time.time() < end:
        buf += port.read(port.in_waiting or 1)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            t = ln.decode("ascii", "replace").strip()
            if t.startswith("um end "):
                return out, int(t[7:], 16)
            if t:
                out.append(t)
                log(t)
    raise Failed(f"no 'um end' in {run_timeout} s")


def sotto(port, hz, seconds, log=print, slack=60.0):
    """[S12] the base's built-in sotto 1200 receiver (radios/uv21/base/sotto.c): `um s` from SURF,
    then its "so" lines until "so ret" (seconds 0: until "so start", the radio left armed); returns them.
    When a signed module came over the air instead ("so mod ok"), it runs after "so ret": its lines
    up to "um end" come back too. port: an open pyserial port at 115200"""
    if not 136_000_000 <= hz <= 520_000_000 or not 0 <= seconds <= 600:
        raise Failed(f"um s {hz} {seconds}: 136-520 MHz and 0-600 s (0: armed, no timeout)")
    port.write(f"um s {hz:08x} {seconds:04x}\n".encode())
    out, end, buf, seen = [], time.time() + seconds + slack, b"", False
    while time.time() < end:
        buf += port.read(port.in_waiting or 1)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            t = ln.decode("ascii", "replace").strip()
            if t.startswith("um bad"):
                raise Failed(f"refused: {t}")
            if t == "um ok s":
                seen = True
            if t.startswith("so "):
                out.append(t)
                log(t)
                if t.startswith("so ret"):
                    if any(o.startswith("so mod ok") for o in out):
                        return out + _air_run(port, buf, log, slack)
                    return out
                if not seconds and t.startswith("so start"):
                    if " cb=1 " not in t + " ":
                        raise Failed(f"no codebook: {t}")
                    return out               # armed: it listens on its own until EXIT
    raise Failed("no 'so ret'" + ("" if seen else " (and no 'um ok s': is the image's SURF running?)"))


def tts(port, hz, log=print, timeout=30.0):
    """Sotto-Micro, the neural voice in the base (radios/uv21/sotto/uv21_tts.c): `um t` from SURF
    says hz through the speaker; its "tt" lines until "tt ret" (the frames, the samples' hash, the
    stack). Fails when the voice's part A isn't in SPI flash (frames=-5: run the ttsspi module).
    port: an open pyserial port at 115200"""
    if not 1_000_000 <= hz <= 999_999_999:
        raise Failed(f"um t {hz}: 1-999 MHz")
    port.write(f"um t {hz:08x}\n".encode())
    out, end, buf, seen = [], time.time() + timeout, b"", False
    while time.time() < end:
        buf += port.read(port.in_waiting or 1)
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            t = ln.decode("ascii", "replace").strip()
            if t.startswith("um bad"):
                raise Failed(f"refused: {t}")
            if t == "um ok t":
                seen = True
            if t.startswith("tt "):
                out.append(t)
                log(t)
                if t.startswith("tt start frames=-"):
                    raise Failed(f"it can't speak: {t}" + (" (no part A: run ttsspi)" if "=-5 " in t + " " else ""))
                if t.startswith("tt ret"):
                    return out
    raise Failed("no 'tt ret'" + ("" if seen else " (and no 'um ok t': is the image's SURF running?)"))


def _air_run(port, buf, log, timeout):
    """After "so ret" with a "so mod ok" before it: the module that came over the air runs now
    (sotto.rs, umod.rs run_air), so read on to its "um end" and return its lines too"""
    out, end = [], time.time() + timeout
    while time.time() < end:
        while b"\n" in buf:
            ln, buf = buf.split(b"\n", 1)
            t = ln.decode("ascii", "replace").strip()
            if t:
                out.append(t)
                log(t)
            if t.startswith("um end ") or t.startswith("um bad"):
                return out
        buf += port.read(port.in_waiting or 1)
    raise Failed(f"a module came over the air but no 'um end' in {timeout:.0f} s")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("source")
    b.add_argument("-D", dest="defines", action="append", default=[])
    b.add_argument("-o", "--out", required=True)
    r = sub.add_parser("run")
    r.add_argument("port")
    r.add_argument("source", help="a .c module, or a built .u2m image")
    r.add_argument("-D", dest="defines", action="append", default=[])
    r.add_argument("--log")
    r.add_argument("--run-timeout", type=float, default=120.0)
    ai = sub.add_parser("air", help="the module as D/2400 audio for the sotto receiver (cable out)")
    ai.add_argument("source", help="a .c module, or a built .u2m image")
    ai.add_argument("-D", dest="defines", action="append", default=[])
    ai.add_argument("-o", "--out", required=True, help="the WAV")
    ai.add_argument("--copies", type=int, default=2, help="send each chunk this many times (default 2)")
    ai.add_argument("--xfer", type=int, help="transfer id 0-255 (default: from the serial)")
    ai.add_argument("--level", type=float, default=0.5, help="peak audio 0..1 (default 0.5)")
    ai.add_argument("--rate", type=int, default=48000)
    ai.add_argument("--cw-id", metavar="CALL", help="a Morse ID after the data")
    for q in (b, r, ai):
        q.add_argument("--key-file", default=KEY_FILE, help=f"the module key (default {KEY_FILE})")
        q.add_argument("--serial", type=int, help="default: the next from --serial-file")
        q.add_argument("--serial-file", default=SERIAL_FILE,
                       help=f"keeps serials growing across runs (default {SERIAL_FILE})")
    so = sub.add_parser("sotto", help="[S12] the port's sotto 1200 receiver: listen on --hz, play, log")
    so.add_argument("port")
    so.add_argument("--hz", type=int, default=440_850_000)
    so.add_argument("--seconds", type=int, default=60)
    so.add_argument("--log")
    tt = sub.add_parser("tts", help="Sotto-Micro in the base says --hz through the speaker, log")
    tt.add_argument("port")
    tt.add_argument("--hz", type=int, default=440_850_000)
    tt.add_argument("--log")
    a = ap.parse_args(argv)
    if a.cmd == "tts":
        import serial
        lg = open(a.log, "a") if a.log else None

        def say_tt(t):
            print(t)
            if lg:
                lg.write(t + "\n")
                lg.flush()
        with serial.Serial(a.port, 115200, timeout=0.1) as port:
            port.reset_input_buffer()
            tts(port, a.hz, log=say_tt)
        return 0
    if a.cmd == "sotto":
        import serial
        lg = open(a.log, "a") if a.log else None

        def say_so(t):
            print(t)
            if lg:
                lg.write(t + "\n")
                lg.flush()
        with serial.Serial(a.port, 115200, timeout=0.1) as port:
            port.reset_input_buffer()
            sotto(port, a.hz, a.seconds, log=say_so)
        return 0
    if a.source.endswith(".u2m"):
        img = open(a.source, "rb").read()
    else:
        code, entry = build(a.source, a.defines)
        serial = a.serial if a.serial is not None else picmod.next_serial(a.serial_file)
        img = image(code, entry, serial, picmod.read_key(a.key_file))
    serial = struct.unpack_from("<I", img, 8)[0]
    if a.cmd == "build":
        open(a.out, "wb").write(img)
        print(f"{a.out}: {len(img)} bytes, serial {serial}")
        return 0
    if a.cmd == "air":
        import numpy as np
        import soundfile as sf
        xfer = a.xfer if a.xfer is not None else serial & 0xFF
        x, fs = air_audio(img, xfer, a.copies, a.rate, a.level, a.cw_id)
        sf.write(a.out, np.clip(x, -1, 1).astype(np.float32), fs, subtype="PCM_16")
        n = len(air_packets(img, xfer))
        print(f"{a.out}: {len(img)} B image, serial {serial}, xfer {xfer}, {n} XL chunks x {a.copies}, "
              f"{len(x) / fs:.1f} s at D/{AIR_BAUD}")
        return 0
    import serial
    log = open(a.log, "a") if a.log else None

    def say(t):
        print(t)
        if log:
            log.write(t + "\n")
            log.flush()
    with serial.Serial(a.port, 115200, timeout=0.1) as port:
        port.reset_input_buffer()
        out, ret = upload(port, img, log=say, run_timeout=a.run_timeout)
    say(f"um end {ret:08x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
