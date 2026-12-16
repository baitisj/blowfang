#!/usr/bin/env python3
"""bench_bms.py: hamlet's Bluetooth adapter reads one of Jeff's own batteries' BMS (battery
management system) over Bluetooth LE, for the bench runner's ble.bms step: what the battery
advertises, its GATT table, and its state of charge when it speaks the JBD (Jiabaida /
"Xiaoxiang") protocol, the one most LiFePO4 batteries with a phone app use. Written for
PigAlarm (github.com/baitisj/pigalarm), whose ESP32-P4 is to read the repeater battery's charge
and send a low-battery alarm to the K6.

  bench_bms.py read OUT.json --name NAME [--scan S] [--listen S] [--reads N] [--every S]

It scans up to --scan seconds for the battery by its advertised name (exactly NAME, one of
NAMES), connects, writes down every service and characteristic with its properties, reads every
readable characteristic, turns on every notification and listens --listen seconds without
writing anything (a BMS that talks by itself shows it here). Then, when the battery has the JBD
service (FF00 with FF01 notify and FF02 write, or the FF06 / FF07 / FF08 variant), it asks for
the basic information N times, --every S apart (JBD 0x03: voltage, current, remaining and full
capacity, cycles, protection flags, state of charge, MOSFETs, temperatures), once for the cell
voltages (0x04) and once for the hardware name (0x05). When it has Eco-Worthy's newer BMC
service instead (0001 with 0003 notify and 0002 write: an "ECOxxxx" battery), it sends that
protocol's handshake and asks once for the model, firmware and pack, then N times for the battery
(0x21: voltage, current, charge, health, Ah, cycles, temperatures) and status (0x20: MOSFETs,
alarms, balancing), then once for the cell voltages (0x22). At the end, and whatever happened, it
disconnects and has BlueZ forget the battery.

Read only: the JBD read requests in READS and the Eco-Worthy ones in ECO_READS are the only
bytes it ever writes (the write and factory-mode commands, which change a BMS's settings or switch
its MOSFETs, are never sent), each only after the GATT table showed its service. A phone with the battery's app
open holds the battery's one link: then the battery does not advertise, and the step says so.

Only Jeff's own batteries, by their names in NAMES or their addresses (ADDR_SHA256: hashed, so
the address stays off a public branch; a battery may put its name only in its scan response, or
show another one): the neighbours' lamps and phones are never named, connected to or logged, only
counted (and how many of them look like a JBD BMS). Its address goes into OUT.json as its maker's
prefix only (A5:C2:37:XX:XX:XX), because a job's logs can go to a public branch; any other address
in a message is masked.

It exits 0 when the battery was found, connected to and its GATT table read, and when a JBD
service answered with a state of charge (a battery with no JBD service passes with "protocol":
null: its table is the finding; an Eco-Worthy one passes with "protocol": "eco" and its charge).
OUT.json has "adv", "gatt", "reads" (readable characteristics), "notifications", "jbd" or "eco"
(each decoded answer, raw hex kept), "soc", "pass" and "why".

It needs bleak (hamlet: the venv ~/blowfang-work/venvs/ble, which the runner uses for this
step). `selftest` runs a session against a stand-in JBD battery, with no Bluetooth at all.
SPDX-License-Identifier: MIT"""
import argparse
import asyncio
import contextlib
import datetime
import hashlib
import json
import re
import signal
import subprocess
import sys
import time

NAMES = (                      # Jeff's own batteries, by the name each advertises
    "BATT_29C3",               # a 150 Ah LiFePO4 (Eco-Worthy app); ran the repeater until 2026-12-15
    "BATT_46B0",               # the one that runs the repeater from 2026-12-15 7:36 PM PT (labels: 29C3
)                              # advertises its BMS model, 46B0 "ECO46B0", so the address finds them)
ADDR_SHA256 = {                # each one's address too, as the sha256 of "AA:BB:CC:DD:EE:FF" (the
    "BATT_29C3": "13fc58671b3b85ebd6b85fadd5a0d6fbc9f21db139d7240fe653c36daa307e72",  # address stays off
    "BATT_46B0": "f14eb35895bbb9a7de17d9b61c77c4555e2c5ee8d21dc06651353d14c811b9d1",
}                              # a public branch; the name may be in the scan response only, or none)
JBD_SERVICES = (               # (service, notify, write), 16-bit UUIDs
    ("ff00", "ff01", "ff02"),  # JBD / Xiaoxiang, most batteries
    ("ff06", "ff07", "ff08"),  # the same frames on Eleksol's module
)
SCAN_MAX, LISTEN_MAX, READS_MAX, EVERY_MIN, EVERY_MAX = 120.0, 60.0, 10, 1.0, 60.0
ANSWER_S = 3.0                 # a JBD answer comes in well under a second
RE_ADDR = re.compile(r"(?<![0-9A-Fa-f])(?:[0-9A-Fa-f]{2}[:_-]){5}[0-9A-Fa-f]{2}(?![0-9A-Fa-f])")


