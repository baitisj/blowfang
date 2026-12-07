#!/usr/bin/env python3
"""Who is on the other end: a radio's own answer, before anything is flashed to it (Jeff, 2026-12-07:
"we must confirm the presence of a given radio via communication/handshake identification prior
to flashing"). The bench runner's radio.identify step runs this; a step that writes that radio is
refused unless the same job identified it first (bench_runner.py identify_gate, docs/bench-runner.md).

  bench_identify.py k6    --port DEV --out RUNDIR [--seconds 25]
  bench_identify.py uv21  --port DEV --out RUNDIR [--seconds 15] [--recovery WHY --wait-boot-s 60]
  bench_identify.py uv380 --port DEV --out RUNDIR [--recovery WHY]
  bench_identify.py rt950 --port DEV --out RUNDIR --checkout CO

What counts as each radio's answer:
  k6     a "K6 " line (EXPLORE's K6 BATT, the pager's K6 CFG, a boot line), heard read only: the K6's
         cable is never written
  uv21   our image's banner ("blowfang uv21 ...") or its answer to "um ?" ("um abi=N room=HEX"),
         asked after 2 s of listening (a K6 heard first is never written to), then every 5 s
  (the UV-32 identifies through uv21_kdh.py identify, the runner's kdh.identify: our images'
  banners, else its stock firmware's CPS ident and model. It shares the UV-21's KDH bootloader, so
  an "um ?" answer counts for the UV-21 only while it names no other radio: a UV-32 image with
  modules must answer it with "radio=uv32")
  uv380  the probe image's bootinfo (uv380_dfu.py info: read only, over the module loader): its
         chip line (an STM32F405 with 1 MB flash) and its ready line
  rt950  our SURF2 image's diag line, heard read only for 6 s ("diag MHZ DBM chip 0|1 ...": the
         RT-950's two receivers); while it is silent, the stock firmware's CPS handshake naming
         the model RT-950 (rt950_backup.py info)
A line that names another radio fails the step at once (a K6 on the UV-21's cable, say).

--recovery WHY: for a radio whose image no longer answers (a failed flash), the bootloader's own
handshake stands in, and the record says so with the reason: the KDH bootloader's ACK on the
UV-21's cable (after command 42 for up to --wait-boot-s; that ACK can't tell a UV-21 from a
UV-32, which is why it is only a recovery), or TYT's DFU device (0483:df11) for the UV-380. The
K6 and the RT-950 have no recovery here.

Writes RUNDIR/identify-RADIO.json: {"radio", "ok", "how", "evidence", "port", "at"}. Exit 0 only
when the radio named answered. SPDX-License-Identifier: MIT"""
import argparse
import json
import os
import re
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

RADIOS = (
    "k6",
    "uv21",
    "uv380",
    "rt950",
)
ASK_EVERY_S = 5.0
SECONDS = {"k6": 25.0, "uv21": 15.0, "rt950": 6.0}   # the K6's lines come every 10 s
# each radio's own answer, and lines that name another radio (the wrong radio on this port)
ANSWER = {
    "k6": re.compile(r"^K6 \S"),
    "uv21": re.compile(r"blowfang uv21 (port|bringup)\b|^um abi=\d+ room=[0-9A-Fa-f]+\b"),
    "rt950": re.compile(r"^diag \d+\.\d{4} -?\d+ chip [01] "),
}
OTHER = {
    "k6": re.compile(r"blowfang uv(21|32) |^um abi=|^alive surf"),
    "uv21": re.compile(r"^K6 \S|blowfang uv32 |\bradio=(?!uv21\b)"),
    "rt950": re.compile(r"^K6 \S|blowfang uv(21|32) |^um abi=|^alive surf"),
}
ASK = {"k6": None, "uv21": b"um ?\n"}
# before the first ask, listen this long: a K6 heard there is never written to
LISTEN_FIRST_S = 2.0
# the UV-380's bootinfo module (firmware/uv380-openrtx/mod/bootinfo.c): the STM32F405's 1 MB flash
UV380_CHIP = r"chip idcode=[0-9a-f]{8} flash=1024 KB\b.*$"
DFU_ID = ("0483", "df11")


def decide(radio, lines, seconds, clock=time.monotonic, ask=None):
    """(ok, how, evidence) from an iterator of lines (None while quiet); ask() is called after
    LISTEN_FIRST_S of listening and then every ASK_EVERY_S while nothing has answered"""
    end = clock() + seconds
    next_ask = clock() + LISTEN_FIRST_S
    heard = 0
    for ln in lines:
        if ask and clock() >= next_ask:
            ask()
            next_ask = clock() + ASK_EVERY_S
        if ln:
            heard += 1
            if OTHER[radio].search(ln):
                return False, "another radio answered", ln[:120]
            if ANSWER[radio].search(ln):
                return True, "its own answer", ln[:120]
        if clock() >= end:
            break
    return False, "no answer" if not heard else f"{heard} lines, none of them its answer", ""


