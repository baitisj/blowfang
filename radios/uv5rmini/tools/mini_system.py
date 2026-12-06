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
    python3 mini_system.py selftest       this tool against a stand-in for the port, no radio

Only those two four-letter words are sent (`watch` sends "BFID" once, then only listens). Neither writes anything on the radio: "BFID" is
answered with one line, "BFUP" with "BFSY n restart" and a restart after which the update core
answers the flasher's pings without a key being held (radios/uv5rmini/system/main.c).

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
key       FF none, FE more than one, D0..D3 a direct key, column and row of a matrix key
ptt       1 PTT-A, 2 the second PTT, 3 both

Exit 0 when the radio answered, 1 when it did not."""
import json
import re
import sys
import time

LINE = re.compile(r"BFSY (\d+) ((?:\w+=[0-9A-F]+ ?)+)$")
RESTART = re.compile(r"BFSY (\d+) restart$")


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
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def main(argv):
    if argv[1:] == ["selftest"]:
        return selftest()
    watching = len(argv) == 4 and argv[2] == "watch" and argv[3].isdigit() and 1 <= int(argv[3]) <= 2400
    if not watching and (len(argv) != 3 or argv[2] not in ("id", "update")):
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
        if argv[2] == "id":
            got = ask(s, b"BFID", parse, 5)
            if not got:
                print("NO SYSTEM IMAGE ANSWERED: five requests, no BFSY line")
                return 1
            print(f"REPORT (try {got[0]}): {got[1]}")
            print(json.dumps(got[2], indent=1, sort_keys=True))
            return 0
        got = ask(s, b"BFUP", RESTART.match, 3)
        if not got:
            print("NO SYSTEM IMAGE ANSWERED: three requests, no restart line")
            return 1
        print(f"RESTART (try {got[0]}): {got[1]}: the update core is next")
        return 0
    finally:
        s.close()


if __name__ == "__main__":
    sys.exit(main(sys.argv))