def jbd_cmd(cmd):
    """a JBD read request: DD A5 cmd 00 checksum(2) 77; the checksum is 0x10000 minus the sum of
    cmd and length"""
    body = bytes([cmd, 0])
    return b"\xdd\xa5" + body + ((0x10000 - sum(body)) & 0xFFFF).to_bytes(2, "big") + b"\x77"


READS = {                      # every byte this tool ever writes to a battery
    0x03: jbd_cmd(0x03),       # basic information
    0x04: jbd_cmd(0x04),       # cell voltages
    0x05: jbd_cmd(0x05),       # hardware name
}
ECO_SERVICE = ("0001", "0003", "0002")   # (service, notify, write): Eco-Worthy's newer BMS
#   (RB Controls / Humsienk "BMC-04S", advertising as "ECOxxxx" with the last 4 digits of its address;
#   Jeff's repeater battery from 2026-12-15 evening), as aiobmsble's humsienk_bms reads it


def eco_cmd(cmd):
    """an Eco-Worthy BMC read request: AA cmd 00 checksum(2), the checksum the sum of cmd and
    length, little-endian"""
    body = bytes([cmd, 0])
    return b"\xaa" + body + (sum(body) & 0xFFFF).to_bytes(2, "little")


ECO_READS = {                  # every byte this tool ever writes to an Eco-Worthy BMC battery
    0x00: eco_cmd(0x00),       # handshake (answers AA 00 00 00 00)
    0x11: eco_cmd(0x11),       # model (BMC-04S001)
    0x20: eco_cmd(0x20),       # status: MOSFETs, alarms, balancing, uptime
    0x21: eco_cmd(0x21),       # battery: voltage, current, charge, health, Ah, cycles, temperatures
    0x22: eco_cmd(0x22),       # cell voltages
    0x40: eco_cmd(0x40),       # pack: rated capacity, cells, chemistry
    0xF5: eco_cmd(0xF5),       # firmware version
}
WRITES = frozenset(READS.values()) | frozenset(ECO_READS.values())
ECO_STATUS = (                 # Eco-Worthy BMC 0x20 status bits, bit 0 first ("" = a switch, not an alarm)
    "charge overcurrent",
    "charge overtemperature",
    "charge undertemperature",
    "cell overvoltage",
    "pack overvoltage",
    "front-end IC error",
    "charging stopped",
    "",
    "charge overcurrent warning",
    "charge overtemperature warning",
    "charge undertemperature warning",
    "cell overvoltage warning",
    "pack overvoltage warning",
    "cell difference warning",
    "cell difference too large",
    "",
    "discharge overcurrent",
    "discharge overtemperature",
    "discharge undertemperature",
    "cell undervoltage",
    "short circuit",
    "pack undervoltage",
    "discharging stopped",
    "",
    "discharge overcurrent warning",
    "discharge overtemperature warning",
    "discharge undertemperature warning",
    "cell undervoltage warning",
    "pack undervoltage warning",
    "MOSFET overtemperature warning",
    "MOSFET overtemperature",
    "pre-discharge MOSFET on",
)
PROTECTION = (                 # JBD 0x03 protection bits, bit 0 first
    "cell overvoltage",
    "cell undervoltage",
    "pack overvoltage",
    "pack undervoltage",
    "charge overtemperature",
    "charge undertemperature",
    "discharge overtemperature",
    "discharge undertemperature",
    "charge overcurrent",
    "discharge overcurrent",
    "short circuit",
    "front-end IC error",
    "MOSFET software lock",
)


def utc():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%H:%M:%S.%f")[:-3]


def mask(text):
    """every Bluetooth address in text made unreadable"""
    return RE_ADDR.sub("XX:XX:XX:XX:XX:XX", str(text))


def addr_hash(addr):
    return hashlib.sha256(str(addr).upper().encode()).hexdigest()


def prefix_only(addr):
    """an address with only its maker's prefix left (A5:C2:37:XX:XX:XX)"""
    p = str(addr).upper().split(":")
    return ":".join(p[:3] + ["XX"] * 3) if len(p) == 6 else "XX:XX:XX:XX:XX:XX"


def u16(b, i):
    return int.from_bytes(b[i:i + 2], "big")


def s16(b, i):
    return int.from_bytes(b[i:i + 2], "big", signed=True)


