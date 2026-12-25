#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Talk to a BLOWFANG system image on a UV-5R Mini over its K-plug cable (9600 baud).

    python3 mini_system.py PORT id        ask for the report line ("BFID") and print it
    python3 mini_system.py PORT update    ask the image to restart into the update core ("BFUP")
    python3 mini_system.py PORT watch N   ask once, then listen for up to N seconds: the image
                                          says a line at every change of the keys, so this is
                                          how a person's key presses are written down. Both
                                          PTTs held together end the watch at once: that is
                                          the person's "done"
    python3 mini_system.py PORT grab [OUT.png]
                                          (image 3 on) ask for the screen ("BFSG"): the image
                                          reads its panel back row by row and says it in the
                                          shared screen-grab lines (c/common/scrgrab.h), which
                                          are printed as they came, checked (every band, the
                                          CRC-32 over all rows) and, with OUT.png, drawn at
                                          three times the size. tools/screen_grab.py makes the
                                          same picture from the printed lines later
    python3 mini_system.py PORT tune HZ   (image 4 on) receive on HZ ("BFTU" and the number);
                                          the report line that follows must name that frequency
    python3 mini_system.py PORT rx        (image 4 on) the short measuring line ("BFRS"): the
                                          level the RF chip reads where it listens, its noise
                                          and glitch readings, the squelch
    python3 mini_system.py PORT mod FILE [SECONDS] [KEYFILE] [stay]
                                          (image 4 on) send a RAM module and run it. FILE is
                                          what tools/mini_mod.py build wrote; an unsigned one
                                          is signed here with the module key (KEYFILE, or
                                          ~/.config/sotto/k6-mod.key) and the time as its
                                          serial. Its run may take SECONDS (120; 5 to 2400).
                                          The module's own lines are printed, each with the
                                          UTC time it came, then
                                          MODULE END and what it returned, MODULE REFUSED and
                                          why, or MODULE HUNG when the watchdog ended it and
                                          the image came back up (exit 0, 1, 3). With the
                                          word "stay" last, a module still running after
                                          SECONDS is left running: MODULE RUNNING (exit 0),
                                          for one that is meant to go on, as SURF is
    python3 mini_system.py PORT stop      (image 4 on) ask the module that runs to stop
                                          ("BFMX") and wait for its end: its last lines, then
                                          MODULE END and what it returned (exit 0), MODULE HUNG
                                          when it would not stop and the watchdog ended it (3),
                                          or NO MODULE RUNNING (1)
    python3 mini_system.py PORT store N NAME FILE [DATA] [KEYFILE]
                                          (image 10 on) keep a module as app N (1..7) in the
                                          settings flash's upper megabyte, shown on the
                                          launcher as NAME (A-Z 0-9, up to 10), and DATA (a
                                          file of bytes, signed here as M5D) behind it. FILE
                                          is signed as for mod. APP KEPT (exit 0) or APP NOT
                                          KEPT and why (1)
    python3 mini_system.py PORT apps      (image 10 on) the apps kept: APPS 1=SURF 2=- ...
    python3 mini_system.py PORT app N [SECONDS] [stay]
                                          (image 10 on) run app N as the launcher does; then as
                                          mod (MODULE END ...), or APP NOT RUN and why (1)
    python3 mini_system.py selftest       this tool against a stand-in for the port, no radio

Only those words are sent (`watch` sends "BFID" once, then only listens). None but store writes
anything to the radio's flashes (store writes the settings flash's upper megabyte only,
radios/uv5rmini/system/store.c): "BFID" is answered with one line, "BFSG" with the screen, "BFUP" with
"BFSY n restart" and a restart after which the update core answers the flasher's pings without
a key being held (radios/uv5rmini/system/main.c). A module lives in RAM and is gone at the next
restart (radios/uv5rmini/system/arena.c).

`id` prints the line and, as JSON, what it says:

    BFSY 2 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF spr=41BB07FF bid=FFFFFFFF mad=A8FF
           col=05FF pm=9CFF px=007C0000027E0200007C7C loop=2A key=FF ptt=0 lcdfault=0

(one line; that is what image 2 said on a radio, 2026-12-06)

rf, r30   registers 0x00 and 0x30 of the RF chip. 4829 is a BK4829's ID. Register 0x30 is its
          state, not an ID: it keeps what the firmware before left there across a restart
          (BFF1 after the public build was receiving)
lcd1/2    25 bits read back from the display after its "read ID" command, clocked by hand with
          SPI1 off, on PB1 and on PB2: one idle bit, then the ID. 1FFFFFF is a pin nothing
          drove (what the radio gives: by hand nothing answers)
id1       (image 1 on) the ID's first byte, command 0xDA by hand on PB1; FF is nothing
spi       (image 1 on) four bytes through SPI1 switched to receive after command 0x04: one
          idle bit, the ID, seven more bits; FFFFFFFF is nothing, EEEEEEEE "SPI1 hung". The
          radio gives 41BB07FF: the ID 83 76 0F
loop      (image 1) F when PB0 and PB1 follow the port registers with SPI1 off; (image 2 on)
          two digits, PB5 as well: 3F when all three follow. The radio gives 2A: its input
          register does not show a pin that is an output, so this says nothing more
