"""tools/pluto_minilink.py: the Pluto as a radio of the K6 and Mini's data link and as the KISS
modem on TCP behind it. No Pluto here: packets against the radios' own C header, an over as a
frequency track and back out of its IQ, and two such modems with an air between them made of
their own tracks, with Ragtime's stand-in on each one's ports."""
import asyncio
import json
import os
import re
import subprocess
import sys
import threading
import time

import numpy as np
import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import bench_tnc as bt  # noqa: E402
import pluto_minilink as pm  # noqa: E402

HEADER = os.path.join(ROOT, "c", "k6", "mod", "minilink.h")
# ml_frame(out, ML_DATA, 0x2a, "\x01\x17hello Ragtime \xc0\xdb\0", 19), from the header compiled as it is
GOLD = ("54e03789ec925b418616bd1922f6307e3d1048f8add6ba8f6759c7a2bf34ca18305393df92eca7158adc"
        "f486554e5966778193d5c6918acde7d14e0932171371")


def test_the_packet_is_the_radios_own():
    data = b"\x01\x17hello Ragtime \xc0\xdb\x00"
    p = pm.packet(pm.ML_DATA, 0x2A, data)
    assert len(p) == 64 and p.hex() == GOLD
    src = open(HEADER).read()
    for name, val in (("ML_MAGIC", "0xAB"), ("ML_DATA", "1"), ("ML_ECHO", "2"), ("ML_MAX", "40"), ("ML_LEN", "64")):
        assert re.search(rf"#define {name} +{val}u?\b", src), name
    assert (pm.ML_MAGIC, pm.ML_DATA, pm.ML_ECHO, pm.ML_MAX, pm.ML_LEN) == (0xAB, 1, 2, 40, 64)
    assert pm.OVER_PKTS == bt.OVER_PKTS and pm.ML_MAX == bt.FRAME_MAX
    # on the air as the header's ml_air has it: 64 bytes of 0x55 (20 the chip's, ML_PRE in the FIFO), the sync, the packet
    assert "#define ML_PRE 44 " in src and "(uint8_t)(0x363E6B07u >> (8 * (i - ML_PRE)))" in src
    air = pm.over_bytes([data, b"two"], 0x2A)
    one = b"\x55" * 64 + bytes([0x07, 0x6B, 0x3E, 0x36])
    assert air == (b"\x55" * 45 + (one + p) * 2 + (one + pm.packet(pm.ML_DATA, 0x2B, b"two")) * 2 + b"\x55" * 90)
    assert pm.open_packet(p) == (1, pm.ML_DATA, 0x2A, data)
    swapped = bytes(p[i ^ 1] for i in range(64))
    assert pm.open_packet(swapped) == (2, pm.ML_DATA, 0x2A, data)
    assert pm.open_packet(bytes(b ^ 0xFF for b in p)) == (3, pm.ML_DATA, 0x2A, data)
    assert pm.open_packet(p[:20] + bytes([p[20] ^ 4]) + p[21:]) is None        # one bit wrong: not a packet
    assert pm.open_packet(p[:63]) is None
    assert pm.open_packet(pm.packet(pm.ML_DATA, 300, b"x" * 60)) == (1, pm.ML_DATA, 300 & 0xFF, b"x" * 40)


def test_the_packet_against_the_header_compiled(tmp_path):
    """with a C compiler here: the header's own ml_frame, byte for byte, for a few packets"""
    cc = next((c for c in ("cc", "gcc", "clang") if subprocess.run(["which", c], capture_output=True).returncode == 0), None)
    if cc is None:
        pytest.skip("no C compiler")
    cases = [(pm.ML_DATA, 0x2A, b"\x01\x17hello Ragtime \xc0\xdb\x00"), (pm.ML_ECHO, 255, b""),
             (pm.ML_DATA, 0, bytes(range(40))), (pm.ML_WIDE, 7, bytes(range(100, 158))),
             (pm.ML_WIDE, 8, b"S\x00\x00\x01abcdef")]
    body = "".join(
        "  { static const uint8_t d[] = {%s}; ml_frame(o, %d, %d, d, %d); for (int i = 0; i < 64; i++) printf(\"%%02x\", o[i]); "
        "printf(\"\\n\"); }\n" % (",".join(str(b) for b in d) or "0", k, q, len(d)) for k, q, d in cases)
    (tmp_path / "t.c").write_text('#include <stdint.h>\n#include <stdio.h>\n#include <string.h>\n#include "%s"\n'
                                  "int main(void) {\n  uint8_t o[64];\n%s  return 0;\n}\n" % (HEADER, body))
    r = subprocess.run([cc, "-o", str(tmp_path / "t"), str(tmp_path / "t.c")], capture_output=True, text=True)
    if r.returncode:
        pytest.skip("the header does not build alone on this host: " + r.stderr[-200:])
    got = subprocess.run([str(tmp_path / "t")], capture_output=True, text=True, check=True).stdout.split()
    assert got == [pm.packet(k, q, d).hex() for k, q, d in cases]
    assert got[0] == GOLD