class JbdFramer:
    """JBD answers as they arrive in notifications (one answer can take several): -> whole frames
    DD cmd status len data(len) checksum(2) 77 with a good checksum"""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data):
        self.buf += data
        out = []
        while True:
            i = self.buf.find(b"\xdd")
            if i < 0:
                self.buf.clear()
                return out
            del self.buf[:i]
            if len(self.buf) < 4:
                return out
            n = 4 + self.buf[3] + 3
            if len(self.buf) < n:
                return out
            f = bytes(self.buf[:n])
            if f[-1] == 0x77 and (0x10000 - sum(f[2:n - 3])) & 0xFFFF == u16(f, n - 3):
                out.append(f)
                del self.buf[:n]
            else:
                del self.buf[:1]           # not a frame start after all: look for the next DD


class EcoFramer:
    """Eco-Worthy BMC answers as they arrive -> whole frames AA cmd len data(len) checksum(2, the
    little-endian sum of cmd, len and data) with a good checksum"""

    def __init__(self):
        self.buf = bytearray()

    def feed(self, data):
        self.buf += data
        out = []
        while True:
            i = self.buf.find(b"\xaa")
            if i < 0:
                self.buf.clear()
                return out
            del self.buf[:i]
            if len(self.buf) < 3:
                return out
            n = 3 + self.buf[2] + 2
            if len(self.buf) < n:
                return out
            f = bytes(self.buf[:n])
            if sum(f[1:n - 2]) & 0xFFFF == int.from_bytes(f[n - 2:n], "little"):
                out.append(f)
                del self.buf[:n]
            else:
                del self.buf[:1]


def le(b, i, n, signed=False):
    return int.from_bytes(b[i:i + n], "little", signed=signed)


def eco_data(frame, cmd, least):
    d = frame[3:3 + frame[2]]
    if frame[1] != cmd or len(d) < least:
        raise ValueError(f"not a whole 0x{cmd:02x} answer")
    return d


def eco_battery(frame):
    """an Eco-Worthy BMC 0x21 answer -> its fields: mV, signed mA (+ charging), %, mAh, u16
    cycles, then signed whole-degree temperatures (four cell sensors, the MOSFETs, ambient)"""
    d = eco_data(frame, 0x21, 20)
    t = [int.from_bytes(d[i:i + 1], "little", signed=True) for i in range(20, min(len(d), 26))]
    return {
        "voltage_v": le(d, 0, 4) / 1000,
        "current_a": le(d, 4, 4, True) / 1000,
        "soc_pct": d[8],
        "health_pct": d[9],
        "remaining_ah": le(d, 10, 4) / 1000,
        "full_ah": le(d, 14, 4) / 1000,
        "cycles": le(d, 18, 2),
        "temps_c": t[:4],
        "mosfet_c": t[4] if len(t) > 4 else None,
        "ambient_c": t[5] if len(t) > 5 else None,
    }


def eco_status(frame):
    """an Eco-Worthy BMC 0x20 answer -> MOSFETs, heater, alarms, balancing, uptime"""
    d = eco_data(frame, 0x20, 14)
    st = le(d, 4, 4)
    return {
        "uptime": "%dd %02d:%02d" % (le(d, 0, 2), d[2], d[3]),
        "status": f"{st:08x}",
        "charge_fet": bool(st >> 7 & 1),
        "heater": bool(st >> 15 & 1),
        "discharge_fet": bool(st >> 23 & 1),
        "alarms": [n for b, n in enumerate(ECO_STATUS) if n and st >> b & 1],
        "balancing": f"{le(d, 8, 3):06x}",
        "disconnected": f"{le(d, 11, 3):06x}",
    }


def eco_cells(frame):
    d = eco_data(frame, 0x22, 2)
    return [le(d, i, 2) / 1000 for i in range(0, len(d) - 1, 2) if le(d, i, 2)]


def eco_pack(frame):
    d = eco_data(frame, 0x40, 14)
    return {"rated_ah": le(d, 8, 4) / 1000, "cells": d[12], "chemistry": {1: "LiFePO4"}.get(d[13], d[13])}


def eco_text(frame):
    return frame[3:3 + frame[2]].rstrip(b"\x00").decode("ascii", "replace")