def ro_reader(dev):
    """the port opened read only (O_RDONLY, raw 115200 8N1, as listen_ro in bench_runner.py):
    nothing can reach the radio, no PTT; -> read(), close()"""
    import select
    import termios
    fd = os.open(dev, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
    t = termios.tcgetattr(fd)
    t[0], t[1], t[3] = 0, 0, 0
    t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
    t[4] = t[5] = termios.B115200
    t[6][termios.VMIN], t[6][termios.VTIME] = 0, 0
    termios.tcsetattr(fd, termios.TCSANOW, t)
    termios.tcflush(fd, termios.TCIFLUSH)

    def read():
        if select.select([fd], [], [], 0.2)[0]:
            try:
                return os.read(fd, 256)
            except BlockingIOError:
                pass
        return b""
    return read, lambda: os.close(fd)


def serial_lines(dev, writable):
    """the port's lines (None while quiet), and a write function (None when read only: the port
    is then opened O_RDONLY, so nothing at all can be written)"""
    if writable:
        import bench_kplug                  # pyserial, as uv21_kdh opens the same cable
        port = bench_kplug.Port(dev)
        read, close, write = (lambda: port.read(256, timeout=0.2, gap=0.05)), port.close, port.write
    else:
        (read, close), write = ro_reader(dev), None

    def gen():
        buf = b""
        try:
            while True:
                b = read()
                if not b:
                    yield None
                    continue
                buf += b
                while b"\n" in buf:
                    ln, buf = buf.split(b"\n", 1)
                    yield ln.decode("latin-1").strip()
        finally:
            close()
    return gen(), write


def kdh_bootloader(dev, wait_boot_s, log):
    """the KDH bootloader's handshake ACK on dev (after command 42), as uv21_kdh's probe does it"""
    import bench_kplug
    import uv21_kdh
    port = bench_kplug.Port(dev)
    try:
        if not uv21_kdh.wait_boot(port, wait_boot_s, log):
            return False, "no power-on seen"
        try:
            uv21_kdh.kdh_send(port, uv21_kdh.CMD_HANDSHAKE, 0, b"BOOTLOADER", log)
        except RuntimeError as e:
            return False, str(e)
        return True, "KDH bootloader ACK"
    finally:
        port.close()


def usb_present(vid, pid, sysfs="/sys/bus/usb/devices"):
    for d in os.listdir(sysfs) if os.path.isdir(sysfs) else []:
        try:
            if (open(os.path.join(sysfs, d, "idVendor")).read().strip(),
                    open(os.path.join(sysfs, d, "idProduct")).read().strip()) == (vid, pid):
                return True
        except OSError:
            continue
    return False


def rt950_surf(dev, seconds, rec):
    """our SURF2 image on the RT-950's cable, heard read only: its diag line names one of the
    radio's two receivers ("diag 440.8500 -98 chip 0 -131 -60 412", every 2 s)"""
    lines, _ = serial_lines(dev, writable=False)
    ok, how, ev = decide("rt950", lines, seconds)
    lines.close()
    if ok or how == "another radio answered":
        rec.update(ok=ok, how=how if not ok else "SURF2's diag line", evidence=ev)
        return True
    return False


def identify(a, log=print):
    r = a.radio
    rec = {"radio": r, "ok": False, "how": "", "evidence": "", "port": a.port, "at": round(time.time(), 3)}
    if r in ASK:
        lines, write = serial_lines(a.port, writable=ASK[r] is not None)
        ask = (lambda: write(ASK[r])) if write else None
        ok, how, ev = decide(r, lines, a.seconds or SECONDS[r], ask=ask)
        lines.close()
        rec.update(ok=ok, how=how, evidence=ev)
        # recovery stands in only when nothing named a radio: never after another radio answered
        if not ok and a.recovery and how != "another radio answered":
            log(f"{r}: {how}; recovery ({a.recovery}): the KDH bootloader's handshake instead")
            ok, how = kdh_bootloader(a.port, a.wait_boot_s, log)
            rec.update(ok=ok, how=f"{how} (recovery: {a.recovery})", evidence=how)
    elif r == "uv380":
        p = subprocess.run([sys.executable, os.path.join(HERE, "uv380_dfu.py"), "info", a.port],
                           capture_output=True, text=True, timeout=120)
        text = (p.stdout + p.stderr).strip()
        chip = re.search(UV380_CHIP, text, re.M)
        if re.search(r"bootinfo ready=(yes|no)\b", text) and chip:
            rec.update(ok=True, how="the probe image's bootinfo", evidence=chip.group(0)[:120])
        elif a.recovery and usb_present(*DFU_ID):
            rec.update(ok=True, how=f"TYT's DFU device 0483:df11 (recovery: {a.recovery})", evidence="0483:df11")
        else:
            rec.update(how=f"no bootinfo (exit {p.returncode})", evidence=text[-120:])
    elif r == "rt950" and rt950_surf(a.port, a.seconds or SECONDS["rt950"], rec):
        pass
    elif r == "rt950":
        tool = os.path.join(a.checkout or os.path.dirname(HERE), "radios", "rt950", "tools", "rt950_backup.py")
        p = subprocess.run([sys.executable, tool, "info", a.port], capture_output=True, text=True, timeout=120)
        m = re.search(r'"model":\s*"([^"]*)"', p.stdout)
        model = m.group(1) if m else ""
        rec.update(ok=p.returncode == 0 and model.startswith("RT-950"),
                   how="the CPS handshake" if model else f"no CPS answer (exit {p.returncode})",
                   evidence=f"model {model}" if model else (p.stdout + p.stderr)[-120:])
    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, f"identify-{r}.json"), "w") as f:
        json.dump(rec, f, indent=1)
    log(f"identify {r}: {'OK' if rec['ok'] else 'NOT IDENTIFIED'}: {rec['how']}"
        + (f": {rec['evidence']}" if rec["evidence"] else ""))
    return 0 if rec["ok"] else 2


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("radio", choices=RADIOS)
    ap.add_argument("--port", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--seconds", type=float)
    ap.add_argument("--recovery", help="why the image can't answer: the bootloader's handshake stands in")
    ap.add_argument("--wait-boot-s", type=float, default=60.0)
    ap.add_argument("--checkout")
    a = ap.parse_args(argv)
    if a.recovery and a.radio not in ("uv21", "uv380"):
        ap.error(f"no recovery identification for the {a.radio}")
    return identify(a)


if __name__ == "__main__":
    sys.exit(main())