def test_an_over_comes_back_out_of_its_iq():
    frames = [bytes([i, 0x15]) + bytes((i * 31 + j) & 0xFF for j in range(38)) for i in range(5)]
    frames[4] = b"\x05\x11short"
    track = pm.over_track(frames, 251)
    # five packets, each twice, behind 64 bytes of preamble and the sync: 133 bytes a copy, with lead and tail
    assert abs(len(track) / pm.FS_TRACK - (10 * 133 * 8 / 2400 + 0.45)) < 0.2
    assert float(np.max(np.abs(track))) <= 3000.0 and float(np.percentile(np.abs(track), 90)) > 1800.0
    for offset, noise in ((0.0, 0.003), (2700.0, 0.02), (-2700.0, 0.02)):
        pkts, line = pm.decode_burst(pm.track_iq(track, offset_hz=offset, noise=noise))
        assert [(p["kind"], p["seq"], p["data"]) for p in pkts] == [(pm.ML_DATA, (251 + i) & 0xFF, f)
                                                                     for i, f in enumerate(frames)], line
        assert "5 packet(s), 5 heard again, 0 with a bad check" in line
        assert not any(f.hex() in line for f in frames)
    assert pm.decode_burst(pm.track_iq(np.zeros(4800), level=0.0))[0] == []          # noise alone: nothing
    one, _ = pm.decode_burst(pm.track_iq(pm.over_track(frames[:1], 7, copies=1)))
    assert [(p["seq"], p["data"]) for p in one] == [(7, frames[0])]


def test_other_rates_and_what_is_measured_of_a_burst():
    """the rate trials (--baud): the same over at 4800 and 9600 baud comes back out of its IQ,
    and the burst's line says the rate found in it, its width and a damaged packet's wrong bits"""
    frames = [b"MINI DEV  40", bytes(range(40))]
    for baud, dev, wide in ((4800, 3000.0, (7e3, 13e3)), (9600, 4800.0, (15e3, 24e3))):
        track = pm.over_track(frames, 9, dev=dev, baud=baud)
        assert abs(len(track) / pm.FS_TRACK - (4 * 132 * 8 / baud + 0.45)) < 0.1
        m = {}
        pkts, line = pm.decode_burst(pm.track_iq(track, offset_hz=400.0, noise=0.01), baud=baud, detail=m)
        assert [(p["seq"], p["data"]) for p in pkts] == [(9, frames[0]), (10, frames[1])], line
        assert abs(m["rate_baud"] - baud) < 0.004 * baud and m["rate_from"] == "packets"
        assert wide[0] < m["width99_hz"] < wide[1] and abs(m["deviation_p99_hz"] - dev) < 0.1 * dev
        assert (m["syncs"], m["packets"], m["again"], m["bad"]) == (4, 2, 2, 0)
        assert abs(m["data_deviation_hz"][1] - dev) < 0.12 * dev and m["data_deviation_hz"][0] < dev
        assert f"at {baud} baud: rate found" in line and "kHz" in line
    # read at another rate than it was sent at: no packet, and the rate found says which it was
    m = {}
    pkts, line = pm.decode_burst(pm.track_iq(pm.over_track(frames, 9, baud=4800)), baud=6347, detail=m)
    assert pkts == [] and m["syncs"] == 0 and abs(m["rate_baud"] - 4800) < 20 and m["rate_from"] == "burst"
    # the link's own rate keeps its line, unless the measurements are asked for
    pkts, line = pm.decode_burst(pm.track_iq(pm.over_track(frames, 9)))
    assert len(pkts) == 2 and "rate found" not in line
    # a radio's ident in Morse behind the data (a tone at its own deviation) is in the burst's
    # p99 and not in the data's deviation or width
    tone = 4300.0 * np.sin(2 * np.pi * 800 * np.arange(2 * pm.FS_TRACK) / pm.FS_TRACK)
    m = {}
    pm.decode_burst(pm.track_iq(np.concatenate([pm.over_track(frames, 9, dev=1500.0), tone])), detail=m)
    assert m["deviation_p99_hz"] > 4000 and 1300 < m["data_deviation_hz"][1] < 1750 and m["width99_hz"] < 7000
    # a packet whose check fails: how many of the bits every packet has alike are wrong
    air = bytearray(pm.packet(pm.ML_DATA, 3, b"x" * 12))
    assert pm.known_errors(air) == 0
    air[50] ^= 0x81
    air[5] ^= 0x01                                   # (in the data: not one of the known bits)
    assert pm.open_packet(air) is None and pm.known_errors(air) == 2
    swapped = bytes(air[i ^ 1] ^ 0xFF for i in range(64))
    assert pm.known_errors(swapped) == 2             # whichever way round the receiver hands it over
    assert pm.known_errors(bytes(range(64))) > 40    # nothing of the link's