def jbd_basic(frame):
    """a JBD 0x03 answer -> its fields (units in the names). Positions are in the data, which
    starts at frame[4]; a set bit 7 in the first temperature-control byte would mean current and
    capacity in 100 mA / 100 mAh steps instead of 10 (some newer boards)."""
    d = frame[4:4 + frame[3]]
    if frame[1] != 0x03 or frame[2] != 0 or len(d) < 23:
        raise ValueError("not a whole 0x03 answer")
    ntc = d[22]
    temps = [round((u16(d, 23 + 2 * k) - 2731) / 10, 1) for k in range(ntc) if 25 + 2 * k <= len(d)]
    prot = u16(d, 16)
    return {
        "voltage_v": u16(d, 0) / 100,
        "current_a": s16(d, 2) / 100,
        "remaining_ah": u16(d, 4) / 100,
        "full_ah": u16(d, 6) / 100,
        "cycles": u16(d, 8),
        "made": "%04d-%02d-%02d" % (2000 + (u16(d, 10) >> 9), (u16(d, 10) >> 5) & 15, u16(d, 10) & 31),
        "balancing": f"{u16(d, 12) | (u16(d, 14) << 16):08x}",
        "protection": prot,
        "protection_names": [n for b, n in enumerate(PROTECTION) if prot >> b & 1],
        "version": f"{d[18] >> 4}.{d[18] & 15}",
        "soc_pct": d[19],
        "charge_fet": bool(d[20] & 1),
        "discharge_fet": bool(d[20] & 2),
        "cells": d[21],
        "temps_c": temps,
    }


def jbd_cells(frame):
    d = frame[4:4 + frame[3]]
    return [u16(d, i) / 1000 for i in range(0, len(d) - 1, 2)]


def jbd_name(frame):
    return frame[4:4 + frame[3]].decode("ascii", "replace")


def text_of(data):
    return "".join(chr(c) if 32 <= c < 127 else "." for c in data)


async def session(backend, o, log, now=time.monotonic, sleep=asyncio.sleep):
    """the read; backend finds, connects to and forgets the battery. -> the result's dict"""
    res = {"name": o.name, "found": False, "connected": False, "adv": None, "gatt": [], "reads": [],
           "notifications": [], "protocol": None, "jbd": [], "soc": None, "errors": []}
    try:
        dev, adv, others = await backend.find(o.name, o.scan)
        res["others_seen"], res["jbd_like_seen"] = others if isinstance(others, int) else others[0], \
            0 if isinstance(others, int) else others[1]
        if dev is None:
            res["pass"], res["why"] = False, (
                f"'{o.name}' did not advertise in {o.scan:g} s, by name or address ({res['others_seen']} other "
                f"advertisers heard, {res['jbd_like_seen']} of them JBD-like): out of range, or a phone with its "
                "app open holds its one link")
            return res
        res["found"], res["adv"] = True, adv
        log(f"found {o.name} at {adv['addr']} rssi {adv.get('rssi')} dBm")
        async with backend.connect(dev) as c:
            res["connected"] = True
            res["gatt"] = c.gatt()
            log(f"connected: {len(res['gatt'])} services")
            for s in res["gatt"]:
                for ch in s["chars"]:
                    if "read" in ch["props"]:
                        try:
                            v = await c.read(ch["handle"])
                            res["reads"].append({"char": ch["uuid"], "handle": ch["handle"], "hex": v.hex(),
                                                 "text": text_of(v)})
                        except Exception as e:     # an encrypted characteristic answers with an error
                            res["reads"].append({"char": ch["uuid"], "handle": ch["handle"], "error": mask(repr(e))})
            framer, frames, eframer, eframes = JbdFramer(), [], EcoFramer(), []

            def note(uuid, handle, data):
                data = bytes(data)
                res["notifications"].append({"utc": utc(), "char": uuid, "handle": handle, "hex": data.hex()})
                frames.extend(framer.feed(data))
                eframes.extend(eframer.feed(data))

            for s in res["gatt"]:
                for ch in s["chars"]:
                    if {"notify", "indicate"} & set(ch["props"]):
                        try:
                            await c.notify(ch["handle"], lambda d, u=ch["uuid"], h=ch["handle"]: note(u, h, d))
                        except Exception as e:
                            res["errors"].append(mask(f"notify {ch['uuid']}: {e!r}"))
            if o.listen:
                log(f"listening {o.listen:g} s, writing nothing")
                await sleep(o.listen)
            res["unasked"] = len(res["notifications"])
            jbd = c.jbd_chars()
            eco = None if jbd else c.eco_chars()
            if eco:
                res["protocol"], res["eco"] = "eco", []
                await eco_session(c, eco, o, res, eframes, log, now, sleep)
            if jbd:
                res["protocol"] = "jbd"
                frames.clear()
                plan = [0x03] * o.reads + [0x04, 0x05]
                for k, cmd in enumerate(plan):
                    if k and cmd == 0x03:
                        await sleep(o.every)
                    await c.write(jbd, READS[cmd])
                    t_end = now() + ANSWER_S
                    while not any(f[1] == cmd for f in frames) and now() < t_end:
                        await sleep(0.05)
                    got = [f for f in frames if f[1] == cmd]
                    frames.clear()
                    if not got:
                        res["jbd"].append({"utc": utc(), "cmd": cmd, "answer": None})
                        log(f"JBD 0x{cmd:02x}: no answer in {ANSWER_S:g} s")
                        continue
                    f = got[0]
                    e = {"utc": utc(), "cmd": cmd, "hex": f.hex()}
                    try:
                        if cmd == 0x03:
                            e["basic"] = jbd_basic(f)
                            res["soc"] = e["basic"]["soc_pct"]
                            b = e["basic"]
                            log(f"JBD basic: {b['soc_pct']} % {b['voltage_v']:.2f} V {b['current_a']:+.2f} A "
                                f"{b['remaining_ah']:.2f}/{b['full_ah']:.2f} Ah temps {b['temps_c']}")
                        elif cmd == 0x04:
                            e["cells_v"] = jbd_cells(f)
                            log(f"JBD cells: {e['cells_v']}")
                        else:
                            e["hw"] = jbd_name(f)
                            log(f"JBD hardware: {e['hw']}")
                    except ValueError as x:
                        e["error"] = str(x)
                    res["jbd"].append(e)
    except asyncio.CancelledError:
        raise
    except Exception as e:                 # BlueZ's errors come in many classes
        res["errors"].append(mask(repr(e)))
        log(f"error: {mask(repr(e))}")
    finally:
        backend.forget()
    if not res["found"]:
        res.setdefault("pass", False)
        res.setdefault("why", "the scan failed: " + "; ".join(res["errors"]))
    elif not res["connected"] or not res["gatt"]:
        res["pass"], res["why"] = False, "found but no GATT table: " + ("; ".join(res["errors"]) or "connect failed")
    elif res["protocol"] == "jbd" and res["soc"] is None:
        res["pass"], res["why"] = False, "the JBD service is there but no basic-information answer came"
    elif res["protocol"] == "jbd":
        ok = sum(1 for e in res["jbd"] if e["cmd"] == 3 and "basic" in e)
        res["pass"], res["why"] = True, f"JBD BMS, state of charge {res['soc']} % ({ok} of {o.reads} reads answered)"
    elif res["protocol"] == "eco" and res["soc"] is None:
        res["pass"], res["why"] = False, "the Eco-Worthy BMC service is there but no battery answer came"
    elif res["protocol"] == "eco":
        ok = sum(1 for e in res["eco"] if e["cmd"] == 0x21 and "battery" in e)
        res["pass"], res["why"] = True, (f"Eco-Worthy BMC BMS, state of charge {res['soc']} % ({ok} of {o.reads} "
                                         "reads answered)")
    else:
        res["pass"], res["why"] = True, (f"no JBD or Eco-Worthy service: {len(res['gatt'])} services written down, "
                                         f"{res['unasked']} notifications unasked")
    return res


