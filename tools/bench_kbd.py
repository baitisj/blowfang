#!/usr/bin/env python3
"""bench_kbd.py: hamlet's Bluetooth adapter as a stand-in BLE keyboard for one of our radios' keyboard
host (the UV-5R Mini's radios/uv5rmini/mod/bt/bt_kbd.c), for the bench runner's ble.kbd step: the
keyboard test with no hands.

  bench_kbd.py standin OUT.json --log FILE [--text "AG7EW 73" | --keys "hi{ENTER}{WAIT5}{UP}"] [--seconds S]
                                [--start-pattern REGEX] [--start-wait S] [--adapter hci0]

It waits until the radio's module scans (--start-pattern in --log, the module's lines as the runner
writes them: "kbd st=1 "), then makes BlueZ a keyboard over D-Bus: a GATT application with the HID
service (Protocol Mode, Report Map, HID Information, Control Point, Boot Keyboard Input and Output),
an advertisement (connectable, discoverable, the HID service, the keyboard look 0x03C1) and a
pairing agent that can type only (KeyboardOnly). The radio connects and asks to pair; BlueZ asks
the agent for the passkey, and the agent reads it from the radio's own line ("kbd st=4 why=00
passkey 123456"), as a person reads it off the screen. Once the radio has notifications on, it types
--text (each character pressed and released, Shift where needed), then Caps Lock twice, and waits
for the radio's account ("kbd typed ...", said when its link has ended or the module ends).

--keys takes the place of --text for an application module that wants keys a line has no character
for: printable characters as in --text, and {NAME} for ENTER ESC BS TAB DEL HOME END PGUP PGDN UP DOWN
LEFT RIGHT, {WAITn} for a pause of n seconds (1-60) between keys, {{ for a "{" itself. The radio's
"kbd typed" line keeps printable characters only, so the check is on the printable part of --keys.

It passes (exit 0) when the passkey was read and given, the text was typed, and the radio's "kbd
typed" line ends with it. OUT.json has the steps with their times, the radio's light writes (Caps
Lock), and "pass" with "why".

Only our own radios: the agent answers only a device whose address is in OURS, and refuses any
other pairing. No address but those is written anywhere (bench_ble.mask). At the end, whatever
happened, the advertisement, the application and the agent are taken away and BlueZ forgets the
radio.

It needs dbus-fast (bleak brings it: hamlet's venv ~/blowfang-work/venvs/ble, which the runner
uses for this step) and BlueZ 5.50 or later. `selftest` checks the parts that need no Bluetooth.
SPDX-License-Identifier: MIT"""
import argparse
import asyncio
import contextlib
import json
import os
import re
import signal
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from bench_ble import OURS, mask, utc, wait_for  # noqa: E402

HID = "00001812-0000-1000-8000-00805f9b34fb"
PROTOCOL_MODE = "00002a4e-0000-1000-8000-00805f9b34fb"
REPORT_MAP = "00002a4b-0000-1000-8000-00805f9b34fb"
HID_INFO = "00002a4a-0000-1000-8000-00805f9b34fb"
CONTROL_POINT = "00002a4c-0000-1000-8000-00805f9b34fb"
BOOT_IN = "00002a22-0000-1000-8000-00805f9b34fb"
BOOT_OUT = "00002a32-0000-1000-8000-00805f9b34fb"
APPEARANCE_KEYBOARD = 0x03C1
NAME = "BLOWFANG KBD"
ROOT = "/org/blowfang/kbd"
TEXT_MAX, SECONDS_MAX = 32, 900.0
KEY_MS = 0.06                                     # a key held, and the gap behind it
RE_PASSKEY = re.compile(r"kbd st=4 why=[0-9A-Fa-f]{2} passkey (\d{6})")
RE_TYPED = re.compile(r"kbd typed (.*?)\s*$", re.M)

# the boot keyboard's report descriptor (HID 1.11 appendix B.1): modifiers, a reserved byte, five
# lights out, six keys
REPORT_MAP_BYTES = bytes.fromhex(
    "05010906a101050719e029e71500250175019508810295017508810195057501"
    "05081901290591029501750391019506750815002565050719002965810" "0c0")
