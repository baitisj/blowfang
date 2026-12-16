#!/usr/bin/env python3
"""The bench's ESP32 boards (first: the Waveshare ESP32-P4-WIFI6-Touch-LCD-5 that runs PigAlarm),
over their own USB serial port, through esptool. The bench runner's esp32.* steps run this
(docs/bench-runner.md, "ESP32 boards"); a job never names a device, the runner finds the port by
its USB ids.

  bench_esp32.py identify --port DEV --out RUNDIR
  bench_esp32.py console  --port DEV --out RUNDIR [--seconds 20] [--no-reset]
  bench_esp32.py backup   --port DEV --out RUNDIR --private DIR --state FILE [--baud 921600]
  bench_esp32.py flash    --port DEV --out RUNDIR --state FILE (--image IMG --sha256 HEX | --restore JOB)
                          [--baud 921600]

identify  esptool's flash_id: the ROM's own answer (chip, revision, flash size, MAC), reached
          through the board's auto-reset lines with no button held, so a later flash or restore
          is hands-free too. Writes identify-esp32.json {"radio": "esp32", "ok", "how",
          "evidence", "chip", "revision", "flash_size", "board", "port", "at"}; "board" is a hash of
          the MAC, never the MAC (results land on a public branch).
console   the board's console for --seconds (its boot log after a reset through the RTS line,
          unless --no-reset) into console.txt, MAC addresses masked. It writes nothing to the board
          but the --send lines (at most SEND_MAX, plain text, each ending CR LF), for an app's own
          console commands such as PigAlarm's "pig thresh 11.0".
backup    the whole flash read into DIR/flash.bin (it stays on hamlet: a vendor's firmware), then
          esptool's verify_flash against the board (the chip hashes its flash again), then
          DIR/backup.json and RUNDIR/backup.json: size, sha256, the partition table, each app's
          description (project, version, ESP-IDF, date) and the framework markers found in each
          app (ESP-Brookesia, LVGL, NimBLE, ...). A verified backup goes into FILE (the state),
          under the board's hash: the way back that a flash needs.
flash     one image at 0x0 (a merged image: idf.py merge-bin), or --restore JOB: that job's backup.
          Refused unless this run's identify-esp32.json names this port, is under 30 minutes old,
          and the state has a verified backup of this very board. A built image must be an
          ESP32-P4 image (its header at 0x2000: magic 0xE9, chip id 18) whose chip revision range
          takes the board's revision, and must fit the board's flash. esptool checks the written
          flash's MD5 itself. Writes RUNDIR/flash.json.

The ROM's download mode lives in mask ROM, which no write can touch, and the board's USB-UART
auto-reset reaches it with no hands; identify proves that path on every job, and a verified
backup restores the board. Standard library only (esptool runs as its own program).
SPDX-License-Identifier: MIT"""
import argparse
import calendar
import fcntl
import hashlib
import json
import os
import re
import select
import shutil
import struct
import subprocess
import sys
import termios
import time

CHIP = "esp32p4"
CHIP_ID = {"esp32p4": 18}            # esp_chip_id_t, in the image's extended header
BOOTLOADER_AT = {"esp32p4": 0x2000}  # where the second-stage bootloader starts
PART_TABLE_AT = 0x8000
ID_MAX_AGE_S = 1800
BAUDS = (
    115200,
    230400,
    460800,
    921600,
    1500000,
    2000000,
)
CONSOLE_MAX_S = 120
CONSOLE_CAP = 256 << 10
# console --send: a few short plain-text lines (Jeff 2026-12-15: the P4's threshold set from the
# bench, PigAlarm's "pig thresh C"); never control bytes, never esptool's own protocol
SEND_MAX = 4
SEND_LEN = 48
SEND_GAP_S = 1.0
SEND_RE = re.compile(r"[A-Za-z0-9 =.,_:+-]{1,%d}" % SEND_LEN)
MAC_RE = re.compile(r"\b([0-9A-Fa-f]{2}[:-]){5}[0-9A-Fa-f]{2}\b")
# what the app images are built with, by strings any build carries; counted, never copied out
MARKERS = {
    "esp-brookesia": rb"(?i)brookesia",
    "brookesia-app-store": rb"(?i)app[ _-]?store",
    "brookesia-bpk": rb"(?i)\.bpk\b",
    "brookesia-usb-service": rb"(?i)brookesia[_-]usb|service[_-]usb",
    "quickjs": rb"(?i)quickjs",
    "jerryscript": rb"(?i)jerryscript",
    "lvgl": rb"(?i)\blvgl\b",
    "lvgl-v8": rb"LVGL[ _]?v?8\.\d",
    "lvgl-v9": rb"LVGL[ _]?v?9\.\d",
    "nimble": rb"(?i)nimble",
    "bluedroid": rb"(?i)bluedroid",
    "esp-hosted": rb"(?i)esp[_-]hosted",
    "wifi-remote": rb"(?i)wifi[_-]remote",
    "elf-loader": rb"(?i)elf[_-]loader",
}
BROOKESIA_VER_RE = re.compile(rb"(?i)brookesia[ _-]?(?:v|version[ :=]*)?(\d+\.\d+(?:\.\d+)?)")