async def eco_session(c, ch, o, res, frames, log, now, sleep):
    """an Eco-Worthy BMC battery: handshake, model, firmware and pack once, then the battery and
    status answers o.reads times o.every apart, then the cell voltages"""
    plan = [0x00, 0x11, 0xF5, 0x40]
    for k in range(o.reads):
        plan += [("wait",)] if k else []
        plan += [0x21, 0x20]
    plan += [0x22]
    decode = {0x11: ("model", eco_text), 0xF5: ("firmware", eco_text), 0x40: ("pack", eco_pack),
              0x20: ("status", eco_status), 0x21: ("battery", eco_battery), 0x22: ("cells_v", eco_cells)}
    frames.clear()
    for cmd in plan:
        if cmd == ("wait",):
            await sleep(o.every)
            continue
        await c.write(ch, ECO_READS[cmd])
        t_end = now() + ANSWER_S
        while not any(f[1] == cmd for f in frames) and now() < t_end:
            await sleep(0.05)
        got = [f for f in frames if f[1] == cmd]
        frames.clear()
        if not got:
            res["eco"].append({"utc": utc(), "cmd": cmd, "answer": None})
            log(f"ECO 0x{cmd:02x}: no answer in {ANSWER_S:g} s")
            continue
        e = {"utc": utc(), "cmd": cmd, "hex": got[0].hex()}
        if cmd in decode:
            key, fn = decode[cmd]
            try:
                e[key] = v = fn(got[0])
            except ValueError as x:
                e["error"] = str(x)
            else:
                if cmd == 0x21:
                    res["soc"] = v["soc_pct"]
                    log(f"ECO battery: {v['soc_pct']} % {v['voltage_v']:.3f} V {v['current_a']:+.3f} A "
                        f"{v['remaining_ah']:.2f}/{v['full_ah']:.2f} Ah health {v['health_pct']} % "
                        f"cycles {v['cycles']} temps {v['temps_c']} mos {v['mosfet_c']} amb {v['ambient_c']}")
                elif cmd == 0x20:
                    log(f"ECO status: charge FET {'on' if v['charge_fet'] else 'OFF'}, discharge FET "
                        f"{'on' if v['discharge_fet'] else 'OFF'}, alarms {v['alarms'] or 'none'}, "
                        f"balancing {v['balancing']}, up {v['uptime']}")
                else:
                    log(f"ECO {key}: {v}")
        res["eco"].append(e)