HID_INFO_BYTES = bytes([0x11, 0x01, 0x00, 0x02])  # HID 1.11, no country, normally connectable

_SHIFTED = '!@#$%^&*()'
_PLAIN_SYM = {" ": 0x2C, "-": 0x2D, "=": 0x2E, "[": 0x2F, "]": 0x30, "\\": 0x31, ";": 0x33, "'": 0x34, "`": 0x35,
              ",": 0x36, ".": 0x37, "/": 0x38, "\n": 0x28}
_SHIFT_SYM = {"_": 0x2D, "+": 0x2E, "{": 0x2F, "}": 0x30, "|": 0x31, ":": 0x33, '"': 0x34, "~": 0x35, "<": 0x36,
              ">": 0x37, "?": 0x38}


def key_of(ch):
    """(modifiers, usage) of one character on a US layout, None when it has no key"""
    if "a" <= ch <= "z":
        return 0, 0x04 + ord(ch) - ord("a")
    if "A" <= ch <= "Z":
        return 0x02, 0x04 + ord(ch) - ord("A")
    if "1" <= ch <= "9":
        return 0, 0x1E + ord(ch) - ord("1")
    if ch == "0":
        return 0, 0x27
    if ch in _SHIFTED:
        return 0x02, 0x1E + _SHIFTED.index(ch)
    if ch in _PLAIN_SYM:
        return 0, _PLAIN_SYM[ch]
    if ch in _SHIFT_SYM:
        return 0x02, _SHIFT_SYM[ch]
    return None


NAMED_KEYS = {
    "ENTER": 0x28,
    "ESC": 0x29,
    "BS": 0x2A,
    "TAB": 0x2B,
    "HOME": 0x4A,
    "PGUP": 0x4B,
    "DEL": 0x4C,
    "END": 0x4D,
    "PGDN": 0x4E,
    "RIGHT": 0x4F,
    "LEFT": 0x50,
    "DOWN": 0x51,
    "UP": 0x52,
}
WAIT_MAX, KEYS_MAX = 60, 96


def parse_keys(spec):
    """--keys to a list of items: (mods, usage) for a key, a float for a pause in seconds; None when
    the spec has a character or a {NAME} no key types"""
    out = []
    i = 0
    while i < len(spec):
        if spec.startswith("{{", i):
            out.append(key_of("{"))
            i += 2
            continue
        m = re.match(r"\{([A-Z]+)(\d*)\}", spec[i:])
        if m:
            name, n = m.group(1), m.group(2)
            if name == "WAIT" and n and 1 <= int(n) <= WAIT_MAX:
                out.append(float(n))
            elif name in NAMED_KEYS and not n:
                out.append((0, NAMED_KEYS[name]))
            else:
                return None
            i += m.end()
            continue
        k = key_of(spec[i])
        if k is None or spec[i] == "\n":
            return None
        out.append(k)
        i += 1
    return out


def printable_of(spec):
    """what the radio's "kbd typed" line should end with after --keys"""
    return re.sub(r"\{[A-Z]+\d*\}", "", spec.replace("{{", "\0")).replace("\0", "{")


def reports(text, caps_twice=True):
    """the 8-byte boot reports that type text: each key down then all up; Caps Lock twice at the end
    (the radio lights it on the keyboard and then puts it out)"""
    return items_reports([key_of(ch) for ch in text], caps_twice)


def items_reports(items, caps_twice=True):
    """parse_keys' items to reports (bytes) and pauses (floats), Caps Lock twice at the end"""
    out = []
    for it in items:
        if isinstance(it, float):
            out.append(it)
            continue
        mods, usage = it
        out.append(bytes([mods, 0, usage, 0, 0, 0, 0, 0]))
        out.append(bytes(8))
    if caps_twice:
        for _ in range(2):
            out.append(bytes([0, 0, 0x39, 0, 0, 0, 0, 0]))
            out.append(bytes(8))
    return out


def addr_of_path(path):
    """a BlueZ device object path (/org/bluez/hci0/dev_C2_46_...) to its address"""
    m = re.search(r"dev_([0-9A-Fa-f]{2}(?:_[0-9A-Fa-f]{2}){5})$", str(path))
    return m.group(1).replace("_", ":").upper() if m else None