class Air:
    """the channel between two stand-in rigs: what one sends, the other's ear gets as a burst of
    IQ made from the sender's own track, when the over is out"""

    def __init__(self):
        self.rigs, self.sends, self.lock = [], [], threading.Lock()


class StandInRig:
    fs = pm.FS

    def __init__(self, air, name, over_s=0.3, lose=()):
        self.air, self.name, self.over_s, self.lose = air, name, over_s, set(lose)
        self.ears, self.sent, self.listening, self.floors = [], 0, False, []
        air.rigs.append(self)

    def listen(self, floor):
        rig = self
        rig.floors.append(floor)

        class Ear:
            def __init__(self):
                self.q, self.on = [], True
                rig.listening = True

            def poll(self):
                return self.q.pop(0) if self.q else None

            def busy(self):
                return any(r.keyed for r in rig.air.rigs if r is not rig)

            def floor(self):
                return 1e-6

            def alive(self):
                return True

            def error(self):
                return None

            def stop(self):
                self.on = False
                rig.listening = False

        e = Ear()
        self.ears.append(e)
        return e

    keyed = False

    def send(self, track, what):
        assert not self.listening, "the receiver was on while an over went out"
        with self.air.lock:
            assert not any(r.keyed for r in self.air.rigs), "two overs at once"
            self.keyed = True
        self.sent += 1
        self.air.sends.append((self.name, what, len(track) / pm.FS_TRACK))
        time.sleep(self.over_s)
        iq = pm.track_iq(track, pad_s=0.3, seed=self.sent)
        self.keyed = False
        if self.sent in self.lose:
            return
        for r in self.air.rigs:
            if r is not self and r.ears and r.ears[-1].on:
                r.ears[-1].q.append(iq)


def two_modems(tmp_path, a_args, b_args, lose_a=(), seconds=40.0, baud=pm.BAUD, beacon_a=0, gears_b=None,
               echo_b=False, heard_b=None):
    """modem A and modem B, each a PlutoRadio on a stand-in rig behind bench_tnc's ports, and
    `plain` on each: -> (A's result, B's result, the two modems' counts, the air)"""
    air, ports, done = Air(), {}, {}

    def serve(name, lose):
        o = bt.options(["serve", "--kiss-port", "0", "--cmd-port", "0", "--seconds", str(seconds), "--leave-after", "0.5"])
        radio = pm.PlutoRadio(StandInRig(air, name, lose=lose), lambda s: done.setdefault("log", []).append(f"{name} {s}"),
                              baud=pm.BAUD if gears_b and name == "B" else baud,
                              beacon=beacon_a if name == "A" else 0, beacon_after=1.0,
                              gears=gears_b if name == "B" else None, echo=echo_b and name == "B",
                              heard=heard_b if name == "B" else None)
        done[name] = asyncio.run(bt.serve_run(
            o, lambda s: None, radios=[radio],
            ready=lambda hosts, radios: ports.update({name: (hosts[0].kiss_port, hosts[0].cmd_port)})))

    threads = [threading.Thread(target=serve, args=("A", lose_a)), threading.Thread(target=serve, args=("B", ()))]
    for t in threads:
        t.start()
    while len(ports) < 2:
        assert all(t.is_alive() for t in threads)
        time.sleep(0.01)
    rc = {}

    def plain(name, args):
        out = tmp_path / f"plain-{name}.json"
        rc[name] = bt.main(["plain", str(out), "--kiss-port", str(ports[name][0]), "--cmd-port", str(ports[name][1]),
                            "--seconds", str(seconds - 10), "--every", "0"] + args)

    pt = [threading.Thread(target=plain, args=("B", b_args)), threading.Thread(target=plain, args=("A", a_args))]
    for t in pt:
        t.start()
    for t in pt + threads:
        t.join(seconds + 20)
        assert not t.is_alive()
    res = {n: json.loads((tmp_path / f"plain-{n}.json").read_text()) for n in "AB"}
    return res["A"], res["B"], done, air, rc


