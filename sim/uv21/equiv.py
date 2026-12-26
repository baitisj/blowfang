"""Rust vs C equivalence for the UV-21 Pro base (the plan "Blowfang: from Rust to C, radio by
radio", step 1): two images run the same script on the emulated board of board.py, and what each
does to the outside is recorded and compared. Since stage E the Rust port (radios/uv21/fw) is
gone and its side is its record: the runs it made before it left (tests/data/uv21/rust/).

    python3 -m sim.uv21.equiv                    # the C base against the Rust port's record
    python3 -m sim.uv21.equiv --self             # the C base against itself (the self-check)
    python3 -m sim.uv21.equiv --script power     # the power switch turned off while surfing
    python3 -m sim.uv21.equiv --bitbus           # ... with the C base's RF bus bit by bit (slow)

What is recorded, per segment of the script (a segment ends at each "check" step):

- rf:     every BK4829 transaction in order: ("w", reg, value) and ("r", reg)
- panel:  every ST7735S command with its arguments in order, a RAMWR as (0x2C, bytes, CRC-32 of
          its pixel bytes); and the whole panel as drawn at the check
- uart:   the lines the image says on the cable (build ids and stack counts masked)
- nor:    every SPI flash command with its address
- pins:   each change to the mode, pull or level of a pin that is not a bus line or a key column,
          as (port, bit, mode, pull, level); compared pin by pin (each pin's own history in
          order), so two images may set their pins up in a different order but not differently
- periph: at the check, the clock, flash wait, serial, SPI, timer, NVIC and vector table setup

At each check the setup registers too (periph): clock, flash wait, USART1, SPI1/2, TMR14, ADC,
NVIC, VTOR, and every GPIO port's mode, output type, pull and alternate function registers.

And over the whole run, the gates that must hold whatever else differs: the RF chip never gets a
transmit state, a PA setting or a TX switch (rx_only), and every write is 24 bits; the SPI flash
gets only read-only commands (an allowlist); the internal flash controller is never unlocked;
bytes on the cable arrive only when the image can take them (USART1 receiving with its interrupt
on, enabled in the NVIC, interrupts unmasked, the vector table's USART1 slot pointing at the
handler); and the bootloader's command 42 frame resets the image (half a frame or a broken one
does not, even 50 ms later).

Time. The board's clock moves with the image's SysTick waits and its RF bus time (board.py's fast
bus: a register read 52 us, a byte shifted out 16 us, delay_us its argument). Here a look at
TMR14 costs nothing (board.py charges 10 us), so two images that make the same waits and the same
bus traffic in the same order see the same virtual time, whatever their instruction counts or how
often they look at the clock; keys, cable lines and checks happen at set virtual times, each
just after the first RF transaction that ends at or past it (a point in the sequence both images
share, where a wait or a look at the clock is not). (The Rust port never spins on TMR14: measured, at most a few looks
in a row with no wait between. An image that does spin gets 1 us a look after 1,000 looks in a
row, and the run reports how many such looks it made, since they move its clock.) A run with
--bitbus takes B's RF bus bit by bit through the GPIO model instead of the fast bus, so the
fast bus is shown to hide nothing.

Nothing here is a radio measurement: the band is board.py's model, the flash is blank.
SPDX-License-Identifier: MIT"""
from __future__ import annotations

import argparse
import gzip
import json
import os
import re
import struct
import subprocess
import sys
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

from sim.uv21 import board as bd  # noqa: E402
from unicorn.arm_const import UC_ARM_REG_PRIMASK  # noqa: E402

bu, tp = bd.bu, bd.tp
UV21 = bd.UV21
SCLK = bd.SCLK
TMR14_CVAL = bd.TMR14_CVAL
A, B, C, F = bu.A, bu.B, bu.C, bu.F
KDH_42 = tp.KDH_42
PTT = (A, 10)
NVIC_ISER0, NVIC_ICER0 = 0xE000E100, 0xE000E180
IRQ_USART1 = 27                                 # the AT32F421's USART1 interrupt
USART_RX_ON = 1 << 13 | 1 << 5 | 1 << 2         # CTRL1: UEN, RDBFIEN, REN
SENSE = bu.SENSE