class Bluez:
    """the real thing: bleak on BlueZ"""

    def __init__(self):
        self.addr = None

    def forget(self):
        if not self.addr:
            return
        with contextlib.suppress(OSError, subprocess.SubprocessError):
            r = subprocess.run(["bluetoothctl", "--timeout", "5", "devices"], capture_output=True, text=True, timeout=15)
            if self.addr in r.stdout.upper():
                subprocess.run(["bluetoothctl", "--timeout", "5", "remove", self.addr], capture_output=True,
                               text=True, timeout=15)

    async def find(self, name, timeout):
        from bleak import BleakScanner
        seen, jbd, hit = set(), set(), asyncio.get_running_loop().create_future()
        want = ADDR_SHA256.get(name)

        def cb(dev, ad):
            by = "name" if (ad.local_name or dev.name) == name else "address" if addr_hash(dev.address) == want else None
            if by:
                if not hit.done():
                    hit.set_result((dev, ad, by))
            else:
                seen.add(dev.address)      # counted, never written down
                if any(str(u).lower().startswith(("0000ff00", "0000ff06")) for u in ad.service_uuids) or \
                        dev.address.upper().startswith(("A4:C1:3", "A5:C2:3", "AA:C2:37")):
                    jbd.add(dev.address)   # (JBD-like: its service or a JBD module's maker prefix)

        async with BleakScanner(cb):
            with contextlib.suppress(asyncio.TimeoutError):
                await asyncio.wait_for(asyncio.shield(hit), timeout)
        if not hit.done():
            return None, None, (len(seen), len(jbd))
        dev, ad, by = hit.result()
        self.addr = dev.address.upper()
        return dev, {
            "addr": prefix_only(dev.address),
            "matched_by": by,
            "name": ad.local_name,
            "rssi": ad.rssi,
            "tx_power": ad.tx_power,
            "service_uuids": list(ad.service_uuids),
            "manufacturer_data": {str(k): v.hex() for k, v in ad.manufacturer_data.items()},
            "service_data": {k: v.hex() for k, v in ad.service_data.items()},
        }, len(seen)

    @contextlib.asynccontextmanager
    async def connect(self, dev):
        from bleak import BleakClient

        def short(u):
            u = str(u).lower()
            return u[4:8] if u.endswith("-0000-1000-8000-00805f9b34fb") and u.startswith("0000") else u

        class Link:
            def __init__(self, c):
                self.c = c

            def gatt(self):
                return [{"uuid": short(s.uuid), "handle": s.handle, "chars": [
                    {"uuid": short(ch.uuid), "handle": ch.handle, "props": list(ch.properties),
                     "descriptors": [short(d.uuid) for d in ch.descriptors]} for ch in s.characteristics]}
                        for s in self.c.services]

            async def read(self, handle):
                return bytes(await self.c.read_gatt_char(handle))

            async def notify(self, handle, cb):
                await self.c.start_notify(handle, lambda _h, d: cb(d))

            def jbd_chars(self):
                for svc, rx, tx in JBD_SERVICES:
                    for s in self.c.services:
                        if short(s.uuid) != svc:
                            continue
                        chars = {short(ch.uuid): ch for ch in s.characteristics}
                        if rx in chars and tx in chars:
                            return chars[tx]
                return None

            def eco_chars(self):
                svc, rx, tx = ECO_SERVICE
                for s in self.c.services:
                    chars = {short(ch.uuid): ch for ch in s.characteristics}
                    if short(s.uuid) == svc and rx in chars and tx in chars:
                        return chars[tx]
                return None

            async def write(self, ch, data):
                assert data in WRITES
                await self.c.write_gatt_char(ch, data, response="write-without-response" not in ch.properties)

        async with BleakClient(dev, timeout=20) as c:
            yield Link(c)


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    rd = sub.add_parser("read")
    rd.add_argument("out")
    rd.add_argument("--name", required=True, help=f"the battery's advertised name, one of NAMES ({', '.join(NAMES)})")
    rd.add_argument("--scan", type=float, default=30.0, help="seconds to look for it")
    rd.add_argument("--listen", type=float, default=5.0, help="seconds to listen before writing anything")
    rd.add_argument("--reads", type=int, default=3, help="JBD basic-information reads")
    rd.add_argument("--every", type=float, default=5.0, help="seconds between them")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "read":
        if o.name not in NAMES:
            ap.error(f"--name: one of Jeff's own batteries ({', '.join(NAMES)})")
        if not (0 < o.scan <= SCAN_MAX and 0 <= o.listen <= LISTEN_MAX and 1 <= o.reads <= READS_MAX
                and EVERY_MIN <= o.every <= EVERY_MAX):
            ap.error(f"--scan up to {SCAN_MAX:g}, --listen up to {LISTEN_MAX:g}, --reads 1..{READS_MAX}, "
                     f"--every {EVERY_MIN:g}..{EVERY_MAX:g}")
    return o