spr, bid  (image 2 on) the read of `spi` again, sampled on the clock's other edge (the radio:
          the same), and with SPI1 on two data lines, what its input pin PB2 sees (the radio:
          FFFFFFFF, the panel's line does not reach PB2)
mad, col, pm   (image 2 on) two bytes each after "read MADCTL" (the image wrote A8), "read
          pixel format" (05) and "read power mode"; the radio gives A8FF, 05FF, 9CFF: a read
          brings back what was written
px        (image 2 on) eleven bytes after "read memory", where the image had just written a
          red, a green and a blue pixel: nine idle bits, then three bytes a pixel, which
          `px_rgb` gives (the radio: F80000 04FC04 0000F8)
hz, lv, sq, mon, tune   (image 4 on) where it listens (Hz), the level there (register 0x67's
          nine bits, half a dB a step from about -174 dBm: `dbm_est`), the squelch bit, monitor,
          and 1 when the chip read the frequency back and says it receives
tkf, ms   (image 4 on) 1 when the image's timer did not count; the image's clock in ms
bus, bop  (image 5 on) the RF chip's bus: the wait of a half bit in loop passes, hex (3C: the
          slow wait of image 4, kept when the timed one did not read the chip right), and a
          register read in microseconds as the image timed it
wd, mod   (image 4 on) the watchdog's register as the image found it or set it (1C: on, 4 s);
          the RAM arena: 0 nothing yet, 1 a module is being loaded, 2 the last one ran and
          returned, 3 it was refused, 4 the watchdog ended it, 5 (image 5 on) one runs now
bat, mv   (image 7 on) the battery: the board's divider through the chip's 10-bit converter,
          decimal (`batt_n8` is it >> 2, the number the stock firmware compares with the six
          marks in the calibration), and the same in millivolts on the stock firmware's scale,
          43.5 mV a count of batt_n8 (`batt_mv`, reckoned here from bat when the image says no
          mv; a two-cell pack; not yet checked with a meter on our radio). 0: the converter did
          not answer. `tx_power_ok` is 0 when the image's gate would refuse the amplifier:
          under 6310 mV it keys with the amplifier off only
cal, nor  (image 7 on) 1 when the image read the factory's amplifier tables from the settings
          flash; that flash's ID (C46015 on our radio)
pam       (image 7 on) the most a module's transmission may ask of the amplifier where the
          radio listens, hex: the factory's low-power bias there (B4 on 70 cm on our radio),
          20 without the calibration
icrc      (images after 7311f95) the CRC-16 of the running image's body, read from its own head
          in the flash: bytes 12 and 13 of the system.img that was flashed, little-endian, so
          the line proves which build runs when the image's number stayed the same
key       FF none, FE more than one, D0..D3 a direct key, column and row of a matrix key
ptt       1 PTT-A, 2 the second PTT, 3 both

Exit 0 when the radio answered, 1 when it did not."""
import json
import os
import re
import sys
import time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "tools"))
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import screen_grab  # noqa: E402  (the repository's tools/: the shared screen-grab decoder)
import mini_mod  # noqa: E402  (a RAM module's image, its signature, its upload)

LINE = re.compile(r"BFSY (\d+) ((?:\w+=[0-9A-F]+ ?)+)$")
RESTART = re.compile(r"BFSY (\d+) restart$")
MOD_GONE = re.compile(r"BFSY \d+ mod (?:end|hung) ")
RX = re.compile(r"BFSY (\d+) rx ((?:\w+=[0-9A-F]+ ?)+)$")


TX_BATT_MIN_MV = 6310       # system/rf.h RF_TX_BATT_MIN_MV: under it image 7 keys with the amplifier off only


def batt_mv(raw):
    """the battery's ten bits in millivolts (system/cal.h BATT_MV): the stock firmware's voltage
    screen shows (raw >> 2) x 0.0435 V, so a count of the ten bits is 87/8 mV"""
    return raw * 87 // 8


def dbm_est(lv):
    """the level field in dBm, as this project reads a BK4829 (half a dB a step from -174)"""
    return int(lv, 16) // 2 - 174


def parse_rx(line):
    """the short measuring line as a dict, or None"""
    m = RX.match(line.strip())
    if not m:
        return None
    d = {"build": int(m.group(1))}
    for item in m.group(2).split():
        k, v = item.split("=")
        d[k] = v
    if "hz" not in d or "lv" not in d:
        return None
    d["dbm_est"] = dbm_est(d["lv"])
    return d


def parse(line):
    """the report line as a dict, or None"""
    m = LINE.match(line.strip())
    if not m:
        return None
    d = {"build": int(m.group(1))}
    for item in m.group(2).split():
        k, v = item.split("=")
        d[k] = v
    if "rf" not in d or "key" not in d:
        return None
    d["rf_chip_ok"] = d.get("rf") == "4829"
    for pin in ("lcd1", "lcd2"):
        if pin in d:
            v = int(d[pin], 16)
            d[pin + "_id"] = None if v & 0xFFFFFF in (0, 0xFFFFFF) else f"{v & 0xFFFFFF:06X}"
    if "spi" in d:
        v = (int(d["spi"], 16) >> 7) & 0xFFFFFF
        d["spi_id"] = None if v in (0, 0xFFFFFF) or d["spi"] == "EEEEEEEE" else f"{v:06X}"
    if "loop" in d:
        d["pins_follow"] = d["loop"] in ("F", "3F")
    if "px" in d and len(d["px"]) == 22:
        body = f"{int(d['px'], 16):088b}"[9:]
        d["px_rgb"] = [f"{int(body[k:k + 24], 2):06X}" for k in (0, 24, 48)]
    if "lv" in d and "hz" in d:
        d["dbm_est"] = dbm_est(d["lv"])
    if d.get("bat", "").isdigit():
        d["batt_raw"] = int(d["bat"])
        d["batt_n8"] = d["batt_raw"] >> 2
        d["batt_mv"] = batt_mv(d["batt_raw"])
        d["tx_power_ok"] = int(d["batt_mv"] >= TX_BATT_MIN_MV)
    if "pam" in d:
        d["pa_most"] = int(d["pam"], 16)
    d["keys"] = key_name(d["key"], d.get("ptt", "0"))
    return d


def key_name(key, ptt):
    """what the report's key and ptt fields say, in words"""
    k = int(key, 16)
    said = []
    if k == 0xFE:
        said.append("more than one key")
    elif (k & 0xF0) == 0xD0:
        said.append(f"direct key {k & 15}")
    elif k != 0xFF:
        said.append(f"matrix key column {k >> 4} row {k & 15}")
    p = int(ptt, 16)
    if p:
        said.append({1: "PTT-A", 2: "second PTT", 3: "both PTTs"}.get(p, f"ptt {p}"))
    return " + ".join(said) or "none"