# pins whose every edge is bus traffic (recorded as rf / nor / panel instead) or key scanning
BUS = set(bu.WATCH) | set(bu.KEY_COLS)
PIN_MASK = {p: sum(1 << b for b in range(16) if (p, b) not in BUS) for p in (A, B, C, F)}
MODE_MASK = {p: sum(3 << (2 * b) for b in range(16) if (p, b) not in BUS) for p in (A, B, C, F)}

# setup registers read at each check: (name, address)
PERIPH = (
    ("CRM_CTRL", 0x40021000), ("CRM_CFG", 0x40021004), ("CRM_AHBEN", 0x40021014),
    ("CRM_APB2EN", 0x40021018), ("CRM_APB1EN", 0x4002101C), ("CRM_MISC1", 0x40021030),
    ("FLASH_PSR", 0x40022000),
    ("USART1_BAUDR", 0x40013808), ("USART1_CTRL1", 0x4001380C), ("USART1_CTRL2", 0x40013810),
    ("USART1_CTRL3", 0x40013814),
    ("SPI1_CTRL1", 0x40013000), ("SPI1_CTRL2", 0x40013004),
    ("SPI2_CTRL1", 0x40003800), ("SPI2_CTRL2", 0x40003804),
    ("TMR14_CTRL1", 0x40002000), ("TMR14_DIV", 0x40002028), ("TMR14_PR", 0x4000202C),
    ("ADC_CTRL1", 0x40012404), ("ADC_CTRL2", 0x40012408), ("ADC_SPT1", 0x4001240C),
    ("ADC_SPT2", 0x40012410),
    ("NVIC_ISER0", 0xE000E100), ("SCB_VTOR", 0xE000ED08),
)
# the internal flash controller: FLASH_PSR (wait states) may be set, nothing else written
FLASH_CTRL = range(0x40022004, 0x40022400)
# SPI flash commands a read-only base may send (anything else, a write enable, a program, an
# erase, a status or security register write, fails the gate): read, fast read, status, JEDEC and
# manufacturer ID, wake, unique ID, SFDP, deep power down
NOR_READ_ONLY = {0x03, 0x0B, 0x05, 0x35, 0x15, 0x9F, 0x90, 0xAB, 0x4B, 0x5A, 0xB9}
REG_STATE, REG_GPIO, REG_PA, PA_OFF = 0x30, 0x33, 0x36, 0x0022

UART_MASKS = (
    (re.compile(r"uv21 port \w+ build="), "uv21 port * build="),   # (Rust said "port 21", C "port c1")
    (re.compile(r"build=\S+"), "build=*"),
    (re.compile(r"stk=[0-9a-f]+"), "stk=*"),
)

# The default script: boot, SURF, each kind of key, a typed frequency, the receive band switch,
# PTT held, a cable question, a CW wake and an alive line, then the bootloader's frames.
SCRIPT = (
    ("boot",),
    ("check", "boot"),
    ("wait", 2.0),
    ("check", "surf"),
    ("key", "UP", 0.15), ("wait", 0.5),
    ("key", "DOWN", 0.15), ("wait", 0.5),
    ("check", "up and down"),
    ("key", "SIDE1", 0.15), ("wait", 1.0),
    ("key", "BAND", 0.15), ("wait", 1.0),
    ("check", "side keys"),
    ("key", "6", 0.15), ("wait", 0.5),
    ("key", "6", 0.15), ("wait", 0.5),
    ("check", "front end"),
    ("key", "*", 0.15), ("wait", 0.5),
    ("key", "0", 0.15), ("wait", 0.5),
    ("key", "0", 0.15), ("wait", 0.5),
    ("check", "mode and hold"),
    ("key", "#", 1.3), ("wait", 0.3),
    ("key", "4", 0.15), ("wait", 0.1), ("key", "4", 0.15), ("wait", 0.1),
    ("key", "1", 0.15), ("wait", 0.1), ("key", "#", 0.15), ("wait", 1.0),
    ("check", "typed frequency"),
    ("ptt", 1.0), ("wait", 0.5),
    ("check", "ptt held"),
    ("line", "um ?"), ("wait", 0.5),
    ("check", "cable"),
    ("wait", 16.0),
    ("check", "wake and alive"),
    ("kdh", "partial"),
    ("kdh", "broken"),
    ("kdh", "42"),
    ("check", "kdh"),
)