def test_two_modems_carry_frames_both_ways(tmp_path, capsys):
    heard = tmp_path / "heard.jsonl"
    a, b, done, air, rc = two_modems(tmp_path, ["--send", "30,255", "--expect", "1"],
                                     ["--send", "200", "--first", "51", "--after-heard", "2", "--expect", "2"],
                                     heard_b=str(heard))
    assert rc == {"A": 0, "B": 0}, (a["why"], b["why"], done.get("log"))
    # --heard: B's eight data packets, a JSON line each, in the order heard
    lines = [json.loads(x) for x in heard.read_text().splitlines()]
    assert len(lines) == 8 and all(len(bytes.fromhex(x["data"])) <= pm.ML_MAX for x in lines)
    assert [x["seq"] for x in lines] == sorted(x["seq"] for x in lines) and lines[0]["utc"].endswith("+00:00")
    assert [h["says"] for h in b["heard"]] == ["AG7EW 01", "AG7EW 02"] and all(h["good"] for h in b["heard"])
    assert [h["says"] for h in a["heard"]] == ["AG7EW 51"] and a["heard"][0]["bytes"] == 200
    assert [s["says"] for s in b["sent"]] == ["AG7EW 51"]
    ma, mb = done["A"]["modems"][0], done["B"]["modems"][0]
    # A: eight pieces in two overs of five and three; B: 200 bytes in six pieces, two overs, behind A's
    assert ma["to_radio"] == 8 and ma["radio"]["overs"] == 2 and ma["radio"]["packets_sent"] == 8
    assert mb["to_radio"] == 6 and mb["radio"]["overs"] == 2 and mb["radio"]["packets_heard"] == 8 and mb["from_radio"] == 8
    assert ma["radio"]["packets_heard"] == 6 and ma["radio"]["errors"] == [] and ma["left_waiting"] == 0
    assert [s[0] for s in air.sends] == ["A", "A", "B", "B"]
    assert [r["line"] for r in a["reports"]] == ["PTT ON", "PTT OFF"]
    # an ear that starts again behind an over knows the quiet channel's level from the one before it
    assert air.rigs[0].floors[0] is None and air.rigs[0].floors[1:] == [1e-6] * 2
    assert not any(h in "".join(done["log"]) for h in ("AG7EW 0", "4147374557"))       # no frame's bytes in a log


def test_a_burst_is_read_at_whichever_gear_it_came_at():
    """--baud auto: a burst tried at each of the gears gives its packets and says its rate"""
    frames = [b"AG7EW GEAR 1", bytes(range(40))]
    for baud in pm.GEARS:
        m = {}
        pkts, line = pm.decode_burst(pm.track_iq(pm.over_track(frames, 3, baud=baud), offset_hz=-300.0, noise=0.01),
                                     detail=m, gears=pm.GEARS)
        assert [(p["seq"], p["data"]) for p in pkts] == [(3, frames[0]), (4, frames[1])], (baud, line)
        assert m["gear"] == baud and (m["syncs"], m["packets"], m["again"], m["bad"]) == (4, 2, 2, 0), (baud, m)
        assert abs(m["rate_baud"] - baud) < 0.004 * baud and f"at {baud} baud: rate found" in line
    # a rate that is no gear: nothing read; one of the gears, too weak to read: the rate measured names it
    m = {}
    pkts, _ = pm.decode_burst(pm.track_iq(pm.over_track(frames, 3, baud=3600)), detail=m, gears=pm.GEARS)
    assert pkts == [] and m["gear"] == pm.BAUD and m["packets"] == 0