def watch(port, seconds, out=print):
    """BFID once, then every report line for up to `seconds`; the changes of the keys, in
    order. Both PTTs down together (ptt=3) end it: the person at the radio says "done"."""
    port.reset_input_buffer()
    port.write(b"BFID\r\n")
    port.flush()
    t0 = time.monotonic()
    seen, last = [], None
    for line in lines_until(port, t0 + seconds):
        d = parse(line)
        if not d:
            continue
        now = (d["key"], d.get("ptt", "0"))
        out(f"{time.monotonic() - t0:7.1f} s  {line}")
        if now != last:
            last = now
            seen.append(now)
            out(f"           keys: {d['keys']}")
            if now[1] == "3" and len(seen) > 1:
                out("           both PTTs: done")
                break
    return seen


def lines_until(port, end):
    """text lines from the port until `end` (monotonic seconds)"""
    buf = bytearray()
    while time.monotonic() < end:
        buf += port.read(256)
        while b"\n" in buf:
            raw, _, rest = bytes(buf).partition(b"\n")
            buf[:] = rest
            yield raw.decode("ascii", "replace").strip()


GRAB_START_S, GRAB_S = 3.0, 20.0      # the first line comes at once; a whole screen is about 10 s at 9600


def grab_screen(port, tries=2, start_s=GRAB_START_S, whole_s=GRAB_S):
    """BFSG, then the screen-grab lines up to the end line: (try, lines), or None when no image
    answered. A grab that starts and breaks off is given back as it is: the check after it says
    what is wrong, and asking again would only hide that."""
    for n in range(1, tries + 1):
        port.reset_input_buffer()
        port.write(b"BFSG\r\n")
        port.flush()
        t0 = time.monotonic()
        got, buf = [], bytearray()
        while time.monotonic() < t0 + (whole_s if got else start_s):
            buf += port.read(256)
            while b"\n" in buf:
                raw, _, rest = bytes(buf).partition(b"\n")
                buf[:] = rest
                line = raw.decode("ascii", "replace").strip()
                if line.startswith("scr "):
                    got.append(line)
                    if line.startswith("scr e "):
                        return n, got
        if got:
            return n, got
    return None


def grabbed(lines):
    """what a grab holds: (w, h, fmt, px, colours) or screen_grab.Bad"""
    w, h, fmt, px = screen_grab.grab("\n".join(lines))
    return w, h, fmt, px, len({c for row in px.values() for c in row})


def ask(port, word, match, tries, wait_s=1.5):
    for n in range(1, tries + 1):
        port.reset_input_buffer()
        port.write(word + b"\r\n")
        port.flush()
        for line in lines_until(port, time.monotonic() + wait_s):
            got = match(line)
            if got:
                return n, line, got
    return None


def ask_tune(port, hz, tries=3, wait_s=1.5):
    """BFTU and the frequency, then the report that names it. The image also reports by itself
    at every change of its keys, so a report with another frequency may come first (a person
    at the radio, 2026-12-07): it is passed over while the wait lasts, and returned only when
    nothing better came, as the image's answer that it did not tune."""
    for n in range(1, tries + 1):
        port.reset_input_buffer()
        port.write(b"BFTU" + hz.encode() + b"\r\n")
        port.flush()
        last = None
        for line in lines_until(port, time.monotonic() + wait_s):
            d = parse(line)
            if d:
                last = (n, line, d)
                if d.get("hz") == hz and d.get("tune") == "1":
                    return last
        if last:
            return last
    return None


def restart(port, out=print, wait_s=12.0, tail_s=1.5):
    """BFUP, behind the end of a module that runs. The image takes the word only once no module
    runs, and keeps it until then: under the idle SAVER (2026-12-25) nothing answered, and the
    radio would have restarted at the next key. So a running module is asked to stop first; an
    earlier BFUP that waited for its end brings the restart line by itself."""
    got = ask(port, b"BFID", parse, 2, tail_s)
    if got and got[2].get("mod") == "5":
        out("a module runs: asking it to stop first")
        port.reset_input_buffer()
        port.write(b"BFMX\r\n")
        port.flush()
        end = time.monotonic() + wait_s
        buf, gone = b"", False
        while time.monotonic() < end:
            buf += port.read(256)
            *lines, buf = buf.split(b"\n")
            for raw in lines:
                line = raw.decode("ascii", "replace").strip()
                if RESTART.search(line):
                    return 1, line, True
                if not gone and MOD_GONE.search(line):
                    gone, end = True, time.monotonic() + tail_s
    return ask(port, b"BFUP", RESTART.match, 3, tail_s)


