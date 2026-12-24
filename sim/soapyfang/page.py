"""What every SoapyFang workbench shares, whichever radio it emulates (sim/soapyfang/workbench.py
the UV-21, sim/rt950/workbench.py the RT-950): the panel and its calls (/api/soapyfang, /api/audio),
the command line, and a session that closes its source however it ends. The radio's board has
.chip (sim/soapyfang/chip.py's ChipModel), tuned_hz(), fast_bus and close(close_source).
SPDX-License-Identifier: MIT"""
from __future__ import annotations

import argparse
import os
import signal
import threading
import time

from sim import workbench

from .sources import open_source

PANEL = os.path.join(os.path.dirname(os.path.abspath(__file__)), "panel.html")


def load_image(image, syms):
    """a prebuilt image (base.bin) and its `llvm-nm base.elf` listing -> (image bytes, symbols)"""
    with open(syms) as f:
        table = {ln.split()[2]: int(ln.split()[0], 16) for ln in f if len(ln.split()) == 3}
    with open(image, "rb") as f:
        return f.read(), table


class Soapy:
    """mixed in before sim.workbench.Workbench: a board fed from self.source"""

    def __init__(self, source, step=400_000, built=None):
        self.source = source
        self.board = None
        self.built = built                      # (image, syms), or None for the board to build
        super().__init__(step=step)

    def reboot(self):
        with self.lock:
            self._boot()
            self.error, self.running = None, True

    def stop(self):
        """end the session: no more board steps (the next one would run in unicorn while Python shuts
        down: a segfault at exit), the chip's reader thread joined; the caller closes the source"""
        super().stop()                          # the stepping thread ended and joined first
        with self.lock:
            if self.board is not None:
                self.board.close(close_source=False)

    def soapyfang(self):
        with self.lock:
            b, c = self.board, self.board.chip
            tuned = b.tuned_hz()
            return {"source": self.source.describe(), "live": self.source.live,
                    "center_hz": c.src.center_hz, "rate": c.rate, "tuned_hz": tuned,
                    "rssi_dbm": round(c.rssi_dbm(tuned), 1) if tuned else None,
                    "noise": c.noise_raw(), "glitch": c.glitch_raw(),
                    "squelch_open": c.noise_raw() <= 60, "retunes": c.retunes,
                    "fast_bus": b.fast_bus, "error": c.error}

    def audio(self, after, gated):
        seq, pcm = self.board.chip.pcm_after(after, gated)
        return seq, int(round(self.board.chip.pcm_rate)), pcm.tobytes()



def handler(wb, page):
    """the radio's page with SoapyFang's panel added, and the panel's two calls"""
    base = workbench.handler(wb, page)

    class H(base):
        def do_GET(self):
            path, _, query = self.path.partition("?")
            q = dict(kv.split("=", 1) for kv in query.split("&") if "=" in kv)
            if path == "/":
                html = open(page, encoding="utf-8").read()
                panel = open(PANEL, encoding="utf-8").read()
                return self.send(html.replace("</body>", panel + "</body>"), "text/html; charset=utf-8")
            if path == "/api/soapyfang":
                return self.send(wb.soapyfang())
            if path == "/api/audio":
                seq, rate, body = wb.audio(int(q.get("after", 0)), q.get("monitor") != "1")
                self.send_response(200)
                self.send_header("Content-Type", "application/octet-stream")
                self.send_header("Cache-Control", "no-store")
                self.send_header("X-Seq", str(seq))
                self.send_header("X-Rate", str(rate))
                self.send_header("Content-Length", str(len(body)))
                self.end_headers()
                self.wfile.write(body)
                return
            return super().do_GET()
    return H


def _stop_on_term(signum, frame):
    signal.signal(signal.SIGTERM, signal.SIG_IGN)       # once: a second one mustn't cut the clean-up
    raise KeyboardInterrupt