def test_a_modem_in_auto_follows_the_far_ends_gear(tmp_path, capsys):
    """A stays at 4800 baud; B (--baud auto, at 2400 to begin with) reads A's over, and answers at 4800"""
    a, b, done, air, rc = two_modems(tmp_path, ["--send", "100", "--expect", "1"],
                                     ["--send", "30", "--first", "51", "--after-heard", "1", "--expect", "1"],
                                     baud=4800, gears_b=pm.GEARS)
    assert rc == {"A": 0, "B": 0}, (a["why"], b["why"], done.get("log"))
    assert [h["says"] for h in b["heard"]] == ["AG7EW 01"] and [h["says"] for h in a["heard"]] == ["AG7EW 51"]
    rb = done["B"]["modems"][0]["radio"]
    assert rb["gears"] == list(pm.GEARS) and rb["gear"] == 4800 and rb["shifts"] == 1
    assert rb["burst_log"][0]["gear"] == 4800 and rb["burst_log"][0]["packets"] == 3
    assert any("the far end is at 4800 baud" in line for line in done["log"])
    assert [s[0] for s in air.sends] == ["A", "B"] and air.sends[1][2] < 1.5       # B's one packet twice, at 4800


def test_a_modem_that_echoes_answers_each_over_at_its_rate(tmp_path, capsys):
    """--baud auto --echo: A at 6347 baud sends one frame; B reads it and answers with a packet
    of its own at 6347, which A's modem reads (a packet for a radio's log, no frame of a program's)"""
    a, b, done, air, rc = two_modems(tmp_path, ["--send", "30", "--expect", "1"], ["--expect", "1"],
                                     baud=6347, gears_b=pm.GEARS, echo_b=True, seconds=22.0)
    assert rc["B"] == 0 and rc["A"] != 0, (b["why"], done.get("log"))     # (A waits for a frame, and none is one)
    assert [h["says"] for h in b["heard"]] == ["AG7EW 01"]
    rb, ra = done["B"]["modems"][0]["radio"], done["A"]["modems"][0]["radio"]
    assert rb["answers"] == 1 and rb["gear"] == 6347 and rb["overs"] == 1 and rb["packets_sent"] == 1
    assert ra["packets_heard"] == 1 and ra["burst_log"][0]["packets"] == 1 and "answers" not in ra
    assert [s[0] for s in air.sends] == ["A", "B"] and a["heard"] == []


def test_two_modems_at_another_rate_keep_what_they_measured(tmp_path, capsys):
    a, b, done, air, rc = two_modems(tmp_path, ["--send", "100", "--expect", "0"], ["--expect", "1"], baud=4800)
    assert rc == {"A": 0, "B": 0}, (a["why"], b["why"], done.get("log"))
    assert [h["says"] for h in b["heard"]] == ["AG7EW 01"] and b["heard"][0]["good"]
    ra, rb = done["A"]["modems"][0]["radio"], done["B"]["modems"][0]["radio"]
    assert ra["baud"] == 4800 and ra["burst_log"] == [] and ra["packets_sent"] == 3
    (m,) = rb["burst_log"]
    assert abs(m["rate_baud"] - 4800) < 20 and m["packets"] == 3 and m["again"] == 3 and m["bad"] == 0
    assert m["seqs"] == [1, 2, 3] and 2500 < m["deviation_p99_hz"] < 3500 and 7000 < m["width99_hz"] < 13000
    assert air.sends[0][2] < 2.0                    # three packets twice at 4800 baud: 1.3 s with lead and tail
    assert any("at 4800 baud: rate found 4800 baud" in line for line in done["log"])


def test_a_modem_sends_overs_of_its_own_for_a_receiver_under_test(tmp_path, capsys):
    """--beacon: full overs with nobody's frames in them, numbered, one behind the other"""
    a, b, done, air, rc = two_modems(tmp_path, ["--expect", "0"], ["--expect", "0"], seconds=16.0, beacon_a=2)
    ra, rb = done["A"]["modems"][0]["radio"], done["B"]["modems"][0]["radio"]
    assert (ra["overs"], ra["packets_sent"], rb["packets_heard"]) == (2, 10, 10), done.get("log")
    assert [s[0] for s in air.sends] == ["A", "A"] and all("5 packet(s)" in s[1] for s in air.sends)
    assert done["A"]["modems"][0]["to_radio"] == 0 and done["B"]["modems"][0]["from_radio"] == 10
    assert pm.PlutoRadio(None, None, beacon=1).q[4] == b"AG7EW RATE 005"