class StandIn:
    """a port for selftest: every request is echoed (as the K-plug cable does), and answered
    from the `silent`-th one on"""

    def __init__(self, answers, silent=0, noise=b""):
        self.answers, self.silent, self.noise = answers, silent, noise
        self.sent, self.pending = [], b""

    def reset_input_buffer(self):
        self.pending = b""

    def write(self, data):
        self.sent.append(bytes(data))
        self.pending = bytes(data) + self.noise
        if len(self.sent) > self.silent:
            self.pending += self.answers.get(bytes(data[:4]), b"")

    def flush(self):
        pass

    def read(self, n):
        out, self.pending = self.pending[:n], self.pending[n:]
        if not out:
            time.sleep(0.01)
        return out


def selftest():
    line = b"BFSY 0 rf=4829 r30=BFF1 lcd1=07C89F0 lcd2=1FFFFFF key=21 ptt=3 lcdfault=0\r\n"
    answers = {b"BFID": line, b"BFUP": b"BFSY 0 restart\r\n"}
    bad = []

    def check(what, ok):
        print(("ok   " if ok else "FAIL ") + what)
        if not ok:
            bad.append(what)

    p = StandIn(answers, noise=b"\xaaU\x01\x00p junk\r\nBFSY nonsense\r\n")
    got = ask(p, b"BFID", parse, 5, 0.05)
    check("the report is found behind the echo and other bytes",
          bool(got) and got[0] == 1 and got[2]["rf_chip_ok"] and got[2]["lcd1_id"] == "7C89F0"
          and got[2]["lcd2_id"] is None and got[2]["key"] == "21" and got[2]["ptt"] == "3" and got[2]["build"] == 0)
    check("only BFID went out", p.sent == [b"BFID\r\n"])
    p = StandIn(answers, silent=2)
    got = ask(p, b"BFID", parse, 5, 0.05)
    check("a radio that answers the third request", bool(got) and got[0] == 3)
    p = StandIn({})
    check("no answer is no answer, after five requests", ask(p, b"BFID", parse, 5, 0.05) is None and len(p.sent) == 5)
    p = StandIn(answers)
    got = ask(p, b"BFUP", RESTART.match, 3, 0.05)
    check("the restart line", bool(got) and p.sent == [b"BFUP\r\n"])
    said = []
    p = StandIn(answers)
    check("update with no module running: the report, then BFUP",
          bool(restart(p, said.append, 0.3, 0.05)) and p.sent == [b"BFID\r\n", b"BFUP\r\n"] and not said)
    busy = line.replace(b" lcdfault=0", b" lcdfault=0 mod=5")
    gone = b"ss wake\r\nBFSY 0 mod end 00000002\r\n"
    p = StandIn({b"BFID": busy, b"BFMX": gone, b"BFUP": answers[b"BFUP"]})
    check("update under a running module (the SAVER): it is stopped first",
          bool(restart(p, said.append, 0.3, 0.05)) and p.sent == [b"BFID\r\n", b"BFMX\r\n", b"BFUP\r\n"])
    p = StandIn({b"BFID": busy, b"BFMX": gone + line + answers[b"BFUP"]})
    check("an earlier BFUP that waited for the module: its restart line is enough",
          bool(restart(p, said.append, 0.3, 0.05)) and p.sent == [b"BFID\r\n", b"BFMX\r\n"])
    check("a report is not a restart, and an echo is neither",
          ask(StandIn({b"BFUP": line}), b"BFUP", RESTART.match, 2, 0.05) is None
          and parse("BFID") is None and parse("BFSY 0 restart") is None)
    bad_rf = parse("BFSY 0 rf=FFFF r30=FFFF lcd1=1FFFFFF lcd2=0000000 key=FF ptt=0 lcdfault=1")
    check("an absent RF chip and a silent panel are told as such",
          bad_rf is not None and not bad_rf["rf_chip_ok"] and bad_rf["lcd1_id"] is None and bad_rf["lcd2_id"] is None)
    check("register 0x30 is the chip's state, not its ID", got is not None and parse(line.decode())["rf_chip_ok"])
    one = parse("BFSY 1 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=3E44F87F loop=F key=D3 ptt=1 lcdfault=0")
    check("image 1's fields: an ID through SPI1 only, the pins following, the keys in words",
          one is not None and one["spi_id"] == "7C89F0" and one["lcd1_id"] is None and one["pins_follow"]
          and one["rf_chip_ok"] and one["keys"] == "direct key 3 + PTT-A"
          and parse("BFSY 1 rf=4829 r30=BFF1 spi=EEEEEEEE loop=5 key=FF ptt=0")["spi_id"] is None
          and not parse("BFSY 1 rf=4829 r30=BFF1 spi=FFFFFFFF loop=5 key=FF ptt=0")["pins_follow"])

    radio = parse("BFSY 1 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF loop=A key=FF ptt=0 lcdfault=0")
    check("what image 1 said on the radio: the ID through SPI1, nothing by hand",
          radio is not None and radio["spi_id"] == "83760F" and not radio["pins_follow"]
          and radio["lcd1_id"] is None and radio["keys"] == "none")
    two = parse("BFSY 2 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF spr=41BB07FF bid=FFFFFFFF "
                "mad=A8FF col=05FF pm=9CFF px=007C0000027E0200007C7C loop=2A key=12 ptt=0 lcdfault=0")
    check("what image 2 said on the radio: every field kept, the three pixels red, green, blue",
          two is not None and two["build"] == 2 and two["px_rgb"] == ["F80000", "04FC04", "0000F8"]
          and two["mad"] == "A8FF" and two["bid"] == "FFFFFFFF" and not two["pins_follow"]
          and two["keys"] == "matrix key column 1 row 2"
          and parse("BFSY 2 rf=4829 r30=BFF1 loop=3F key=FF ptt=0")["pins_follow"])

    class Pressed(StandIn):
        """answers BFID, then says a line for each of three changes of the keys"""

        def write(self, data):
            StandIn.write(self, data)
            for key, ptt in ((b"21", b"0"), (b"FF", b"0"), (b"FF", b"2")):
                self.pending += b"BFSY 0 rf=4829 r30=BFF1 key=" + key + b" ptt=" + ptt + b"\r\n"

    said = []
    p = Pressed({b"BFID": b"BFSY 0 rf=4829 r30=BFF1 key=FF ptt=0\r\n"})
    seen = watch(p, 0.2, said.append)
    check("a watch writes down every change of the keys, in order, and sends BFID once",
          seen == [("FF", "0"), ("21", "0"), ("FF", "0"), ("FF", "2")] and p.sent == [b"BFID\r\n"]
          and any("matrix key column 2 row 1" in x for x in said) and any("second PTT" in x for x in said))
    check("a watch with no radio sees nothing", watch(StandIn({}), 0.05, said.append) == [])

    class Done(Pressed):
        """as Pressed, then both PTTs, then a key that must not be read any more"""

        def write(self, data):
            Pressed.write(self, data)
            self.pending += b"BFSY 0 rf=4829 r30=BFF1 key=FF ptt=3\r\nBFSY 0 rf=4829 r30=BFF1 key=30 ptt=0\r\n"

    t0 = time.monotonic()
    seen = watch(Done({b"BFID": b"BFSY 0 rf=4829 r30=BFF1 key=FF ptt=0\r\n"}), 30, said.append)
    check("both PTTs end a watch at once",
          seen[-1] == ("FF", "3") and ("30", "0") not in seen and time.monotonic() - t0 < 5)
    # a screen in the radio's lines: 8 x 4 pixels, two bands of two rows, the first packed away
    # as it came (raw), a second screen with its last line lost
    import zlib

    rows = [bytes([0xF8, 0x00] * 8), bytes([0x07, 0xE0] * 8), bytes([0x00, 0x1F] * 8), bytes([0xFF, 0xFF] * 8)]
    crc = zlib.crc32(b"".join(rows)) & 0xFFFFFFFF
    shot = ["scr 1 8 4 1 16 2"]
    for k in (0, 2):
        band = (rows[k] + rows[k + 1]).hex()
        shot += [f"scr b {k // 2} 32 0", "scr d " + band[:40], "scr d " + band[40:]]
    shot.append(f"scr e {crc:08x} 2")
    screen = ("\r\n".join(shot) + "\r\n").encode()
    p = StandIn({b"BFSG": screen}, noise=b"BFSY 3 rf=4829 r30=BFF1 key=FF ptt=0\r\n")
    got = grab_screen(p, 2, 0.05, 0.5)
    seen = grabbed(got[1]) if got else None
    check("a grab: only the screen's lines, behind the echo and a report, whole and with a good CRC",
          bool(got) and got[0] == 1 and got[1] == shot and p.sent == [b"BFSG\r\n"] and seen[:3] == (8, 4, 1)
          and seen[3][0] == [0xF800] * 8 and seen[3][3] == [0xFFFF] * 8 and seen[4] == 4)
    p = StandIn({b"BFSG": screen}, silent=1)
    got = grab_screen(p, 2, 0.05, 0.5)
    check("a radio that answers the second grab request", bool(got) and got[0] == 2 and len(p.sent) == 2)
    p = StandIn({})
    check("no answer to a grab is no answer, after two requests",
          grab_screen(p, 2, 0.05, 0.5) is None and len(p.sent) == 2)

    def broken(lines):
        try:
            grabbed(lines)
        except screen_grab.Bad as e:
            return str(e)
        return None

    p = StandIn({b"BFSG": ("\r\n".join(shot[:-1]) + "\r\n").encode()})
    got = grab_screen(p, 2, 0.05, 0.2)
    check("a grab that breaks off is asked once, given back, and told as broken",
          bool(got) and len(p.sent) == 1 and got[1] == shot[:-1] and broken(got[1]) is not None)
    flipped = [ln.replace("scr d f8", "scr d f9") for ln in shot]
    check("one wrong bit in a grab is a wrong CRC", flipped != shot and "CRC" in (broken(flipped) or ""))
    four = ("BFSY 4 rf=4829 r30=BFF1 spi=41BB07FF hz=440850000 lv=0A5 sq=0 mon=0 tune=1 tkf=0 ms=1234 wd=1C mod=2 "
            "key=FF ptt=0 lcdfault=0")
    d = parse(four)
    check("image 4's report: the frequency, the level in dBm, the clock, the watchdog, the arena",
          d is not None and d["build"] == 4 and d["hz"] == "440850000" and d["dbm_est"] == -92 and d["ms"] == "1234"
          and d["wd"] == "1C" and d["mod"] == "2" and d["spi_id"] == "83760F" and d["keys"] == "none")
    d = parse(four.replace("BFSY 4", "BFSY 5").replace(" ms=", " bus=09 bop=240 ms=").replace("mod=2", "mod=5"))
    check("image 5's report: the bus's wait and a register read's time with the rest",
          d is not None and d["build"] == 5 and d["bus"] == "09" and d["bop"] == "240" and d["ms"] == "1234"
          and d["mod"] == "5" and d["dbm_est"] == -92)
    line7 = (four.replace("BFSY 4", "BFSY 7").replace(" ms=", " bus=0A bop=245 ms=")
             + " bat=731 mv=7949 cal=1 nor=C46015 pam=B4")
    d = parse(line7)
    check("the battery in millivolts as the image reckons it: 87/8 mV a count, the gate's mark between 580 and 581",
          (batt_mv(731), batt_mv(772), batt_mv(580), batt_mv(581)) == (7949, 8395, 6307, 6318)
          and batt_mv(580) < TX_BATT_MIN_MV <= batt_mv(581))
    check("image 7's report: the battery's reading, the calibration and the amplifier's most",
          d is not None and d["build"] == 7 and d["batt_raw"] == 731 and d["batt_n8"] == 182 and d["cal"] == "1"
          and d["batt_mv"] == 7949 == int(d["mv"]) and d["tx_power_ok"] == 1
          and parse(line7.replace("bat=731 mv=7949", "bat=580 mv=6307"))["tx_power_ok"] == 0
          and d["nor"] == "C46015" and d["pa_most"] == 180 and d["dbm_est"] == -92 and d["keys"] == "none")
    d = parse(line7.replace("BFSY 7", "BFSY 9") + " icrc=3A5C")
    check("a report with the image's own checksum at the end", d is not None and d["icrc"] == "3A5C")
    r = parse_rx("BFSY 4 rx hz=162550000 lv=06C no=45 gl=60 sq=0 ms=11931")
    check("the measuring line, and a report is not one",
          r is not None and r["hz"] == "162550000" and r["dbm_est"] == -120 and r["no"] == "45" and parse_rx(four) is None
          and parse("BFSY 4 rx hz=162550000 lv=06C no=45 gl=60 sq=0 ms=11931") is None)
    p = StandIn({b"BFTU": (four.replace("440850000", "162550000") + "\r\n").encode()})
    got = ask(p, b"BFTU162550000", parse, 3, 0.05)
    check("a tune: the word with the number, and the report that follows",
          bool(got) and p.sent == [b"BFTU162550000\r\n"] and got[2]["hz"] == "162550000")
    key = (four.replace("key=FF", "key=02") + "\r\n").encode()
    p = StandIn({b"BFTU": (four.replace("440850000", "162550000") + "\r\n").encode()}, noise=key)
    got = ask_tune(p, "162550000", 3, 0.05)
    check("a tune while a key is pressed: the key's report is passed over for the one that names the frequency",
          bool(got) and got[0] == 1 and got[2]["hz"] == "162550000" and got[2]["key"] == "FF")
    p = StandIn({b"BFTU": (four + "\r\n").encode()})
    got = ask_tune(p, "900000000", 3, 0.05)
    check("a tune the image does not take: its report with the old frequency comes back, asked once",
          bool(got) and got[2]["hz"] == "440850000" and len(p.sent) == 1)

    class Arena(StandIn):
        """takes a module's lines and runs it, as the image does"""

        def write(self, data):
            self.sent.append(bytes(data))
            self.pending += bytes(data)
            ln = data.decode().strip()
            if ln.startswith("BFML"):
                self.got = bytearray()
                self.pending += f"BFSY 4 ml {int(ln.split()[1], 16):05X} ok\r\n".encode()
            elif ln.startswith("BFMD"):
                self.got += bytes.fromhex(ln.split()[2])
                self.pending += f"BFSY 4 md {len(self.got):05X} ok\r\n".encode()
            elif ln == "BFMR":
                self.pending += self.answers[b"BFMR"]

    import tempfile

    said = []
    img = mini_mod.unsigned(bytes(range(120)), 4)
    with tempfile.TemporaryDirectory() as d:
        f, k = os.path.join(d, "t.m5u"), os.path.join(d, "key")
        open(f, "wb").write(img)
        open(k, "w").write("000102030405060708090a0b0c0d0e0f\n")
        p = Arena({b"BFMR": b"BFSY 4 mod run 00000001\r\nhello\r\nBFSY 4 mod end 00005AFE\r\n"})
        rc = run_module(p, f, k, said.append)
        check("a module: signed with the key file, sent whole, its line and its result printed",
              rc == 0 and mini_mod.is_signed(bytes(p.got)) and mini_mod.parts(bytes(p.got))[0] == bytes(range(120))
              and any(re.match(r"   module \d\d:\d\d:\d\d\.\d{3}: hello$", x) for x in said)
              and said[-1].startswith("MODULE END 00005AFE"))
        rc = run_module(Arena({b"BFMR": b"BFSY 4 mod no -5\r\n"}), f, k, said.append)
        check("a refusal says why", rc == 1 and said[-1].startswith("MODULE REFUSED -5: this image has no module key"))
        rc = run_module(Arena({b"BFMR": b"BFSY 4 mod run 00000001\r\nBFSY 4 rf=4829 key=FF ptt=0\r\n"
                                         b"BFSY 4 mod hung 00000001\r\n"}), f, k, said.append)
        check("a module the watchdog ended", rc == 3 and said[-1].startswith("MODULE HUNG 00000001"))
        p = Arena({b"BFMR": b"BFSY 4 mod run 00000001\r\nsurf 70cm 440.850 25k\r\n"})
        rc = run_module(p, f, k, said.append, run_s=0.3, stay=True)
        check("a module that is to stay: left running after its seconds, and without the word that is a failure",
              rc == 0 and said[-1].startswith("MODULE RUNNING (1 lines")
              and run_module(Arena({b"BFMR": b"BFSY 4 mod run 00000001\r\n"}), f, k, said.append, run_s=0.3) == 1
              and said[-1].startswith("NO MODULE RUN: the module did not end"))
        p = StandIn({b"BFMX": b"BFMX\r\nend sw=3\r\nBFSY 4 mod end 0006BA12\r\n"})
        rc = stop_module(p, said.append, 0.3)
        check("stop: the word, the module's last line, what it returned",
              rc == 0 and p.sent == [b"BFMX\r\n"] and said[-1].startswith("MODULE END 0006BA12 (stopped; 1 lines")
              and any(x.endswith(": end sw=3") for x in said[-2:]))
        check("stop with nothing running, and a module the watchdog had to end",
              stop_module(StandIn({}), said.append, 0.3) == 1 and said[-1].startswith("NO MODULE RUNNING")
              and stop_module(StandIn({b"BFMX": b"BFSY 4 rf=4829 key=FF ptt=0\r\nBFSY 4 mod hung 00000001\r\n"}),
                              said.append, 0.3) == 3 and said[-1].startswith("MODULE HUNG 00000001"))
        check("no key file, no module", run_module(Arena({}), f, os.path.join(d, "none"), said.append) == 2
              and run_module(StandIn({}), os.path.join(d, "none.m5u"), k, said.append) == 2)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def stop_module(port, out=print, wait_s=12.0):
    """ask the running module to stop: the exit code, after the lines `out` got"""
    t0 = time.monotonic()
    how, value, own = mini_mod.stop(port, out, wait_s)
    if how == "end":
        out(f"MODULE END {value:08X} (stopped; {len(own)} lines of its own, {time.monotonic() - t0:.1f} s)")
        return 0
    if how == "hung":
        out(f"MODULE HUNG {value:08X}: it would not stop, the watchdog ended it and the image came back up")
        return 3
    out("NO MODULE RUNNING: nothing answered the stop")
    return 1