def passkey_in(text):
    m = None
    for m in RE_PASSKEY.finditer(text):
        pass
    return int(m.group(1)) if m else None


def typed_in(text):
    m = None
    for m in RE_TYPED.finditer(text):
        pass
    return m.group(1) if m else None


def read_text(path):
    try:
        with open(path, errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def verdict(res, text):
    """pass and why, from what the session wrote down"""
    if not res["passkey"]:
        return False, "the radio never asked for a passkey (no pairing reached the agent)"
    if not res["typed_at"]:
        return False, "paired, but the radio never turned notifications on: nothing typed"
    got = res["radio_typed"]
    if got is None:
        return False, "typed, but the radio said no \"kbd typed\" line"
    if not got.endswith(text):
        return False, f"the radio took '{got}', not '{text}'"
    return True, f"paired by passkey, '{text}' typed and read back by the radio" + (
        f", {len(res['lights'])} light writes" if res["lights"] else "")


class Session:
    """what the stand-in does, its steps written down; the Bluetooth side (BlueZ) calls in here"""

    def __init__(self, o, log, now=time.monotonic):
        self.o, self.log, self.now, self.t0 = o, log, now, now()
        self.res = {"radio": None, "passkey": False, "typed_at": None, "lights": [], "steps": [], "radio_typed": None,
                    "errors": [], "pass": False, "why": ""}

    def step(self, what):
        self.res["steps"].append({"t": round(self.now() - self.t0, 2), "what": mask(what)})
        self.log(what)

    def ours(self, path):
        a = addr_of_path(path)
        if a not in OURS:
            self.step("a pairing from a device that is not ours: refused")
            return False
        self.res["radio"] = a
        return True

    async def passkey(self, path, sleep=asyncio.sleep):
        """the radio's passkey off its own line, waited for up to 20 s (it says it as it asks)"""
        if not self.ours(path):
            return None
        for _ in range(100):
            pk = passkey_in(read_text(self.o.log))
            if pk is not None:
                self.res["passkey"] = True
                self.step("passkey read off the radio's line and given")
                return pk
            await sleep(0.2)
        self.step("no passkey line from the radio in 20 s")
        return None

    def light(self, value):
        self.res["lights"].append({"t": round(self.now() - self.t0, 2), "value": bytes(value).hex()})


def options(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("standin")
    s.add_argument("out")
    s.add_argument("--log", required=True, help="the radio module's lines as the runner writes them")
    s.add_argument("--text", default="AG7EW 73")
    s.add_argument("--keys", help="keys with {ENTER} {UP} {DOWN} ... {WAITn}; takes the place of --text")
    s.add_argument("--seconds", type=float, default=240.0, help="the whole session at most, from the advertising")
    s.add_argument("--start-pattern", default=r"kbd st=1 ")
    s.add_argument("--start-wait", type=float, default=600.0)
    s.add_argument("--adapter", default="hci0")
    sub.add_parser("selftest")
    o = ap.parse_args(argv)
    if o.cmd == "standin":
        if o.keys is not None:
            items = parse_keys(o.keys)
            if not items or len(items) > KEYS_MAX or not 0 < len(printable_of(o.keys)) <= TEXT_MAX:
                ap.error(f"--keys: up to {KEYS_MAX} keys, 1 to {TEXT_MAX} of them printable, names " +
                         " ".join("{" + k + "}" for k in NAMED_KEYS) + " {WAITn}")
            o.items, o.text = items, printable_of(o.keys)
            return o
        o.items = [key_of(c) for c in o.text] if o.text and all(key_of(c) for c in o.text) else None
        if not o.text or len(o.text) > TEXT_MAX or any(key_of(c) is None or c == "\n" for c in o.text):
            ap.error(f"--text: up to {TEXT_MAX} printable characters a US keyboard types")
        if not 0 < o.seconds <= SECONDS_MAX:
            ap.error(f"--seconds up to {SECONDS_MAX:g}")
        if not re.fullmatch(r"hci\d", o.adapter):
            ap.error("--adapter hciN")
        try:
            re.compile(o.start_pattern)
        except re.error:
            ap.error("--start-pattern is not a regex")
    return o


def log(msg):
    print(utc(), mask(msg), flush=True)


def forget(addr):
    with contextlib.suppress(OSError, subprocess.SubprocessError):
        r = subprocess.run(["bluetoothctl", "--timeout", "5", "devices"], capture_output=True, text=True, timeout=15)
        if addr in r.stdout.upper():
            subprocess.run(["bluetoothctl", "--timeout", "5", "remove", addr], capture_output=True, text=True,
                           timeout=15)


async def bluez(o, sess):
    """the keyboard on BlueZ (dbus-fast): agent, GATT application, advertisement; types once the
    radio listens; returns when the radio has said what it took, or at --seconds"""
    from dbus_fast import BusType, Variant
    from dbus_fast.aio import MessageBus
    from dbus_fast.errors import DBusError
    from dbus_fast.service import PropertyAccess, ServiceInterface, dbus_property, method

    loop = asyncio.get_running_loop()
    listening = asyncio.Event()
    adapter_path = f"/org/bluez/{o.adapter}"
    svc_path = ROOT + "/service0"

    class Agent(ServiceInterface):
        def __init__(self):
            super().__init__("org.bluez.Agent1")

        @method()
        def Release(self):
            pass

        @method()
        async def RequestPasskey(self, device: "o") -> "u":       # noqa: F821
            pk = await sess.passkey(device)
            if pk is None:
                raise DBusError("org.bluez.Error.Rejected", "no passkey")
            return pk

        @method()
        def RequestPinCode(self, device: "o") -> "s":             # noqa: F821
            raise DBusError("org.bluez.Error.Rejected", "LE only")

        @method()
        def DisplayPasskey(self, device: "o", passkey: "u", entered: "q"):  # noqa: F821
            pass

        @method()
        def DisplayPinCode(self, device: "o", pincode: "s"):      # noqa: F821
            raise DBusError("org.bluez.Error.Rejected", "LE only")

        @method()
        def RequestConfirmation(self, device: "o", passkey: "u"):  # noqa: F821
            if not sess.ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def RequestAuthorization(self, device: "o"):              # noqa: F821
            if not sess.ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def AuthorizeService(self, device: "o", uuid: "s"):       # noqa: F821
            if not sess.ours(device):
                raise DBusError("org.bluez.Error.Rejected", "not ours")

        @method()
        def Cancel(self):
            sess.step("BlueZ cancelled the pairing")

    class Advert(ServiceInterface):
        def __init__(self):
            super().__init__("org.bluez.LEAdvertisement1")

        @method()
        def Release(self):
            pass

        @dbus_property(access=PropertyAccess.READ)
        def Type(self) -> "s":                                    # noqa: F821
            return "peripheral"

        @dbus_property(access=PropertyAccess.READ)
        def ServiceUUIDs(self) -> "as":                           # noqa: F821
            return [HID]

        @dbus_property(access=PropertyAccess.READ)
        def Appearance(self) -> "q":                              # noqa: F821
            return APPEARANCE_KEYBOARD

        @dbus_property(access=PropertyAccess.READ)
        def LocalName(self) -> "s":                               # noqa: F821
            return NAME

        @dbus_property(access=PropertyAccess.READ)
        def Discoverable(self) -> "b":                            # noqa: F821
            return True

    class Service(ServiceInterface):
        def __init__(self):
            super().__init__("org.bluez.GattService1")

        @dbus_property(access=PropertyAccess.READ)
        def UUID(self) -> "s":                                    # noqa: F821
            return HID

        @dbus_property(access=PropertyAccess.READ)
        def Primary(self) -> "b":                                 # noqa: F821
            return True

    class Chr(ServiceInterface):
        def __init__(self, uuid, flags, value=b"", on_write=None, notify=False):
            super().__init__("org.bluez.GattCharacteristic1")
            self.uuid, self.flags, self.value, self.on_write, self.can_notify = uuid, flags, bytes(value), on_write, notify
            self.notifying = False

        @dbus_property(access=PropertyAccess.READ)
        def UUID(self) -> "s":                                    # noqa: F821
            return self.uuid

        @dbus_property(access=PropertyAccess.READ)
        def Service(self) -> "o":                                 # noqa: F821
            return svc_path

        @dbus_property(access=PropertyAccess.READ)
        def Flags(self) -> "as":                                  # noqa: F821
            return self.flags

        @dbus_property(access=PropertyAccess.READ)
        def Value(self) -> "ay":                                  # noqa: F821
            return self.value

        @method()
        def ReadValue(self, options: "a{sv}") -> "ay":           # noqa: F821
            off = options.get("offset").value if "offset" in options else 0
            return self.value[off:]

        @method()
        def WriteValue(self, value: "ay", options: "a{sv}"):     # noqa: F821
            self.value = bytes(value)
            if self.on_write:
                self.on_write(self.value)

        @method()
        def StartNotify(self):
            if self.can_notify and not self.notifying:
                self.notifying = True
                sess.step("the radio turned notifications on")
                listening.set()

        @method()
        def StopNotify(self):
            self.notifying = False

        def send(self, value):
            self.value = bytes(value)
            self.emit_properties_changed({"Value": self.value})

    chars = [
        Chr(PROTOCOL_MODE, ["read", "write-without-response"], b"\x01",
            on_write=lambda v: sess.step(f"protocol mode set to {v.hex()}")),
        Chr(REPORT_MAP, ["read"], REPORT_MAP_BYTES),
        Chr(HID_INFO, ["read"], HID_INFO_BYTES),
        Chr(CONTROL_POINT, ["write-without-response"]),
        Chr(BOOT_IN, ["read", "notify"], bytes(8), notify=True),
        Chr(BOOT_OUT, ["read", "write", "write-without-response"], b"\x00", on_write=sess.light),
    ]
    boot_in = chars[4]

    class Objects(ServiceInterface):
        def __init__(self):
            super().__init__("org.freedesktop.DBus.ObjectManager")

        @method()
        def GetManagedObjects(self) -> "a{oa{sa{sv}}}":          # noqa: F821
            objs = {svc_path: {"org.bluez.GattService1": {"UUID": Variant("s", HID), "Primary": Variant("b", True)}}}
            for i, c in enumerate(chars):
                objs[f"{svc_path}/char{i}"] = {"org.bluez.GattCharacteristic1": {
                    "UUID": Variant("s", c.uuid), "Service": Variant("o", svc_path), "Flags": Variant("as", c.flags)}}
            return objs

    bus = await MessageBus(bus_type=BusType.SYSTEM).connect()
    agent, advert, objects = Agent(), Advert(), Objects()
    bus.export(ROOT + "/agent", agent)
    bus.export(ROOT + "/adv", advert)
    bus.export(ROOT, objects)
    bus.export(svc_path, Service())
    for i, c in enumerate(chars):
        bus.export(f"{svc_path}/char{i}", c)

    async def iface(path, name):
        obj = bus.get_proxy_object("org.bluez", path, await bus.introspect("org.bluez", path))
        return obj.get_interface(name)

    agents = await iface("/org/bluez", "org.bluez.AgentManager1")
    adapter = await iface(adapter_path, "org.bluez.Adapter1")
    gatt = await iface(adapter_path, "org.bluez.GattManager1")
    adv = await iface(adapter_path, "org.bluez.LEAdvertisingManager1")
    done = []
    try:
        await adapter.set_powered(True)
        await adapter.set_pairable(True)
        await agents.call_register_agent(ROOT + "/agent", "KeyboardOnly")
        done.append(lambda: agents.call_unregister_agent(ROOT + "/agent"))
        await agents.call_request_default_agent(ROOT + "/agent")
        await gatt.call_register_application(ROOT, {})
        done.append(lambda: gatt.call_unregister_application(ROOT))
        await adv.call_register_advertisement(ROOT + "/adv", {})
        done.append(lambda: adv.call_unregister_advertisement(ROOT + "/adv"))
        sess.step("advertising as a keyboard (HID service, look 0x03C1, discoverable)")
        end = loop.time() + o.seconds
        try:
            await asyncio.wait_for(listening.wait(), timeout=max(1.0, end - loop.time()))
        except asyncio.TimeoutError:
            sess.step("the radio never listened in time")
            return
        await asyncio.sleep(1.0)
        for r in items_reports(o.items):
            if isinstance(r, float):
                await asyncio.sleep(r)
                continue
            if not boot_in.notifying:
                sess.step("notifications off before the text was typed")
                return
            boot_in.send(r)
            await asyncio.sleep(KEY_MS)
        sess.res["typed_at"] = round(sess.now() - sess.t0, 2)
        sess.step(f"typed '{o.keys if o.keys is not None else o.text}' and Caps Lock twice")
        while loop.time() < end:
            got = typed_in(read_text(o.log))
            if got is not None and got.endswith(o.text):
                break
            await asyncio.sleep(1.0)
    finally:
        for undo in reversed(done):
            with contextlib.suppress(Exception):
                await undo()
        bus.disconnect()


def main_standin(o, run=None):
    if not wait_for(o.log, o.start_pattern, o.start_wait):
        res = {"radio": None, "passkey": False, "typed_at": None, "lights": [], "steps": [], "radio_typed": None,
               "errors": [], "pass": False, "why": f"no /{o.start_pattern}/ from the radio in {o.start_wait:g} s"}
        json.dump(res, open(o.out, "w"), indent=1)
        log(f"FAIL: {res['why']}")
        return 1

    async def go():
        sess = Session(o, log)
        task = asyncio.ensure_future((run or bluez)(o, sess))
        loop = asyncio.get_running_loop()
        for s in (signal.SIGTERM, signal.SIGINT):
            with contextlib.suppress(NotImplementedError, RuntimeError):
                loop.add_signal_handler(s, task.cancel)
        try:
            await task
        except asyncio.CancelledError:
            sess.res["errors"].append("stopped")
        except Exception as e:                      # noqa: BLE001 (BlueZ's errors, written down)
            sess.res["errors"].append(mask(f"{type(e).__name__}: {e}"))
        return sess.res

    if run is None:
        for a in OURS:                              # (an old record of the radio makes BlueZ refuse it)
            forget(a)
    res = asyncio.run(go())
    for a in OURS:
        forget(a)
    res["radio_typed"] = typed_in(read_text(o.log))
    res["pass"], res["why"] = verdict(res, o.text)
    if res["errors"] and not res["pass"]:
        res["why"] += "; " + res["errors"][-1]
    json.dump(res, open(o.out, "w"), indent=1)
    log(("PASS: " if res["pass"] else "FAIL: ") + res["why"])
    return 0 if res["pass"] else 1


def selftest():
    import tempfile
    fails = []

    def check(ok, what):
        print("ok  " if ok else "FAIL", what)
        if not ok:
            fails.append(what)

    check(key_of("a") == (0, 0x04) and key_of("Z") == (2, 0x1D) and key_of("7") == (0, 0x24) and
          key_of("0") == (0, 0x27) and key_of(" ") == (0, 0x2C) and key_of("!") == (2, 0x1E) and key_of("é") is None,
          "keys of characters (US layout)")
    r = reports("Ab", caps_twice=False)
    check(r == [bytes([2, 0, 4, 0, 0, 0, 0, 0]), bytes(8), bytes([0, 0, 5, 0, 0, 0, 0, 0]), bytes(8)],
          "reports: down then all up, Shift on capitals")
    check(len(reports("AG7EW 73")) == 2 * 8 + 4, "AG7EW 73: 16 reports and Caps Lock twice")
    check(len(REPORT_MAP_BYTES) == 63 and REPORT_MAP_BYTES[:4] == bytes.fromhex("05010906") and
          REPORT_MAP_BYTES[-1] == 0xC0, "report map: the boot keyboard's 63 bytes")
    check(addr_of_path("/org/bluez/hci0/dev_C2_46_4D_49_4E_01") == "C2:46:4D:49:4E:01" and
          addr_of_path("/org/bluez/hci0") is None, "device paths to addresses")
    lines = "kbd st=1 why=00\nkbd st=4 why=00 passkey 012345\nkbd st=5 why=00\n"
    check(passkey_in(lines) == 12345 and passkey_in("kbd st=3 why=00") is None, "passkey off the radio's line")
    check(typed_in("x\nkbd typed AG7EW 73\n") == "AG7EW 73" and typed_in("nothing") is None, "the radio's typed line")
    res = {"passkey": True, "typed_at": 3.0, "lights": [1, 2], "radio_typed": "xAG7EW 73"}
    check(verdict(res, "AG7EW 73")[0], "verdict: pass")
    check(not verdict(dict(res, radio_typed="AG7EW 7"), "AG7EW 73")[0] and
          not verdict(dict(res, passkey=False), "AG7EW 73")[0], "verdict: fails")

    with tempfile.TemporaryDirectory() as d:
        logf = os.path.join(d, "mini-system.out")
        out = os.path.join(d, "kbd.json")
        open(logf, "w").write("kbd st=1 why=00\n")
        o = options(["standin", out, "--log", logf, "--start-wait", "1", "--seconds", "5"])

        async def fake(o, sess):                   # the radio's side, played: pairs, listens, reads back
            check(await sess.passkey("/org/bluez/hci0/dev_11_22_33_44_55_66") is None, "a device not ours: refused")
            with open(o.log, "a") as f:
                f.write("kbd st=4 why=00 passkey 654321\n")
            check(await sess.passkey("/org/bluez/hci0/dev_C2_46_4D_49_4E_01") == 654321, "our radio: its passkey")
            sess.light(b"\x02")
            sess.res["typed_at"] = 1.0
            with open(o.log, "a") as f:
                f.write("kbd typed AG7EW 73\n")

        check(main_standin(o, run=fake) == 0, "a session against a played radio passes")
        res = json.load(open(out))
        check(res["pass"] and res["radio"] == OURS[0] and res["lights"] and
              not any("11:22" in s["what"] for s in res["steps"]), "its result, and no foreign address in it")
        o2 = options(["standin", out, "--log", os.path.join(d, "none.out"), "--start-wait", "0.2"])
        check(main_standin(o2) == 1 and "no /kbd st=1 /" in json.load(open(out))["why"], "no radio: fails at once")
    it = parse_keys("hi{ENTER}{WAIT5}{UP}{{x")
    check(it == [(0, 0x0B), (0, 0x0C), (0, 0x28), 5.0, (0, 0x52), (2, 0x2F), (0, 0x1B)], "keys: names, a pause, {{")
    check(printable_of("hi{ENTER}{WAIT5}{UP}{{x") == "hi{x" and printable_of("{DOWN}") == "", "keys: printable part")
    rr = items_reports(it, caps_twice=False)
    check(len(rr) == 13 and rr[6] == 5.0 and rr[7] == bytes([0, 0, 0x52, 0, 0, 0, 0, 0]), "keys: reports and the pause")
    ok_k = options(["standin", "o.json", "--log", "l", "--keys", "73{ENTER}{DOWN}"])
    check(ok_k.text == "73" and len(ok_k.items) == 4, "--keys takes the place of --text")
    for bad in (["--keys", "{NOPE}"], ["--keys", "{WAIT0}"], ["--keys", "{WAIT61}"], ["--keys", "{UP2}"],
                ["--keys", "x" * 33], ["--keys", ""], ["--keys", "{DOWN}"], ["--text", "é"], ["--text", "x" * 40], ["--seconds", "2000"], ["--adapter", "eth0"]):
        with contextlib.redirect_stderr(open(os.devnull, "w")):
            try:
                options(["standin", "o.json", "--log", "l"] + bad)
                ok = False
            except SystemExit:
                ok = True
        check(ok, f"refused: {' '.join(bad)}")
    print("PASS" if not fails else f"FAILED {len(fails)}")
    return 0 if not fails else 1


def main(argv=None):
    o = options(argv)
    if o.cmd == "selftest":
        return selftest()
    try:
        import dbus_fast  # noqa: F401
    except ImportError:
        print("bench_kbd.py needs dbus-fast (pip install dbus-fast; bleak brings it): the runner's ble venv",
              file=sys.stderr)
        return 2
    return main_standin(o)


if __name__ == "__main__":
    sys.exit(main())