def test_a_lost_over_is_a_lost_frame_and_the_answering_end_says_so(tmp_path, capsys):
    """nothing repeats at this layer (as Ragtime's plain KISS has it): with A's second over lost,
    the 255-byte frame never completes, B hears one whole frame of the two and sends nothing"""
    a, b, done, air, rc = two_modems(tmp_path, ["--send", "30,255"],
                                     ["--send", "60", "--first", "51", "--after-heard", "2", "--expect", "2"],
                                     lose_a=(2,), seconds=16.0)
    assert rc == {"A": 0, "B": 1}
    assert [h["says"] for h in b["heard"]] == ["AG7EW 01"] and b["sent"] == [] and b["pieces_left_over"] == 4
    assert "nothing sent" in b["why"] and [s[0] for s in air.sends] == ["A", "A"]


def free_ports():
    import socket
    socks = [socket.socket() for _ in range(2)]
    for s in socks:
        s.bind(("127.0.0.1", 0))
    ports = [s.getsockname()[1] for s in socks]
    for s in socks:
        s.close()
    return ports


def test_pluto_bench_tnc_is_the_modem_with_the_benchs_defaults(tmp_path, monkeypatch, capsys):
    """`pluto_bench.py tnc`: its options as the modem gets them, and the modem's whole run on a
    stand-in rig: an over for what `plain` hands it, the counts in --out, gone when `plain` has left"""
    import pluto_bench as pb
    got = {}
    monkeypatch.setattr(pm, "run", lambda a: got.update(vars(a)))
    pb.main(["tnc", "--kiss-port", "8130", "--cmd-port", "8330"])
    assert (got["hz"], got["gain"], got["dev"], got["rx_gain"], got["minutes"], got["leave_after"]) == \
        (440_850_000, -40.0, 3000.0, 20, 10.0, 0.0)
    assert got["rf_off"] is False and got["offset_hz"] == 0.0 and "uri" in got and got["out"] is None
    with pytest.raises(SystemExit):
        pb.main(["tnc", "--kiss-port", "8130"])                 # both ports, always
    monkeypatch.undo()

    air = Air()
    made = []
    monkeypatch.setattr(pm, "Rig", lambda a, t_end: made.append((a.gain, t_end)) or StandInRig(air, "P"))
    k, c = free_ports()
    out = tmp_path / "tnc-far.json"
    rc = {}
    t = threading.Thread(target=lambda: rc.update(plain=bt.main(
        ["plain", str(tmp_path / "plain.json"), "--kiss-port", str(k), "--cmd-port", str(c), "--send", "30",
         "--seconds", "20"])))
    t.start()
    pb.main(["tnc", "--kiss-port", str(k), "--cmd-port", str(c), "--gain", "-30", "--minutes", "0.5", "--leave-after", "0.5",
             "--out", str(out)])
    t.join(30)
    assert rc == {"plain": 0} and made and made[0][0] == -30.0
    res = json.loads(out.read_text())
    m = res["modems"][0]
    assert res["radio"] == "pluto" and (m["kiss_port"], m["cmd_port"]) == (k, c)
    assert m["to_radio"] == 1 and m["radio"]["overs"] == 1 and m["radio"]["packets_sent"] == 1 and m["left_waiting"] == 0
    assert [s[:2] for s in air.sends] == [("P", "link over, 1 packet(s)")]
    said = capsys.readouterr().out
    assert "link modem on 440850000 Hz" in said and "1 frame(s) to the Pluto, 0 from it, 1 over(s)" in said