def run_module(port, path, key_file, out=print, run_s=120.0, stay=False):
    """send the module in `path` and run it (its run may take run_s; with `stay`, one still
    running then is left running): the exit code, after the lines `out` got"""
    try:
        img = open(path, "rb").read()
        if not mini_mod.is_signed(img):
            img = mini_mod.sign(img, mini_mod.picmod.read_key(key_file))
        code, entry, serial = mini_mod.parts(img)
    except (OSError, ValueError) as e:
        out(f"NO MODULE: {e}")
        return 2
    out(f"module {os.path.basename(path)}: {len(img)} bytes, serial {serial:08X}, {len(mini_mod.lines(img))} lines")
    t0 = time.monotonic()
    try:
        how, value, own = mini_mod.upload(port, img, out, run_s, stay=stay)
    except mini_mod.Failed as e:
        out(f"NO MODULE RUN: {e}")
        return 1
    took = time.monotonic() - t0
    if how == "end":
        out(f"MODULE END {value:08X} ({len(own)} lines of its own, {took:.1f} s with the upload)")
        return 0
    if how == "running":
        out(f"MODULE RUNNING ({len(own)} lines of its own so far, {took:.1f} s with the upload): left running, "
            f"\"stop\" ends it")
        return 0
    if how == "no":
        out(f"MODULE REFUSED {value}: {mini_mod.REFUSALS.get(value, 'a code this tool does not know')}")
        return 1
    out(f"MODULE HUNG {value:08X}: the watchdog ended it and the image came back up ({took:.1f} s)")
    return 3