def parser(doc):
    ap = argparse.ArgumentParser(description=doc.split("\n\n")[0])
    ap.add_argument("--source", default="synthetic", help="synthetic | sigmf:PATH | soapy:ARGS | pluto[:URI]")
    ap.add_argument("--rate", type=float, help="sample rate (synthetic 1.2e6, SoapySDR 2.4e6)")
    ap.add_argument("--center", type=float, default=440e6, help="first window centre, Hz")
    ap.add_argument("--gain", type=float, help="SDR receive gain, dB")
    ap.add_argument("--dbm-offset", type=float, help="dBm at full scale (calibration)")
    ap.add_argument("--host", default="127.0.0.1", help="127.0.0.1 (default) or 0.0.0.0 for the LAN")
    ap.add_argument("--port", type=int, default=5058)
    ap.add_argument("--image", help="a prebuilt image (default: build it)")
    ap.add_argument("--syms", help="with --image: `llvm-nm` of its ELF saved to a file")
    ap.add_argument("--minutes", type=float, help="stop after this long (the runner's step sets it)")
    ap.add_argument("--drive", help="a headless drive once booted, then stop: steps apart by spaces, "
                    "w<seconds> (wait, the radio's own time), s<name> (the screen to OUT/<name>.json "
                    "and .png) or a key name (tapped, 150 ms); e.g. 'w16 sbefore UP DOWN UP DOWN w1 safter'")
    ap.add_argument("--out", default=".", help="with --drive: the folder for its screens (the runner: the run folder)")
    return ap


DRIVE_WAIT_MAX = 3300                   # seconds a drive may wait in all (the runner's step: 55 min)


def drive_steps(spec, keys):
    """--drive's steps as (kind, value): ("w", seconds), ("s", name), ("k", key); ValueError if one
    isn't a wait, a screen with a plain name or one of the radio's keys"""
    out, total = [], 0.0
    for t in spec.split():
        if t[0] == "w" and t[1:].replace(".", "", 1).isdigit():
            total += float(t[1:])
            out.append(("w", float(t[1:])))
        elif t[0] == "s" and 1 <= len(t) - 1 <= 24 and all(c.isalnum() or c in "-_" for c in t[1:]):
            out.append(("s", t[1:]))
        elif t in keys:
            out.append(("k", t))
        else:
            raise ValueError(f"--drive: '{t}' is not w<seconds>, s<name> or a key ({' '.join(keys)})")
    if total > DRIVE_WAIT_MAX:
        raise ValueError(f"--drive: waits {total:g} s, over {DRIVE_WAIT_MAX} s")
    return out


def screen_json(board, name):
    """the screen as RGB565 (4 hex digits a pixel, a string a row), with the radio's time and tuning"""
    rows = board.screen_rgb()
    hexrows = ["".join("%04x" % ((round(r * 31 / 255) << 11) | (round(g * 63 / 255) << 5) | round(b * 31 / 255))
                       for r, g, b in row) for row in rows]
    return {"name": name, "seconds": round(board.seconds, 3), "tuned_hz": board.tuned_hz(),
            "w": len(rows[0]), "h": len(rows), "rgb565": hexrows}


def settled_screen(wb, name, tries=200):
    """with wb.lock held: the screen once two looks agree with a wait of the firmware's between
    them (a SURF draw is one burst of the CPU with no waits in it, so a look between two waits
    never catches one half done). The board is stepped here, a few thousand instructions at a
    time: looks taken while the workbench thread ran it were seconds of the radio's time apart
    (the encoding is slow), and new history columns kept going in between (2026-12-04 run)"""
    b = wb.board
    a = b.screen_rgb()
    for _ in range(tries):
        t = b.seconds
        while b.seconds == t:
            out = b.step(20_000)
            if out:
                wb.serial = (wb.serial + out)[-8000:]
        n = b.screen_rgb()
        if n == a:
            break
        a = n
    return screen_json(b, name), b.screen_png(1)


