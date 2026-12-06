#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Run a Mini platform image in the pi32v2-isa simulator (MIT-0, jvitkauskas/pi32v2-isa,
tools/llvm/sim.py) with a small AC695N peripheral model, and check what it does to the pins.

    python3 emu_bringup.py --isa PATH/TO/pi32v2-isa IMAGE.elf [--held] [--steps N]

The model: GPIO ports A-C (OUT/IN/DIR/DIE/PU/PD; inputs read their pull-up unless a key is
held), and the P33 serial interface (bytes framed by CON bit 0, decoded into P33 writes/ORs).
Everything else in the peripheral space reads back what was written. No real time. Port DIR
registers reset to all inputs: the simulator drops stores that leave a word unchanged, so a
DIR that read 0 at reset would hide `DIR &= ~pin` entirely.

Checks (exit 1 on failure): the watchdog is first cleared within the first 200 instructions,
then at least every 20,000 instructions; PB10 (power hold) is driven high; with --held the
image sees the PTT-A + "=" chord (bringup_state 2), else 1.
"""
import argparse
import struct
import sys
from pathlib import Path

PORTS = {0x1E5000: "A", 0x1E5040: "B", 0x1E5080: "C"}
P33_CON, P33_DAT = 0x1E3E08, 0x1E3E0C


def make_memory(sim, held):
    class MiniMemory(sim.Memory):
        def __init__(self):
            super().__init__()
            self.regs = {}
            self.p33_bytes = []
            self.p33_ops = []          # (step, op, addr, value)
            self.pin_events = []       # (step, port, pin, level)
            self.driven = {}
            self.cpu = None
            self.low_inputs = {("A", 4), ("C", 2)} if held else set()

        def reg(self, w):
            """a register's value; port DIR resets to all inputs (1s), the rest to 0"""
            return self.regs.get(w, 0xFFFFFFFF if (w - 8) in PORTS else 0)

        @staticmethod
        def periph(a):
            return 0x1E0000 <= a < 0x200000

        def port_in(self, base):
            name = PORTS[base]
            out = self.reg(base)
            dirr = self.reg(base + 8)
            pu = self.reg(base + 0x10)
            val = 0
            for pin in range(16):
                m = 1 << pin
                if dirr & m:
                    level = 0 if (name, pin) in self.low_inputs else (1 if pu & m else 0)
                else:
                    level = 1 if out & m else 0
                val |= level << pin
            return val

        def read(self, a, n):
            if not self.periph(a):
                return super().read(a, n)
            w = a & ~3
            if w - 4 in PORTS:
                v = self.port_in(w - 4)
            elif w == P33_CON:
                v = self.reg(w) & ~0x2      # never busy
            else:
                v = self.reg(w)
            return struct.pack("<I", v)[a - w:a - w + n]

        def write(self, a, data):
            if not self.periph(a):
                return super().write(a, data)
            w = a & ~3
            old = self.reg(w)
            buf = bytearray(struct.pack("<I", old))
            buf[a - w:a - w + len(data)] = data
            new = struct.unpack("<I", bytes(buf))[0]
            self.regs[w] = new
            step = self.cpu.steps if self.cpu else 0
            if w in PORTS or (w - 8) in PORTS:
                self.note_pins(w if w in PORTS else w - 8, step)
            if w == P33_CON:
                if (new & 1) and not (old & 1):
                    self.p33_bytes = []
                if (new & 0x10) and not (old & 0x10):
                    self.p33_bytes.append(self.regs.get(P33_DAT, 0) & 0xFF)
                    self.regs[w] = new & ~0x10
                if (old & 1) and not (new & 1):
                    self.p33_frame(step)

        def note_pins(self, base, step):
            name = PORTS[base]
            out = self.reg(base)
            dirr = self.reg(base + 8)
            for pin in range(16):
                m = 1 << pin
                level = None if dirr & m else (1 if out & m else 0)
                if self.driven.get((name, pin), "x") != level:
                    self.driven[(name, pin)] = level
                    if level is not None:
                        self.pin_events.append((step, name, pin, level))

        def p33_frame(self, step):
            b = self.p33_bytes
            if len(b) == 3:
                op = "or" if b[0] & 0x20 else ("and" if b[0] & 0x40 else "write")
                self.p33_ops.append((step, op, ((b[0] & 3) << 8) | b[1], b[2]))
            self.p33_bytes = []

    return MiniMemory()