def store_app(port, slot, name, path, data_path, key_file, out=print):
    """keep the module in `path` (and the bytes in `data_path`, signed as data) as app `slot`:
    the exit code, after the lines `out` got"""
    try:
        img = open(path, "rb").read()
        key = mini_mod.picmod.read_key(key_file)
        if not mini_mod.is_signed(img):
            img = mini_mod.sign(img, key)
        mini_mod.parts(img)
        blob = mini_mod.data_blob(open(data_path, "rb").read(), key) if data_path else None
    except (OSError, ValueError) as e:
        out(f"NO APP: {e}")
        return 2
    try:
        n = mini_mod.store(port, img, slot, name)
        out(f"module kept as app {slot} {name.upper()}: {n} bytes")
        if blob:
            n = mini_mod.store(port, blob, slot)
            out(f"data kept behind it: {n} bytes")
    except mini_mod.Failed as e:
        out(f"APP NOT KEPT: {e}")
        return 1
    got = mini_mod.apps(port)
    out(f"APP KEPT {slot} {name.upper()}" + (f"; apps: {got}" if got else ""))
    return 0


def run_app(port, slot, out=print, run_s=120.0, stay=False):
    """run app `slot` as the launcher does: the exit code, after the lines `out` got"""
    t0 = time.monotonic()
    try:
        how, value, own = mini_mod.launch(port, slot, out, run_s, stay)
    except mini_mod.Failed as e:
        out(f"APP NOT RUN: {e}")
        return 1
    took = time.monotonic() - t0
    if how == "no":
        out(f"APP NOT RUN {value}: {mini_mod.STORE_REFUSALS.get(value, mini_mod.REFUSALS.get(value, 'a code this tool does not know'))}")
        return 1
    if how == "end":
        out(f"MODULE END {value:08X} ({len(own)} lines of its own, {took:.1f} s)")
        return 0
    if how == "running":
        out(f"MODULE RUNNING ({len(own)} lines of its own so far, {took:.1f} s): left running, \"stop\" ends it")
        return 0
    out(f"MODULE HUNG {value:08X}: the watchdog ended it and the image came back up ({took:.1f} s)")
    return 3