def test_the_rig_is_the_parrots_ear_and_the_benchs_send(monkeypatch):
    """Rig: the ear is pluto_parrot's Listener on the channel (with the floor handed on), a send
    is pluto_bench's send (ident before and after, the PTT lock and owner check are in there)"""
    import types
    import pluto_bench as pb
    import pluto_parrot as pp
    calls = []

    class L:
        def __init__(self, a, rate, q, t_end, floor=None):
            import queue
            calls.append(("listen", a.hz, rate, q, floor))
            self.bursts, self.err = queue.Queue(), None
            self.det = types.SimpleNamespace(burst=None, floor=3e-7)

        def alive(self):
            return True

        def stop(self):
            calls.append(("stop",))

    monkeypatch.setattr(pp, "Listener", L)
    monkeypatch.setattr(pb, "send", lambda *a: calls.append(("send",) + a[1:]))
    a = types.SimpleNamespace(hz=440_850_000, offset_hz=0.0, gain=-30.0, rate=pb.RATE, uri=None, rf_off=False, rx_gain=20)
    rig = pm.Rig(a, time.time() + 60)
    ear = rig.listen(None)
    assert ear.poll() is None and not ear.busy() and ear.alive() and ear.floor() == 3e-7 and ear.error() is None
    ear.rx.bursts.put((np.ones(4, np.complex64), 0.1))
    ear.rx.det.burst = [1]
    assert ear.busy() and len(ear.poll()) == 4
    ear.stop()
    rig.send(np.zeros(10), "an over")
    rig.listen(3e-7)
    assert calls == [("listen", 440_850_000, pb.RATE, pb.RATE // pp.FS, None), ("stop",),
                     ("send", 440_850_000, 0.0, -30.0, pb.RATE, None, True, "an over"),
                     ("listen", 440_850_000, pb.RATE, pb.RATE // pp.FS, 3e-7)]
    with pytest.raises(SystemExit):                             # the bench's limits are pluto_bench's own
        pm.Rig(types.SimpleNamespace(hz=146_520_000, offset_hz=0.0, gain=-30.0), 0)
    with pytest.raises(SystemExit):
        pm.Rig(types.SimpleNamespace(hz=440_850_000, offset_hz=0.0, gain=0.0), 0)


def test_fast_link_over():
    # the Mini's fast link (mod/link.h LINK_COPIES=1, LINK_PRE_NEXT=0, LINK_MANY_PKTS 20) at
    # 4800: each packet once, the chip's own 20 bytes of preamble before every one after the first
    frames = [b"FAST %02d AG7EW" % i for i in range(20)]
    air = pm.over_bytes(frames, 1, copies=1, baud=4800, pre_next=0)
    full = pm.over_bytes(frames, 1, copies=2, baud=4800)
    assert len(full) - len(air) == 40 * (64 + 4 + 64) - (132 + 19 * (20 + 4 + 64))
    for baud in (2400, 4800):
        pkts, _ = pm.decode_burst(pm.track_iq(pm.over_track(frames, 1, copies=1, baud=baud, pre_next=0),
                                              offset_hz=300.0, noise=0.01), baud=baud)
        assert [p["seq"] for p in pkts] == list(range(1, 21)), baud
        assert [bytes(p["data"]) for p in pkts] == frames


def test_wide_packets():
    # minilink.h ML_WIDE (the Mini's LINK_WIDE): 58 data bytes, no call sign in the packet
    src = open(HEADER).read()
    assert re.search(r"#define ML_WIDE +3\b", src) and re.search(r"#define ML_WIDE_MAX +58\b", src)
    data = bytes([ord("S"), 9, 0, 9]) + bytes(range(54))
    p = pm.packet(pm.ML_WIDE, 3, data)
    assert pm.open_packet(p) == (1, pm.ML_WIDE, 3, data)
    assert pm.open_packet(pm.packet(pm.ML_DATA, 3, data))[3] == data[:40]          # a plain one stops at 40
    frames = [data, b"S" + bytes(57), b"plain AG7EW"]
    pkts, _ = pm.decode_burst(pm.track_iq(pm.over_track(frames, 1, copies=1, baud=4800, pre_next=0),
                                          offset_hz=-200.0, noise=0.01), baud=4800)
    assert [(p["kind"], bytes(p["data"])) for p in pkts] == [(pm.ML_WIDE, frames[0]), (pm.ML_WIDE, frames[1]),
                                                              (pm.ML_DATA, frames[2])]
def test_fast_over_with_carrier_gaps():
    # --gap-ms: bare carrier between copies, as the Mini's modem leaves it while it loads the next
    frames = [b"GAP %02d AG7EW" % i for i in range(6)]
    track = pm.over_track(frames, 1, copies=1, baud=4800, pre_next=0, gap_ms=150.0)
    plain = pm.over_track(frames, 1, copies=1, baud=4800, pre_next=0)
    assert abs((len(track) - len(plain)) / pm.FS_TRACK - 5 * (0.150 + 16 / 4800)) < 0.002   # (gaps + 2 pad bytes each)
    pkts, _ = pm.decode_burst(pm.track_iq(track, offset_hz=200.0, noise=0.01), baud=4800)
    assert [bytes(p["data"]) for p in pkts] == frames