# Stage C's part of it (SURF on the C base, no cable modules yet): the script without the cable
# question, which stage D answers

# The power switch turned off while SURF runs: the sense line (PA15) goes high, and the image lets
# go of the power latch (PA8) and stops. (On the radio the supply then goes; here it parks.)
POWER_OFF = (
    ("boot",),
    ("wait", 1.0),
    ("check", "surf"),
    ("sense", 1),
    ("wait", 2.0),
    ("check", "power off"),
)

# The sense line reading "off" from boot: not trusted, so nothing switches off
SENSE_OFF_AT_BOOT = (
    ("sense", 1),
    ("boot",),
    ("check", "boot"),
    ("wait", 1.5),
    ("check", "surf"),
)


class Recorder(bd.UV21Board):
    """board.py's board, recording what the image does to the outside"""

    SPIN = 1000                                 # looks at TMR14 in a row with no wait: a spin

    def __init__(self, image, syms, **kw):
        kw.setdefault("noise_db", 0.0)
        super().__init__(image, syms, **kw)
        self._look_at = -1                      # the clock at the last look at TMR14
        self._looks = 0                         # looks in a row with the clock standing
        self.spin_looks = 0                     # looks charged 1 us as a spin
        self.stop_at = None
        self.ev = None
        self._lcd = None                        # the panel command being received
        self._pin = {p: self._pin_state(p) for p in (A, B, C, F)}
        self._uart_at = 0
        self._nor_at = 0
        self.all_rf = []
        self.halted = None                      # the virtual time the image stopped for good
        self.nvic_on = 0                        # NVIC enables as written (ISER set, ICER clear)
        self.serial_bad = []                    # bytes sent while the image could not take them
        self.new_segment()

    # ---- recording ----
    def new_segment(self):
        self.ev = {"rf": [], "panel": [], "uart": [], "nor": [], "pins": []}

    def _pin_state(self, p):
        pins = self.pins
        return (pins.cfgr[p] & MODE_MASK[p], pins.pull[p] & MODE_MASK[p], pins.odt[p] & PIN_MASK[p])

    def _rf_done(self, t):
        if t["addr"] is None:
            return
        a = t["addr"] & 0x7F
        if t["addr"] & 0x80:
            e = ("r", a)
        elif len(t["out"]) == 24:
            e = ("w", a, int("".join(map(str, t["out"][8:24])), 2))
        else:
            e = ("odd", a, len(t["out"]))
        self.ev["rf"].append(e)
        self.all_rf.append(e)

    def rf(self, lv, rise, fall):
        t = self.rf_txn if bu.RF_SCN in rise else None
        super().rf(lv, rise, fall)
        if t is not None:
            self._rf_done(t)
            self._stop(self.mu)

    def _fast_read(self, uc, address, size, ud):
        e = ("r", uc.reg_read(bd.UC_ARM_REG_R0) & 0x7F)
        self.ev["rf"].append(e)
        self.all_rf.append(e)
        r = super()._fast_read(uc, address, size, ud)       # (PC is at the caller again)
        self._stop(uc)
        return r

    def _lcd_flush(self):
        c = self._lcd
        if c is None:
            return
        if c[0] == 0x2C:
            self.ev["panel"].append((0x2C, c[2], c[1] & 0xFFFFFFFF))
        else:
            self.ev["panel"].append((c[0], bytes(c[1])))
        self._lcd = None

    def lcd_byte(self, b, dc):
        if not dc:
            self._lcd_flush()
            self._lcd = [b, 0, 0] if b == 0x2C else [b, bytearray()]
        elif self._lcd is not None:
            if self._lcd[0] == 0x2C:
                self._lcd[1] = zlib.crc32(bytes([b]), self._lcd[1])
                self._lcd[2] += 1
            else:
                self._lcd[1].append(b)
        super().lcd_byte(b, dc)

    # ---- time: TMR14 looks are free (a spin aside); runs stop at stop_at ----
    # A run stops only just after an RF transaction ends: the sequence point two equivalent images
    # share, wherever their waits are inlined and however often they look at the clock. (The store
    # that raised chip select runs again on resume: the same level, so no edge.)
    def _stop(self, uc):
        if self.stop_at is not None and self.cycles >= self.stop_at:
            uc.emu_stop()

    def mmio(self, uc, access, addr, size, value, ud):
        if addr == TMR14_CVAL and access != tp.UC_MEM_WRITE:
            if self.cycles == self._look_at:
                self._looks += 1
                if self._looks > self.SPIN:
                    self.cycles += SCLK // 1_000_000
                    self.spin_looks += 1
            else:
                self._looks = 0
            self._look_at = self.cycles
            v = (self.cycles // (SCLK // 10_000)) & 0xFFFF
            uc.mem_write(addr, struct.pack("<I", v))
            return
        r = super().mmio(uc, access, addr, size, value, ud)
        if access == tp.UC_MEM_WRITE and bu.GPIO <= addr < bu.GPIO + 0x1800 \
                and (addr - bu.GPIO) % 0x400 in (0x00, 0x0C, 0x14, 0x18, 0x28):
            p = (addr - bu.GPIO) // 0x400
            if p in self._pin:
                s = self._pin_state(p)
                old = self._pin[p]
                if s != old:
                    self._pin[p] = s
                    for b in range(16):                 # each pin that moved: its new state
                        m, u, o = (s[0] >> 2 * b) & 3, (s[1] >> 2 * b) & 3, (s[2] >> b) & 1
                        if (m, u, o) != ((old[0] >> 2 * b) & 3, (old[1] >> 2 * b) & 3, (old[2] >> b) & 1):
                            self.ev["pins"].append((p, b, m, u, o))
        return r

    # ---- running ----
    def core(self, uc, access, addr, size, value, ud):
        if access == tp.UC_MEM_WRITE:
            if addr == NVIC_ISER0:
                self.nvic_on |= value
            elif addr == NVIC_ICER0:
                self.nvic_on &= ~value
        return super().core(uc, access, addr, size, value, ud)

    def serial_in(self, data):
        """bytes on the cable, each through the handler the vector table names for USART1, and
        only if the image would take them: USART1 on with receive and its interrupt enabled, the
        interrupt enabled in the NVIC, interrupts not masked (else a gate fails)"""
        u = self.mu
        vtor = struct.unpack("<I", u.mem_read(0xE000ED08, 4))[0]
        ctrl1 = struct.unpack("<I", u.mem_read(0x4001380C, 4))[0]
        why = []
        if ctrl1 & USART_RX_ON != USART_RX_ON:
            why.append("USART1 CTRL1=%04x" % ctrl1)
        if not self.nvic_on >> IRQ_USART1 & 1:
            why.append("USART1 not enabled in the NVIC")
        if u.reg_read(UC_ARM_REG_PRIMASK) & 1:
            why.append("interrupts masked")
        handler = None
        if 0x08001000 <= vtor < 0x08010000:
            handler = struct.unpack("<I", u.mem_read(vtor + 4 * (16 + IRQ_USART1), 4))[0]
        if handler is None or handler & ~1 != self.syms["USART1"] & ~1:
            why.append("vector %s is not USART1" % (hex(handler) if handler is not None else "?"))
        if why:
            self.serial_bad.append("serial at %.3f s: %s" % (self.seconds, ", ".join(why)))
        return super().serial_in(data)

    def gpio_snapshot(self):
        """every port's setup registers at a check (levels of the bus lines left out: they move)"""
        out = {}
        for p in (A, B, C, F):
            base = bu.GPIO + p * 0x400
            for name, off in (("CFGR", 0x00), ("OMODE", 0x04), ("PULL", 0x0C), ("MUXL", 0x20),
                              ("MUXH", 0x24)):
                out["GPIO%s_%s" % ("ABCDEF"[p], name)] = struct.unpack("<I", self.mu.mem_read(base + off, 4))[0]
            out["GPIO%s_ODT" % "ABCDEF"[p]] = self.pins.odt[p] & PIN_MASK[p]
        return out

    def run_to(self, seconds):
        """run until the virtual clock reaches seconds (just after the next RF transaction), or a
        reset"""
        self.stop_at = int(seconds * SCLK)
        guard = 0
        while self.cycles < self.stop_at and not self.reset_requested and not self.halted:
            before = (self.cycles, self.pc)
            self.run(limit=20_000_000)
            guard = guard + 1 if (self.cycles, self.pc) == before else 0
            if guard > 3:                       # parked for good (as after a power off)
                self.halted = self.seconds
        self.stop_at = None

    def run_until_text(self, text, limit_s):
        """run until the cable says text (or limit_s of virtual time)"""
        end = self.cycles + int(limit_s * SCLK)
        self.stop_at = end
        while self.cycles < end and not self.reset_requested:
            self.run(until=text, limit=20_000_000)
            if text.encode() in self.uart[self._uart_at:]:
                break
        self.stop_at = None

    def checkpoint(self):
        """close this segment: the streams, the panel as drawn and the setup registers"""
        self._lcd_flush()
        text = self.uart[self._uart_at:].decode("latin-1")
        self._uart_at = len(self.uart)
        lines = [ln for ln in text.replace("\r\n", "\n").split("\n")]
        for rx, rep in UART_MASKS:
            lines = [rx.sub(rep, ln) for ln in lines]
        self.ev["uart"] = [ln for ln in lines if ln]
        self.ev["nor"] = list(self.nor_ops[self._nor_at:])
        self._nor_at = len(self.nor_ops)
        periph = {n: struct.unpack("<I", self.mu.mem_read(a, 4))[0] for n, a in PERIPH}
        periph.update(self.gpio_snapshot())
        seg = {"streams": self.ev, "panel_px": [row[:128] for row in self.lfb[:160]],
               "periph": periph, "t": self.seconds}
        self.new_segment()
        return seg

    def gates(self):
        """what must hold over the whole run, whatever else differs: a list of broken rules"""
        bad = []
        for e in self.all_rf:
            if e[0] != "w":
                continue
            _, reg, v = e
            if reg == REG_STATE and v & 0x00F0 and v & 0x000E:
                bad.append("rx_only: REG_30=%04x (VCO on with a TX enable)" % v)
            elif reg == REG_PA and v != PA_OFF:
                bad.append("rx_only: REG_36=%04x (not the idle %04x)" % (v, PA_OFF))
            elif reg == REG_GPIO and v & 0x001C:
                bad.append("rx_only: REG_33=%04x (GPIO2-4, the TX switches)" % v)
        for cmd, addr in self.nor_ops:
            if cmd not in NOR_READ_ONLY:
                bad.append("nor_read_only: SPI flash command %02x at %s" % (cmd, addr))
        for e in self.all_rf:
            if e[0] == "odd":
                bad.append("rf: a write of %d bits to REG_%02x (24 make a write)" % (e[2], e[1]))
        bad += self.serial_bad
        for a, v in self.flash_writes:
            if a in FLASH_CTRL:
                bad.append("internal flash: write %08x to %08x" % (v, a))
        return bad


def run_script(image, syms, script=SCRIPT, band=None, fast_bus=True, nor=None, recorder=None):
    """run script on a fresh board: the segments, the gates and the kdh results; nor: SPI flash
    contents to start from, {address: bytes} (the rest reads blank); recorder: a Recorder
    subclass (one that can stop where there is no RF traffic, as during an upload)"""
    r = (recorder or Recorder)(image, syms, band=band, fast_bus=fast_bus)
    for addr, data in (nor or {}).items():
        r.nor_mem[addr:addr + len(data)] = data
    segs, labels, kdh = [], [], {}
    for step in script:
        op = step[0]
        if op == "boot":
            r.run_until_text("boot done\r\n", 60)
            assert "boot done" in r.uart.decode("latin-1"), r.uart[-300:]
        elif op == "wait":
            r.run_to(r.seconds + step[1])
        elif op == "key":
            r.press(step[1], True)
            r.run_to(r.seconds + step[2])
            r.press(step[1], False)
        elif op == "sense":                     # the power switch's sense line (PA15): 1 = off
            r.ext[SENSE] = step[1]
        elif op == "ptt":
            r.ext[PTT] = 0
            r.run_to(r.seconds + step[1])
            r.ext.pop(PTT, None)
        elif op == "line":
            r.serial_in((step[1] + "\n").encode())
        elif op == "kdh":
            frame = {"partial": b"\xaa\x42\x00\x00", "broken": b"\x55\x00\x83\xf4\xef",
                     "42": KDH_42}[step[1]]
            r.serial_in(frame)
            if not r.reset_requested:           # (a main loop that resets a little later counts)
                r.run_to(r.seconds + 0.05)
            kdh[step[1]] = r.reset_requested
        elif op == "check":
            segs.append(r.checkpoint())
            labels.append(step[1])
        else:
            raise ValueError(step)
    return {"segments": segs, "labels": labels, "gates": r.gates(), "kdh": kdh,
            "stats": {"seconds": r.seconds, "instructions": r.instructions,
                      "fast_bus": r.fast_bus, "spin_looks": r.spin_looks,
                      "halted": r.halted is not None, "latch": r.pins.out(*bu.LATCH)}}


def _first_diff(a, b):
    for i, (x, y) in enumerate(zip(a, b)):
        if x != y:
            return i
    return min(len(a), len(b)) if len(a) != len(b) else None


def _show(e):
    if isinstance(e, tuple):
        return "(" + ", ".join("%#x" % x if isinstance(x, int) else
                               (x.hex() if isinstance(x, bytes) else repr(x)) for x in e) + ")"
    return repr(e)


def compare(ra, rb, names=("A", "B")):
    """differences between two run_script results, as readable lines (empty: equivalent)"""
    out = []
    for name, r in zip(names, (ra, rb)):
        for g in r["gates"][:5]:
            out.append("gate broken in %s: %s" % (name, g))
    want = {k: k == "42" for k in ra["kdh"]}            # (the script's KDH frames, if it sends any)
    if ra["kdh"] != want or rb["kdh"] != want:
        out.append("kdh: %s %s, %s %s (want partial/broken False, 42 True)"
                   % (names[0], ra["kdh"], names[1], rb["kdh"]))
    for label, sa, sb in zip(ra["labels"], ra["segments"], rb["segments"]):
        for s in ("rf", "panel", "uart", "nor", "pins"):
            a, b = sa["streams"][s], sb["streams"][s]
            if s == "pins":                     # each pin's own history; pins may move in any order
                a, b = sorted(a, key=lambda e: e[:2]), sorted(b, key=lambda e: e[:2])
            i = _first_diff(a, b)
            if i is None:
                continue
            ctx = lambda v: " ".join(_show(e) for e in v[max(0, i - 2):i + 3])  # noqa: E731
            out.append("[%s] %s differs at %d of %d/%d\n    %s: %s\n    %s: %s"
                       % (label, s, i, len(a), len(b), names[0], ctx(a), names[1], ctx(b)))
        pa, pb = sa["panel_px"], sb["panel_px"]
        diff = [(x, y) for y in range(160) for x in range(128) if pa[y][x] != pb[y][x]]
        if diff:
            xs, ys = [d[0] for d in diff], [d[1] for d in diff]
            out.append("[%s] panel: %d pixels differ in x %d-%d, y %d-%d"
                       % (label, len(diff), min(xs), max(xs), min(ys), max(ys)))
        for k in sa["periph"]:
            if sa["periph"][k] != sb["periph"][k]:
                out.append("[%s] %s: %08x vs %08x" % (label, k, sa["periph"][k], sb["periph"][k]))
    for name, r in zip(names, (ra, rb)):
        if r["stats"]["spin_looks"]:
            out.append("note: %s spun on TMR14 (%d looks charged 1 us): its clock moved by them"
                       % (name, r["stats"]["spin_looks"]))
    for k in ("halted", "latch"):
        if ra["stats"][k] != rb["stats"][k]:
            out.append("%s: %s %s, %s %s" % (k, names[0], ra["stats"][k], names[1], rb["stats"][k]))
    if len(ra["labels"]) != len(rb["labels"]):
        out.append("segments: %d vs %d" % (len(ra["labels"]), len(rb["labels"])))
    return out


def summary(r):
    """one line per segment: how much each stream holds (to see the test is not comparing nothing)"""
    lines = []
    for label, s in zip(r["labels"], r["segments"]):
        st = s["streams"]
        writes = sum(1 for e in st["rf"] if e[0] == "w")
        lit = sum(1 for row in s["panel_px"] for c in row if c)
        lines.append("%-16s t=%7.3f rf=%5d (w %4d) panel=%5d uart=%3d nor=%3d pins=%2d lit=%5d"
                     % (label, s["t"], len(st["rf"]), writes, len(st["panel"]), len(st["uart"]),
                        len(st["nor"]), len(st["pins"]), lit))
    return lines


# ---- the Rust port's record (stage E) ----
# The runs the C base was proven against, kept as data after the Rust port (radios/uv21/fw) left
# the tree: tests/data/uv21/rust/NAME.json.gz, one run_script result each, read back exactly as
# run_script returned it (tuples, bytes and dict keys kept), so compare() and its readable
# differences work on them as on a live run. tests/data/uv21/rust/README.md says how they were made.
RECORDS = os.path.join(ROOT, "tests", "data", "uv21", "rust")


def _enc(v):
    if isinstance(v, tuple):
        return {"t": [_enc(x) for x in v]}
    if isinstance(v, (bytes, bytearray)):
        return {"b": bytes(v).hex()}
    if isinstance(v, list):
        return [_enc(x) for x in v]
    if isinstance(v, dict):
        return {"d": [[_enc(k), _enc(x)] for k, x in v.items()]}
    if v is None or isinstance(v, (bool, int, float, str)):
        return v
    raise TypeError(type(v))


def _dec(v):
    if isinstance(v, list):
        return [_dec(x) for x in v]
    if isinstance(v, dict):
        (k, x), = v.items()
        if k == "t":
            return tuple(_dec(e) for e in x)
        if k == "b":
            return bytes.fromhex(x)
        if k == "d":
            return {_dec(a): _dec(b) for a, b in x}
        raise ValueError(k)
    return v


def save_record(name, r, replace=False):
    """write a run_script result as tests/data/uv21/rust/NAME.json.gz (the same bytes each time).
    A record that exists is the Rust port's and is never replaced by accident: replace=True only
    when the C base changed on purpose, and then the records' README says so"""
    os.makedirs(RECORDS, exist_ok=True)
    path = os.path.join(RECORDS, name + ".json.gz")
    if os.path.exists(path) and not replace:
        raise FileExistsError(path + ": the Rust port's record (replace=True, and say so in its README)")
    data = json.dumps(_enc(r), separators=(",", ":"), sort_keys=False, allow_nan=False).encode()
    with open(path, "wb") as f:
        f.write(gzip.compress(data, compresslevel=9, mtime=0))


# the C base's deliberate departures from the Rust port's records, applied to the records as read:
# one register write for another
C_CHANGES = {
    # REG_48's receive volume 63 -> 55 (Jeff, 2026-12-26: receive sat ~10 dB above the TTS voice)
    ("w", 0x48, 0xB3FF): ("w", 0x48, 0xB37F),
}


def rust_record(name):
    """the Rust port's run NAME, as run_script returned it, with C_CHANGES applied"""
    with open(os.path.join(RECORDS, name + ".json.gz"), "rb") as f:
        r = _dec(json.loads(gzip.decompress(f.read())))
    for seg in r["segments"]:
        rf = seg["streams"]["rf"]
        seg["streams"]["rf"] = [C_CHANGES.get(e, e) for e in rf]
    return r


# ---- the image ----
def image_c(key=bd.KEY):
    """the C base (radios/uv21/base, `make -C radios/uv21 base`), keyed unless key is None"""
    return bd.build(key)


SCRIPTS = {"main": SCRIPT, "power": POWER_OFF, "sense": SENSE_OFF_AT_BOOT}
RECORD_OF = {"main": "main", "power": "power-blank", "sense": "sense-off-at-boot"}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--script", default="main", choices=SCRIPTS)
    ap.add_argument("--self", action="store_true",
                    help="the C base against itself, not against the Rust port's record")
    ap.add_argument("--bitbus", action="store_true",
                    help="run the C base's RF bus bit by bit through the GPIO model, not the fast bus")
    args = ap.parse_args(argv)
    c = image_c()
    if args.self:
        ra, name = run_script(*c, SCRIPTS[args.script]), "c"
    else:
        ra, name = rust_record(RECORD_OF[args.script]), "rust"
    rb = run_script(*c, SCRIPTS[args.script], fast_bus=not args.bitbus)
    print("A = %s\n  " % name + "\n  ".join(summary(ra)))
    print("B = c%s\n  " % (" (bit by bit bus)" if args.bitbus else "") + "\n  ".join(summary(rb)))
    diffs = compare(ra, rb, (name, "c"))
    print("\n".join(diffs) if diffs else "EQUIVALENT")
    return 1 if diffs else 0


if __name__ == "__main__":
    sys.exit(main())