def mask(text):
    return MAC_RE.sub("<mac>", text)


def board_id(mac):
    return hashlib.sha256(mac.lower().replace("-", ":").encode()).hexdigest()[:16]


def utcnow():
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def put_json(p, d):
    tmp = p + ".tmp"
    with open(tmp, "w") as f:
        json.dump(d, f, indent=1)
        f.write("\n")
    os.replace(tmp, p)


def get_json(p, default=None):
    try:
        with open(p) as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


def sha256_file(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""):
            h.update(b)
    return h.hexdigest()


ESPTOOL_PIN = "esptool==5.7.0"


def esptool_argv():
    """esptool as a program: $ESPTOOL, the bench's venv (~/blowfang-work/venvs/esp), the PATH's;
    with none, the venv is made here with the pinned esptool (once, inside the step's time)"""
    if os.environ.get("ESPTOOL"):
        return os.environ["ESPTOOL"].split()
    work = os.environ.get("BLOWFANG_WORK", os.path.expanduser("~/blowfang-work"))
    venv = os.path.join(work, "venvs", "esp")
    mine = (os.path.join(venv, "bin", "esptool"), os.path.join(venv, "bin", "esptool.py"))
    for p in mine:
        if os.access(p, os.X_OK):
            return [p]
    for n in ("esptool", "esptool.py"):
        p = shutil.which(n)
        if p:
            return [p]
    print(f"no esptool: making {venv} with {ESPTOOL_PIN}", flush=True)
    try:
        subprocess.run([sys.executable, "-m", "venv", venv], check=True, timeout=120)
        subprocess.run([os.path.join(venv, "bin", "pip"), "install", "-q", ESPTOOL_PIN], check=True, timeout=400)
    except (OSError, subprocess.SubprocessError) as e:
        print(f"could not make the esptool venv: {e}", flush=True)
    for p in mine:
        if os.access(p, os.X_OK):
            return [p]
    return [sys.executable, "-m", "esptool"]


