#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Talk to a BLOWFANG system image on a UV-5R Mini over its K-plug cable (9600 baud).

    python3 mini_system.py PORT id        ask for the report line ("BFID") and print it
    python3 mini_system.py PORT update    ask the image to restart into the update core ("BFUP")
    python3 mini_system.py selftest       this tool against a stand-in for the port, no radio

Only those two four-letter words are sent. Neither writes anything on the radio: "BFID" is
answered with one line, "BFUP" with "BFSY n restart" and a restart after which the update core
answers the flasher's pings without a key being held (radios/uv5rmini/system/main.c).

`id` prints the line and, as JSON, what it says:

    BFSY 0 rf=4829 r30=C1FE lcd1=07C89F0 lcd2=1FFFFFF key=FF ptt=0 lcdfault=0

rf, r30   registers 0x00 and 0x30 of the RF chip (4829 and C1FE on a healthy BK4829)
lcd1/2    25 bits read back from the display after its "read ID" command, on PB1 and on PB2:
          one idle bit, then the ID. 1FFFFFF is a pin nothing drove.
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
    d["rf_chip_ok"] = d.get("rf") == "4829" and d.get("r30") == "C1FE"
    for pin in ("lcd1", "lcd2"):
        if pin in d:
            v = int(d[pin], 16)
            d[pin + "_id"] = None if v & 0xFFFFFF in (0, 0xFFFFFF) else f"{v & 0xFFFFFF:06X}"
    return d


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
    line = b"BFSY 0 rf=4829 r30=C1FE lcd1=07C89F0 lcd2=1FFFFFF key=21 ptt=3 lcdfault=0\r\n"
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
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def main(argv):
    if argv[1:] == ["selftest"]:
        return selftest()
    if len(argv) != 3 or argv[2] not in ("id", "update"):
        print(__doc__)
        return 2
    import serial

    s = serial.Serial()
    s.port, s.baudrate, s.timeout = argv[1], 9600, 0.1
    s.dtr = s.rts = False
    s.open()
    try:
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