def log(msg):
    print(utc(), mask(msg), flush=True)


def main_read(o, backend=None):
    backend = backend or Bluez()

    async def run():
        task = asyncio.ensure_future(session(backend, o, log))
        loop = asyncio.get_running_loop()
        for s in (signal.SIGTERM, signal.SIGINT):
            with contextlib.suppress(NotImplementedError, RuntimeError):
                loop.add_signal_handler(s, task.cancel)
        return await task

    try:
        res = asyncio.run(run())
    except asyncio.CancelledError:
        backend.forget()
        log("stopped: disconnected and forgotten")
        return 2
    json.dump(res, open(o.out, "w"), indent=1)
    log(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
    return 0 if res["pass"] else 1


def eco_answer(cmd, data):
    """an Eco-Worthy BMC answer frame, as a battery sends it"""
    body = bytes([cmd, len(data)]) + bytes(data)
    return b"\xaa" + body + (sum(body) & 0xFFFF).to_bytes(2, "little")


def sample_eco_battery(soc=42):
    """a 4-cell 150 Ah pack: 13.130 V, -1.150 A, 63.460 of 150.000 Ah, health 100 %, 3 cycles,
    cells 21/20/20/20 C, MOSFETs 24 C, ambient -3 C"""
    d = (13130).to_bytes(4, "little") + (-1150).to_bytes(4, "little", signed=True) + bytes([soc, 100])
    d += (63460).to_bytes(4, "little") + (150000).to_bytes(4, "little") + (3).to_bytes(2, "little")
    d += bytes([21, 20, 20, 20, 24, (-3) & 0xFF])
    return eco_answer(0x21, d)


def sample_eco_status(bits=(1 << 7) | (1 << 23)):
    return eco_answer(0x20, (0).to_bytes(2, "little") + bytes([5, 9]) + bits.to_bytes(4, "little") + bytes(7))


def jbd_answer(cmd, data):
    """a JBD answer frame, as a battery sends it"""
    body = bytes([0, len(data)]) + bytes(data)
    return bytes([0xDD, cmd]) + body + ((0x10000 - sum(body)) & 0xFFFF).to_bytes(2, "big") + b"\x77"


def sample_basic(soc=80):
    """a 4-cell 150 Ah pack: 13.32 V, -1.50 A, 120.00 of 150.00 Ah, 12 cycles, two sensors 21.5 / 20.0 C"""
    d = bytearray()
    for v in (1332, (-150) & 0xFFFF, 12000, 15000, 12, (25 << 9) | (6 << 5) | 1, 0, 0, 0):
        d += v.to_bytes(2, "big")
    d += bytes([0x10, soc, 0x03, 4, 2])
    for t in (2731 + 215, 2731 + 200):
        d += t.to_bytes(2, "big")
    return jbd_answer(0x03, d)


class StandIn:
    """a JBD battery: it answers each read request, each answer cut in two notifications; silent
    makes it a battery with no JBD service, never one that never advertises"""

    def __init__(self, never=False, silent=False, soc=80, eco=False):
        self.never, self.silent, self.soc, self.eco = never, silent, soc, eco
        self.forgot, self.writes = 0, []

    def forget(self):
        self.forgot += 1

    async def find(self, name, timeout):
        await asyncio.sleep(0)
        if self.never:
            return None, None, 7
        return "batt", {"addr": "A5:C2:37:XX:XX:XX", "name": name, "rssi": -70, "service_uuids": ["ff00"]}, 7

    @contextlib.asynccontextmanager
    async def connect(self, dev):
        outer = self

        class Link:
            def __init__(self):
                self.cbs = {}

            def gatt(self):
                if outer.eco:
                    return [{"uuid": "0001", "handle": 10, "chars": [
                        {"uuid": "0002", "handle": 11, "props": ["write"], "descriptors": []},
                        {"uuid": "0003", "handle": 13, "props": ["notify"], "descriptors": ["2902"]}]}]
                if outer.silent:
                    return [{"uuid": "180a", "handle": 1, "chars": [
                        {"uuid": "2a29", "handle": 2, "props": ["read"], "descriptors": []}]}]
                return [{"uuid": "ff00", "handle": 16, "chars": [
                    {"uuid": "ff01", "handle": 17, "props": ["read", "notify"], "descriptors": ["2902"]},
                    {"uuid": "ff02", "handle": 20, "props": ["write-without-response", "write"],
                     "descriptors": []}]}]

            async def read(self, handle):
                return b"ECO" if outer.silent else b"\x00"

            async def notify(self, handle, cb):
                self.cbs[handle] = cb

            def jbd_chars(self):
                return None if outer.silent or outer.eco else "ff02"

            def eco_chars(self):
                return "0002" if outer.eco else None

            async def write(self, ch, data):
                assert data in WRITES
                outer.writes.append(data)
                if outer.eco:
                    f = {0x00: eco_answer(0, b""), 0x11: eco_answer(0x11, b"BMC-04S001"),
                         0xF5: eco_answer(0xF5, b"V02" + bytes(9)),
                         0x40: eco_answer(0x40, bytes(8) + (150000).to_bytes(4, "little") + bytes([4, 1, 1, 0])),
                         0x20: sample_eco_status(), 0x21: sample_eco_battery(outer.soc),
                         0x22: eco_answer(0x22, b"\xd1\x0c\xdb\x0c\xd4\x0c\xd0\x0c" + bytes(40))}[data[1]]
                    self.cbs[13](f[:20])
                    self.cbs[13](f[20:])
                    return
                cmd = data[2]
                f = {3: sample_basic(outer.soc), 4: jbd_answer(4, b"\x0d\x05\x0d\x07\x0d\x06\x0d\x04"),
                     5: jbd_answer(5, b"ECO-150AH")}[cmd]
                self.cbs[17](f[:20])
                self.cbs[17](f[20:])

        yield Link()


def selftest():
    import os
    import tempfile
    ok = True

    def check(what, cond):
        nonlocal ok
        print(("ok   " if cond else "FAIL ") + what)
        ok = ok and cond

    check("JBD read request for 0x03 is DD A5 03 00 FF FD 77", READS[3].hex() == "dda50300fffd77")
    check("JBD read request for 0x04 is DD A5 04 00 FF FC 77", READS[4].hex() == "dda50400fffc77")
    b = jbd_basic(sample_basic())
    check("basic answer decodes", (b["soc_pct"], b["voltage_v"], b["current_a"], b["full_ah"], b["temps_c"],
                                   b["made"]) == (80, 13.32, -1.5, 150.0, [21.5, 20.0], "2025-06-01"))
    fr = JbdFramer()
    raw = sample_basic()
    check("framer joins pieces and skips noise", fr.feed(b"\x01\x02" + raw[:9]) == [] and fr.feed(raw[9:]) == [raw])
    bad = bytearray(raw)
    bad[10] ^= 1
    check("framer drops a bad checksum", JbdFramer().feed(bytes(bad)) == [])
    check("Eco-Worthy read request for 0x21 is AA 21 00 21 00", ECO_READS[0x21].hex() == "aa21002100")
    e = eco_battery(sample_eco_battery())
    check("Eco-Worthy battery answer decodes", (e["soc_pct"], e["voltage_v"], e["current_a"], e["full_ah"],
                                                 e["temps_c"], e["ambient_c"]) == (42, 13.13, -1.15, 150.0,
                                                                                   [21, 20, 20, 20], -3))
    ef = EcoFramer()
    raw = sample_eco_battery()
    check("Eco-Worthy framer joins pieces", ef.feed(b"\x00" + raw[:7]) == [] and ef.feed(raw[7:]) == [raw])
    check("every battery has its address hash", set(ADDR_SHA256) == set(NAMES) and
          all(len(h) == 64 for h in ADDR_SHA256.values()))
    tmp = tempfile.mkdtemp()
    out = os.path.join(tmp, "bms.json")
    for what, si, rc, want in (
        ("a JBD battery passes with its charge", StandIn(soc=37), 0, 37),
        ("a battery with no JBD service passes with its table", StandIn(silent=True), 0, None),
        ("an Eco-Worthy BMC battery passes with its charge", StandIn(eco=True, soc=42), 0, 42),
        ("a battery that never advertises fails", StandIn(never=True), 1, None),
    ):
        o = options(["read", out, "--name", NAMES[0], "--listen", "0", "--reads", "2", "--every", "1"])
        r = main_read(o, si)
        res = json.load(open(out))
        check(what, r == rc and res["soc"] == want and si.forgot >= 1)
        check(what + ": only read requests written", all(w in WRITES for w in si.writes))
    print("selftest " + ("passed" if ok else "FAILED"))
    return 0 if ok else 1


def main(argv=None):
    o = options(argv)
    if o.cmd == "selftest":
        return selftest()
    return main_read(o)


if __name__ == "__main__":
    sys.exit(main())