def word(mem, syms, name):
    return struct.unpack("<I", mem.read(syms[name], 4))[0] if name in syms else None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--isa", required=True, type=Path)
    ap.add_argument("elf", type=Path)
    ap.add_argument("--held", action="store_true", help="hold PTT-A and = at power-on")
    ap.add_argument("--steps", type=int, default=60000)
    a = ap.parse_args()
    sys.path.insert(0, str(a.isa / "tools" / "llvm"))
    import sim

    class MiniCPU(sim.CPU):
        """sim.CPU plus `sr = constant` (li.sr_u32), which the start-up uses for sp and ssp: the
        simulator's model of it needs a hardware run's context. sr 14 is sp, 13 ssp (the
        interrupt stack, kept here only to check it); other targets are refused."""
        ssp = None

        def step(self):
            insn, raw, size = self.decode(self.pc)
            if insn.id != "li.sr_u32":
                return super().step()
            if self.after_then is not None:
                raise RuntimeError(f"{self.pc:#x}: li.sr_u32 inside an if block")
            s, n = raw["s"], raw["n"] & 0xFFFFFFFF
            if s == 14:
                self.sp = n
            elif s == 13:
                self.ssp = n
            else:
                raise RuntimeError(f"{self.pc:#x}: li.sr_u32 to special register {s}")
            self.pc += size
            self.steps += 1

    cpu = MiniCPU()
    cpu.mem = make_memory(sim, a.held)
    cpu.mem.cpu = cpu
    syms = cpu.load_elf(a.elf.read_bytes())
    cpu.pc = syms["_start"]
    try:
        while cpu.steps < a.steps:
            cpu.step()
    except RuntimeError as e:
        print(f"STOP after {cpu.steps} instructions: {e}")
        return 1
    mem = cpu.mem
    clears = [s for s, op, addr, v in mem.p33_ops if op == "or" and addr == 0x80 and v == 0x40]
    gaps = [b - a_ for a_, b in zip(clears, clears[1:])]
    state, loops = word(mem, syms, "bringup_state"), word(mem, syms, "bringup_loops")
    print(f"{cpu.steps} instructions, {len(clears)} watchdog clears, first at "
          f"{clears[0] if clears else None}, largest gap {max(gaps) if gaps else None}")
    for step, port, pin, level in mem.pin_events:
        print(f"  pin P{port}{pin} -> {level} at {step}")
    print(f"  bringup_state={state} bringup_loops={loops} sp={cpu.sp:#x} ssp={cpu.ssp:#x}"
          if cpu.ssp is not None else f"  bringup_state={state} bringup_loops={loops}")
    bad = []
    if not clears or clears[0] > 200:
        bad.append("watchdog not cleared within 200 instructions")
    if gaps and max(gaps) > 20000:
        bad.append("watchdog gap over 20,000 instructions")
    if not any(p == "B" and n == 10 and lv == 1 for _, p, n, lv in mem.pin_events):
        bad.append("PB10 power hold never driven high")
    if cpu.ssp is None or not 0x1000 <= cpu.ssp < 0x2BF00 or not 0x1000 < cpu.sp <= 0x2BF00:
        bad.append("stacks not set inside RAM 0x1000-0x2BF00")
    want = 2 if a.held else 1
    if state is not None and state != want:
        bad.append(f"bringup_state {state}, expected {want}")
    for b in bad:
        print("FAIL", b)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