def drive(wb, steps, out, done):
    """run --drive's steps against the workbench's board, writing each screen to out, then done()"""
    import json
    log = []

    def now():
        with wb.lock:
            return wb.board.seconds

    def until(t):
        while now() < t and wb.running:
            time.sleep(0.02)

    try:
        for kind, v in steps:
            if not wb.running:
                break
            if kind == "w":
                until(now() + v)
            elif kind == "k":
                wb.key(v, "tap")
                while wb.running:               # until the board has taken it and let it go
                    with wb.lock:
                        if not wb.queue and wb.board.holding is None:
                            break
                    time.sleep(0.005)
            else:                               # the screen once no draw is half done
                with wb.lock:                   # (the board stepped here, so no column goes in between)
                    shot, png = settled_screen(wb, v)
                with open(os.path.join(out, v + ".json"), "w") as f:
                    json.dump(shot, f)
                with open(os.path.join(out, v + ".png"), "wb") as f:
                    f.write(png)
            log.append({"step": kind + str(v), "seconds": round(now(), 3)})
            print(f"drive: {kind}{v} at {log[-1]['seconds']} s", flush=True)
    except Exception as e:                      # say what broke, then end the session anyway
        log.append({"error": repr(e)})
        print(f"drive: {e!r}", flush=True)
    finally:
        with open(os.path.join(out, "drive.json"), "w") as f:
            json.dump({"steps": log, "error": wb.error}, f, indent=1)
        done()


def serve(a, make_workbench, make_handler, name, built, keys=()):
    """open the source, start the workbench and its page, and close everything on the way out
    (Ctrl-C, --minutes, or the runner's SIGTERM)"""
    try:
        import unicorn  # noqa: F401
    except ImportError:
        raise SystemExit("SoapyFang needs the unicorn emulator: sudo pacman -S python-unicorn"
                         " (Arch) or pip install unicorn")
    steps = []
    if a.drive:
        try:
            steps = drive_steps(a.drive, sorted(keys))
        except ValueError as e:
            raise SystemExit(str(e))
    if a.source == "pluto" or a.source.startswith("pluto:"):
        from .pluto import open_pluto
        src = open_pluto(a.source, rate=a.rate, center_hz=a.center, gain=a.gain, dbm_offset=a.dbm_offset)
    else:
        src = open_source(a.source, rate=a.rate, center_hz=a.center, gain=a.gain, dbm_offset=a.dbm_offset)
    srv = wb = timer = None
    try:
        print(f"SoapyFang source: {src.describe()}", flush=True)
        print(f"booting the {name} image ..." if built else f"building and booting the {name} image ...",
              flush=True)
        wb = make_workbench(src, built)
        srv = workbench.ThreadingHTTPServer((a.host, a.port), make_handler(wb))
        if a.drive:                             # (its steps checked before the source opened)
            os.makedirs(a.out, exist_ok=True)
            threading.Thread(target=drive, args=(wb, steps, a.out, srv.shutdown), name="drive",
                             daemon=True).start()
        if a.minutes:
            timer = threading.Timer(a.minutes * 60, srv.shutdown)
            timer.daemon = True                         # an early stop mustn't wait for it
            timer.start()
        end = f", until {time.strftime('%H:%M:%SZ', time.gmtime(time.time() + a.minutes * 60))}" if a.minutes else ""
        print(f"SoapyFang {name} workbench on http://{a.host}:{a.port}/{end} (Ctrl-C stops it)", flush=True)
        # the bench runner stops a step with SIGTERM (a cancel, or its time limit): end as Ctrl-C
        # does, so the finally below still closes the source and parks the Pluto's LO
        signal.signal(signal.SIGTERM, _stop_on_term)
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        if timer:
            timer.cancel()
        if srv:
            srv.server_close()
        if wb:
            wb.stop()
        src.close()
        print("SoapyFang stopped; the source is closed", flush=True)