def main(argv):
    if argv[1:] == ["selftest"]:
        return selftest()
    storing = len(argv) in (6, 7, 8) and argv[2] == "store" and argv[3] in "1234567" and len(argv[3]) == 1 \
        and re.fullmatch(r"[A-Za-z0-9]{1,10}", argv[4]) is not None
    launching = len(argv) in (4, 5, 6) and argv[2] == "app" and argv[3] in "1234567" and len(argv[3]) == 1
    app_stay = launching and argv[-1] == "stay"
    if app_stay:
        argv = argv[:-1]
    app_s = int(argv[4]) if launching and len(argv) == 5 and argv[4].isdigit() else 120
    launching = launching and (len(argv) == 4 or argv[4].isdigit()) and 5 <= app_s <= 2400
    watching = len(argv) == 4 and argv[2] == "watch" and argv[3].isdigit() and 1 <= int(argv[3]) <= 2400
    grabbing = len(argv) in (3, 4) and argv[2] == "grab" and (len(argv) == 3 or argv[3].endswith(".png"))
    tuning = len(argv) == 4 and argv[2] == "tune" and argv[3].isdigit() and 8 <= len(argv[3]) <= 9
    module = len(argv) in (4, 5, 6, 7) and argv[2] == "mod"
    stay = module and argv[-1] == "stay"
    if stay:
        argv = argv[:-1]
    mod_s = 120
    if module and len(argv) > 4 and argv[4].isdigit():      # SECONDS: how long the module's run may take
        mod_s = int(argv.pop(4))
    module = module and len(argv) in (4, 5) and 5 <= mod_s <= 2400
    if not (watching or grabbing or tuning or module or storing or launching) and (
            len(argv) != 3 or argv[2] not in ("id", "update", "rx", "stop", "apps")):
        print(__doc__)
        return 2
    import serial

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = argv[1], 9600, 0.1
    s.dtr = s.rts = False
    s.open()
    try:
        if watching:
            seen = watch(s, int(argv[3]))
            if not seen:
                print("NO SYSTEM IMAGE ANSWERED: no BFSY line in the whole watch")
                return 1
            codes = [f"{k}/{p}" for k, p in seen]
            print(f"WATCHED up to {argv[3]} s: {len(seen)} states of the keys (key/ptt): {' '.join(codes)}")
            return 0
        if grabbing:
            got = grab_screen(s)
            if not got:
                print("NO SYSTEM IMAGE ANSWERED: two requests, no screen-grab line (image 3 on answers BFSG)")
                return 1
            for line in got[1]:
                print(line)
            try:
                w, h, fmt, px, colours = grabbed(got[1])
            except screen_grab.Bad as e:
                print(f"BROKEN GRAB (try {got[0]}): {len(got[1])} lines, {e}")
                return 1
            if len(argv) == 4:
                screen_grab.png(argv[3], px, 3, w, h)
                print(f"{argv[3]}: {3 * w} x {3 * h}")
            print(f"GRABBED (try {got[0]}): {w} x {h}, format {fmt}, {len(got[1])} lines, {colours} colours, CRC good")
            return 0
        if module:
            return run_module(s, argv[3], argv[4] if len(argv) == 5 else mini_mod.KEY_FILE,
                              run_s=mod_s + (0.0 if stay else 10.0), stay=stay)
        if argv[2] == "stop":
            return stop_module(s)
        if storing:
            data = argv[6] if len(argv) >= 7 and not argv[6].endswith(".key") else None
            keyf = argv[-1] if argv[-1].endswith(".key") else mini_mod.KEY_FILE
            return store_app(s, int(argv[3]), argv[4], argv[5], data, keyf)
        if launching:
            return run_app(s, int(argv[3]), run_s=app_s + (0.0 if app_stay else 10.0), stay=app_stay)
        if argv[2] == "apps":
            got = mini_mod.apps(s)
            if got is None:
                print("NO SYSTEM IMAGE ANSWERED: no apps line (image 10 on answers BFMQ)")
                return 1
            print("APPS " + " ".join(f"{k}={v}" for k, v in sorted(got.items())))
            return 0
        if tuning:
            got = ask_tune(s, argv[3])
            if not got:
                print("NO SYSTEM IMAGE ANSWERED: three requests, no BFSY line (image 4 on tunes)")
                return 1
            print(f"REPORT (try {got[0]}): {got[1]}")
            d = got[2]
            if d.get("hz") != argv[3] or d.get("tune") != "1":
                print(f"NOT TUNED: asked for {argv[3]} Hz, the image says hz={d.get('hz')} tune={d.get('tune')}")
                return 1
            print(f"TUNED {argv[3]} Hz: level {d['lv']} (about {d['dbm_est']} dBm), squelch {d.get('sq')}")
            return 0
        if argv[2] == "rx":
            got = ask(s, b"BFRS", parse_rx, 3)
            if not got:
                print("NO SYSTEM IMAGE ANSWERED: three requests, no measuring line (image 4 on answers BFRS)")
                return 1
            d = got[2]
            print(f"LEVEL (try {got[0]}): {got[1]}")
            print(json.dumps(d, indent=1, sort_keys=True))
            return 0
        if argv[2] == "id":
            got = ask(s, b"BFID", parse, 5)
            if not got:
                print("NO SYSTEM IMAGE ANSWERED: five requests, no BFSY line")
                return 1
            print(f"REPORT (try {got[0]}): {got[1]}")
            print(json.dumps(got[2], indent=1, sort_keys=True))
            return 0
        got = restart(s)
        if not got:
            print("NO SYSTEM IMAGE ANSWERED: three requests, no restart line")
            return 1
        print(f"RESTART (try {got[0]}): {got[1]}: the update core is next")
        return 0
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