def esptool(port, args, baud=115200, after="hard_reset", timeout=600, quiet_progress=True):
    """run esptool on the port; (rc, its output with every MAC masked). The output is printed
    masked as it comes (progress lines thinned), so the run's log never carries the MAC"""
    argv = esptool_argv() + ["--chip", CHIP, "--port", port, "--baud", str(baud),
                             "--before", "default_reset", "--after", after] + args
    print("$", " ".join(argv), flush=True)
    try:
        p = subprocess.Popen(argv, stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    except OSError as e:
        return 127, f"esptool: {e}"
    out, last_pct, t0 = [], -10, time.time()
    buf = b""
    while True:
        if time.time() - t0 > timeout:
            p.kill()
            out.append(f"(esptool stopped after {timeout} s)")
            break
        r, _, _ = select.select([p.stdout], [], [], 1.0)
        if not r:
            if p.poll() is not None:
                break
            continue
        b = os.read(p.stdout.fileno(), 4096)
        if not b:
            break
        buf += b
        parts = re.split(rb"[\r\n]", buf)
        buf = parts.pop()
        for raw in parts:
            line = mask(raw.decode(errors="replace").rstrip())
            if not line:
                continue
            m = re.search(r"\((\d+) ?%\)|(\d+)\s*%", line)
            if quiet_progress and m:
                pct = int(m.group(1) or m.group(2))
                if pct < last_pct + 10 and pct != 100:
                    continue
                last_pct = pct
            out.append(line)
            print(line, flush=True)
    if buf.strip():
        out.append(mask(buf.decode(errors="replace").strip()))
        print(out[-1], flush=True)
    rc = p.wait()
    return rc, "\n".join(out)


def parse_identity(raw_text):
    """chip, revision, flash size and MAC from esptool's output (v4 and v5 wordings)"""
    d = {}
    m = re.search(r"(?:Chip is|Chip type:)\s*(ESP32-[A-Z0-9]+)[^\n]*?\(revision v?(\d+)\.(\d+)\)", raw_text)
    if m:
        d["chip"] = m.group(1)
        d["revision"] = f"v{m.group(2)}.{m.group(3)}"
        d["revision_full"] = int(m.group(2)) * 100 + int(m.group(3))
    m = re.search(r"Detected flash size:\s*(\d+)\s*MB", raw_text)
    if m:
        d["flash_size"] = int(m.group(1)) << 20
    m = re.search(r"Manufacturer:\s*([0-9a-fA-F]+)[\s\S]*?Device:\s*([0-9a-fA-F]+)", raw_text)
    if m:
        d["flash_jedec"] = f"{m.group(1)}:{m.group(2)}"
    m = re.search(r"\bMAC:\s*(([0-9A-Fa-f]{2}:){5}[0-9A-Fa-f]{2})", raw_text)
    if m:
        d["mac"] = m.group(1)
    return d


def cmd_identify(a):
    """esptool's flash_id, unmasked for parsing; only the masked output is printed or kept"""
    argv = esptool_argv() + ["--chip", CHIP, "--port", a.port, "--baud", "115200",
                             "--before", "default_reset", "--after", "hard_reset", "flash_id"]
    print("$", " ".join(argv), flush=True)
    try:
        r = subprocess.run(argv, capture_output=True, text=True, timeout=a.timeout)
        raw, rc = r.stdout + r.stderr, r.returncode
    except (OSError, subprocess.TimeoutExpired) as e:
        raw, rc = f"esptool: {e}", 1
    print(mask(raw), flush=True)
    d = parse_identity(raw)
    want = CHIP.upper().replace("ESP32", "ESP32-")
    ok = rc == 0 and d.get("chip") == want
    rec = {"radio": "esp32", "ok": ok, "port": os.path.realpath(a.port), "at": utcnow(),
           "how": "esptool flash_id: the ROM's answer through the auto-reset lines (no button)",
           "evidence": (f"{d.get('chip')} {d.get('revision')}, flash {d.get('flash_size', 0) >> 20} MB"
                        f" ({d.get('flash_jedec')})") if d.get("chip") else mask(raw.strip()[-300:]),
           "chip": d.get("chip"), "revision": d.get("revision"), "revision_full": d.get("revision_full"),
           "flash_size": d.get("flash_size"), "flash_jedec": d.get("flash_jedec"),
           "board": board_id(d["mac"]) if "mac" in d else f"nomac-{d.get('flash_jedec')}", "esptool_rc": rc}
    if rc == 0 and d.get("chip") and d.get("chip") != want:
        rec["why"] = f"a {d['chip']} answered, not an {want}"
    put_json(os.path.join(a.out, "identify-esp32.json"), rec)
    print(("identified: " if ok else "NOT identified: ") + rec["evidence"], flush=True)
    return 0 if ok else 1


def set_lines(fd, dtr=None, rts=None):
    for on, bit in ((dtr, termios.TIOCM_DTR), (rts, termios.TIOCM_RTS)):
        if on is None:
            continue
        fcntl.ioctl(fd, termios.TIOCMBIS if on else termios.TIOCMBIC, struct.pack("I", bit))


def open_raw(port, baud=115200):
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    t = termios.tcgetattr(fd)
    speed = getattr(termios, f"B{baud}")
    t[0] = 0                                  # iflag
    t[1] = 0                                  # oflag
    t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    t[3] = 0                                  # lflag
    t[4] = t[5] = speed
    t[6][termios.VMIN] = 0
    t[6][termios.VTIME] = 0
    termios.tcsetattr(fd, termios.TCSANOW, t)
    return fd


def send_ok(line):
    """a line the console may be sent: plain text, such as PigAlarm's pig thresh 12.5"""
    return bool(SEND_RE.fullmatch(line))


def cmd_console(a):
    """the console, read for --seconds; with a reset first (EN low through RTS, IO0 left high
    through DTR: a normal boot, never download mode). --send LINE (up to SEND_MAX, plain text):
    written with CR LF, SEND_GAP_S apart, --send-after seconds in (the app up after a reset);
    nothing else is ever written to the port"""
    if not 1 <= a.seconds <= CONSOLE_MAX_S:
        print(f"--seconds 1..{CONSOLE_MAX_S}")
        return 2
    sends = list(a.send or [])
    if len(sends) > SEND_MAX or not all(send_ok(x) for x in sends):
        print(f"--send: at most {SEND_MAX} lines of letters, digits, spaces and = . , _ : + -, {SEND_LEN} at most")
        return 2
    if sends and not 0 <= a.send_after < a.seconds:
        print("--send-after: 0 up to --seconds")
        return 2
    fd = open_raw(a.port)
    data = b""
    try:
        t0 = time.time()
        if not a.no_reset:
            set_lines(fd, dtr=False, rts=True)    # EN low, IO0 high
            time.sleep(0.15)
            set_lines(fd, rts=False)              # EN high: the app boots
        end = time.time() + a.seconds
        next_send = t0 + a.send_after
        while time.time() < end and len(data) < CONSOLE_CAP:
            if sends and time.time() >= next_send:
                line = sends.pop(0)
                os.write(fd, line.encode() + b"\r\n")
                print(f"sent: {line}", flush=True)
                next_send = time.time() + SEND_GAP_S
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                data += os.read(fd, 4096)
    finally:
        os.close(fd)
    text = mask(data.decode(errors="replace"))
    text = re.sub(r"\x1b\[[0-9;]*m", "", text)
    with open(os.path.join(a.out, "console.txt"), "w") as f:
        f.write(text)
    lines = [ln for ln in text.splitlines() if ln.strip()]
    for ln in lines[:200]:
        print(ln)
    if len(lines) > 200:
        print(f"... {len(lines) - 200} more lines in console.txt")
    print(f"console: {len(data)} bytes, {len(lines)} lines in {a.seconds:g} s", flush=True)
    return 0 if data else 1


def parse_partitions(img):
    """the ESP-IDF partition table at 0x8000: [{label, type, subtype, offset, size, flags}]"""
    out = []
    t = img[PART_TABLE_AT:PART_TABLE_AT + 0xC00]
    for i in range(0, len(t) - 31, 32):
        e = t[i:i + 32]
        if e[:2] == b"\xaa\x50":
            typ, sub, off, size = e[2], e[3], *struct.unpack_from("<II", e, 4)
            label = e[12:28].split(b"\0")[0].decode(errors="replace")
            flags = struct.unpack_from("<I", e, 28)[0]
            out.append({"label": label, "type": {0: "app", 1: "data"}.get(typ, typ),
                        "subtype": sub, "offset": off, "size": size, "flags": flags})
        elif e[:2] == b"\xeb\xeb" or e == b"\xff" * 32:
            break
    return out


def app_desc(img, off):
    """esp_app_desc_t of the app image at off (after its 24-byte header and first segment's 8)"""
    if off + 0x100 > len(img) or img[off] != 0xE9:
        return None
    d = img[off + 0x20:off + 0x20 + 256]
    if struct.unpack_from("<I", d, 0)[0] != 0xABCD5432:
        return None
    s = lambda a, n: d[a:a + n].split(b"\0")[0].decode(errors="replace")
    return {"version": s(16, 32), "project": s(48, 32), "time": s(80, 16), "date": s(96, 16),
            "idf": s(112, 32), "chip_id": struct.unpack_from("<H", img, off + 12)[0]}


def markers(blob):
    found = {k: len(re.findall(rx, blob)) for k, rx in MARKERS.items()}
    vers = sorted({m.decode() for m in BROOKESIA_VER_RE.findall(blob)})[:8]
    return {k: v for k, v in found.items() if v}, vers


def describe(img):
    parts = parse_partitions(img)
    apps = []
    for p in parts:
        if p["type"] == "app":
            seg = img[p["offset"]:p["offset"] + p["size"]]
            desc = app_desc(img, p["offset"])
            m, vers = markers(seg) if desc else ({}, [])
            apps.append({"label": p["label"], "desc": desc, "markers": m, "brookesia_versions": vers,
                         "used": len(seg.rstrip(b"\xff"))})
    return {"partitions": parts, "apps": apps}


def cmd_backup(a):
    ident = get_json(os.path.join(a.out, "identify-esp32.json")) or {}
    if not ident.get("ok") or ident.get("port") != os.path.realpath(a.port):
        print("backup: this run's identify-esp32.json doesn't name this port (an esp32.identify step comes first)")
        return 2
    if a.baud not in BAUDS:
        print(f"--baud one of {BAUDS}")
        return 2
    os.makedirs(a.private, exist_ok=True)
    img = os.path.join(a.private, "flash.bin")
    size = ident.get("flash_size") or 0
    if not size:
        print("backup: identify gave no flash size")
        return 2
    rc, _ = esptool(a.port, ["read_flash", "0", str(size), img], baud=a.baud, after="no_reset", timeout=3000)
    if rc or not os.path.isfile(img) or os.path.getsize(img) != size:
        print(f"backup: read_flash failed (rc {rc})")
        return 1
    vrc, _ = esptool(a.port, ["verify_flash", "0x0", img], baud=a.baud, after="hard_reset", timeout=900)
    with open(img, "rb") as f:
        blob = f.read()
    rec = {"board": ident["board"], "chip": ident.get("chip"), "revision": ident.get("revision"),
           "size": size, "sha256": hashlib.sha256(blob).hexdigest(), "verified": vrc == 0,
           "at": utcnow(), "job": os.path.basename(os.path.normpath(a.private)), "path": img}
    rec.update(describe(blob))
    put_json(os.path.join(a.private, "backup.json"), rec)
    put_json(os.path.join(a.out, "backup.json"), dict(rec, path="(on hamlet)"))
    for p in rec["partitions"]:
        print(f"partition {p['label']:<16} {p['type']!s:<4} sub {p['subtype']:#04x}"
              f" at {p['offset']:#09x} size {p['size']:#09x}")
    for ap in rec["apps"]:
        print(f"app {ap['label']}: {ap['desc']} markers {ap['markers']} brookesia {ap['brookesia_versions']}")
    if vrc:
        print("backup: verify_flash did NOT match: not kept as a way back")
        return 1
    st = get_json(a.state, {}) or {}
    st.setdefault(ident["board"], []).append({k: rec[k] for k in ("job", "path", "sha256", "size", "at", "chip",
                                                                    "revision")} | {"verified": True})
    put_json(a.state, st)
    print(f"backup: {size >> 20} MB read and verified against the board, sha256 {rec['sha256']}", flush=True)
    return 0


def check_image(blob, ident):
    """why a built image can't go on this board, or None"""
    at = BOOTLOADER_AT[CHIP]
    if len(blob) > (ident.get("flash_size") or 0):
        return f"{len(blob)} bytes is more than the board's flash"
    if len(blob) < at + 0x20 or blob[at] != 0xE9:
        return f"no bootloader image at {at:#x} (want a merged image from idf.py merge-bin, written at 0x0)"
    chip_id = struct.unpack_from("<H", blob, at + 12)[0]
    if chip_id != CHIP_ID[CHIP]:
        return f"its bootloader is built for chip id {chip_id}, not the {CHIP} ({CHIP_ID[CHIP]})"
    lo, hi = struct.unpack_from("<HH", blob, at + 15)
    rev = ident.get("revision_full")
    if rev is None:
        return "identify gave no chip revision"
    if rev < lo or (hi not in (0, 0xFFFF) and rev > hi):
        return (f"built for chip revisions v{lo // 100}.{lo % 100} to v{hi // 100}.{hi % 100}; the board is"
                f" {ident.get('revision')} (pick the other silicon profile)")
    return None


def cmd_flash(a):
    ident = get_json(os.path.join(a.out, "identify-esp32.json")) or {}
    if not ident.get("ok") or ident.get("port") != os.path.realpath(a.port):
        print("flash: this run's identify-esp32.json doesn't name this port")
        return 2
    try:
        age = time.time() - calendar.timegm(time.strptime(ident["at"], "%Y-%m-%dT%H:%M:%SZ"))
    except (KeyError, ValueError):
        age = ID_MAX_AGE_S + 1
    if age > ID_MAX_AGE_S:
        print(f"flash: the identification is {age:.0f} s old (at most {ID_MAX_AGE_S})")
        return 2
    backups = [b for b in (get_json(a.state, {}) or {}).get(ident["board"], [])
               if b.get("verified") and os.path.isfile(b.get("path", ""))]
    if not backups:
        print("flash: no verified backup of this board on hamlet (an esp32.backup step first): no way back")
        return 2
    if a.restore:
        hit = [b for b in backups if b["job"] == a.restore]
        if not hit:
            print(f"flash: no verified backup of this board from job {a.restore}")
            return 2
        img, want = hit[-1]["path"], hit[-1]["sha256"]
    else:
        img, want = a.image, a.sha256
    if a.baud not in BAUDS:
        print(f"--baud one of {BAUDS}")
        return 2
    with open(img, "rb") as f:
        blob = f.read()
    got = hashlib.sha256(blob).hexdigest()
    if got != want:
        print(f"flash: sha256 {got} is not the expected {want}")
        return 2
    if not a.restore:
        why = check_image(blob, ident)
        if why:
            print("flash: " + why)
            return 2
    elif len(blob) != ident.get("flash_size"):
        print("flash: the backup's size is not the board's flash size")
        return 2
    rec = {"board": ident["board"], "image_sha256": got, "size": len(blob), "restore": a.restore,
           "at": utcnow(), "backups_kept": len(backups)}
    if not a.restore:
        rec.update(describe(blob))
    rc, _ = esptool(a.port, ["write_flash", "--flash_mode", "keep", "--flash_freq", "keep",
                             "--flash_size", "keep", "0x0", img], baud=a.baud, after="hard_reset", timeout=1500)
    rec.update(rc=rc, ok=rc == 0)
    put_json(os.path.join(a.out, "flash.json"), rec)
    print(f"flash: {'written and checked (MD5), board reset' if rc == 0 else f'esptool failed (rc {rc})'}", flush=True)
    return 0 if rc == 0 else 1


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name in ("identify", "console", "backup", "flash"):
        p = sub.add_parser(name)
        p.add_argument("--port", required=True)
        p.add_argument("--out", required=True)
        if name == "identify":
            p.add_argument("--timeout", type=float, default=60)
        if name == "console":
            p.add_argument("--seconds", type=float, default=20)
            p.add_argument("--no-reset", action="store_true")
            p.add_argument("--send", action="append", metavar="LINE", help="a line to write (with CR LF)")
            p.add_argument("--send-after", type=float, default=2.0, help="seconds in before the first line")
        if name in ("backup", "flash"):
            p.add_argument("--state", required=True)
            p.add_argument("--baud", type=int, default=921600)
        if name == "backup":
            p.add_argument("--private", required=True)
        if name == "flash":
            g = p.add_mutually_exclusive_group(required=True)
            g.add_argument("--image")
            g.add_argument("--restore")
            p.add_argument("--sha256")
    a = ap.parse_args(argv)
    if a.cmd == "flash" and a.image and not a.sha256:
        ap.error("--image needs --sha256")
    os.makedirs(a.out, exist_ok=True)
    return {"identify": cmd_identify, "console": cmd_console, "backup": cmd_backup, "flash": cmd_flash}[a.cmd](a)


if __name__ == "__main__":
    sys.exit(main())
