#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run the Mini update core in the pi32v2-isa simulator against models of the radio's flash,
flash controller and cable UART, with the vendored flasher's own session logic as the host.

    python3 emu_core.py --isa PATH/TO/pi32v2-isa --elf core.elf --flash test.flash \
        --ufw test.ufw --scenario update [--sfc-mode N] [--echo] [--wp blank|same|differ]

Scenarios
  update   PTT-A and "=" held. The host pings, names 9600 baud and serves the .ufw. The core
           must store the loader in the settings area only, leave the hand-over record in RAM
           and flash, and reset through the P33 soft reset.
  retry    as update, but the first file the host serves has one wrong byte in the loader: the
           core must report an error, write nothing outside the settings area, stay in update
           mode, and complete the update when the host starts again with the good file.
  same     the host serves the very image that is installed: JieLi's library compares the
           file entries, reports 0x97 and writes nothing.
  ping     no keys, no system image: the core must enter update mode by itself and answer.
  system   no keys, a valid system image (test.flash built with --system): the core must jump
           to its entry with the hand-off block in r0 and touch neither the flash nor the UART.

What the models are, and are not. The CPU is pi32v2-isa's instruction models (fitted to
hardware). The peripherals are written from JieLi's Apache-2.0 driver code and the public
notes on the Mini: the SPI NOR chip (the commands JieLi's driver sends, with the bus width of
every phase checked), SPI0, the flash controller's mapped window (ENC cipher per 32-byte block,
the plain window over the settings area, and no access at all while the controller is
suspended), UART1 with DMA, the P33 interface, the tick timer and the pins. They check the
core's logic and its use of JieLi's libraries against our reading of the hardware; they cannot
prove the hardware agrees. Flash time, UART time and the CPU clock are not modelled.

The host is fw/tools/mini_fw_update.py (GPL-3, the flasher that updates real Minis): its
Parser, Session and check_outgoing are loaded unchanged, so every frame the core sends is
parsed, and every answer made, by the code that would talk to a radio.
"""
import argparse
import struct
import sys
import types
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "tools"))
import mini_image as mi  # noqa: E402

M = 0xFFFFFFFF
RAM_END = 0x30000
MAPPED = mi.MAPPED
MAPPED_END = MAPPED + mi.FLASH_SIZE - mi.SFC_BASE
PORTS = {0x1E5000: "A", 0x1E5040: "B", 0x1E5080: "C", 0x1E50C0: "D"}
P33_CON, P33_DAT = 0x1E3E08, 0x1E3E0C
SPI_CON, SPI_BUF, SPI_ADR, SPI_CNT = 0x1E1C00, 0x1E1C08, 0x1E1C0C, 0x1E1C10
SFC_CON, SFC_WIN_CON, SFC_WIN_END, SFC_WIN_BEG = 0x1F0200, 0x1F0300, 0x1F0308, 0x1F030C
CACHE_CON = 0x101000
TICK_CON = 0x10F0EC
PORT_FLAG = 0x1E511C
UT = 0x1E2100
UPDATA_PARM_AT = 0x2FF88
BOOT_SP, BOOT_ARG, BOOT_HEAD = 0x2E000, 0x2E100, 0x2E200


class Fail(Exception):
    pass


class Reset(Exception):
    pass


class Never(int):
    """An int that compares unequal to everything: see PState."""
    __hash__ = int.__hash__

    def __eq__(self, other):
        return False

    def __ne__(self, other):
        return True


# ------------------------------------------------------------------------------- flash chip

class FlashChip:
    """A 1 MB SPI NOR flash in the Puya P25Q80's command set, as far as JieLi's driver uses it.
    Each command has a list of phases (count, direction, bus width); a transfer that does not
    fit the phase it falls in fails the test. Programming only clears bits; erased is 0xFF."""
    JEDEC = bytes([0x85, 0x60, 0x14])
    # after the command byte: (bytes, "out" = to the chip / "in", width), then the data phase
    READS = {
        0x03: ([(3, "out", 1)], 1),
        0x0B: ([(3, "out", 1), (1, "in", 1)], 1),
        0x3B: ([(3, "out", 1), (2, "in", 2)], 2),
        0x6B: ([(3, "out", 1), (4, "in", 4)], 4),
        0xBB: ([(4, "out", 2)], 2),
        0xEB: ([(4, "out", 4), (2, "in", 4)], 4),
    }
    ERASES = {0x20: 0x1000, 0xD8: 0x10000, 0x81: 0x100}

    def __init__(self, image, sr1=0, sr2=0, continuous=None):
        self.mem = bytearray(image)
        self.cont = continuous   # 0xBB or 0xEB while the chip is in continuous read mode
        self.sr1, self.sr2 = sr1, sr2
        self.wel = False
        self.cs = 1
        self.cmd = None
        self.implicit = False
        self.got = []            # bytes to the chip after the command byte
        self.n_in = 0            # bytes read in this command
        self.addr = None
        self.busy_reads = 0
        self.ops = []            # (step, kind, addr, length)
        self.sr_writes = []
        self.dirty = None        # callback(addr, length) when contents change
        self.step = lambda: 0
        self.cmds = {}

    def select(self, level):
        if level == self.cs:
            return
        self.cs = level
        if level == 0:
            # in continuous read mode a read starts at the address, with no command byte
            self.cmd, self.got, self.n_in, self.addr = self.cont, [], 0, None
            self.implicit = self.cont is not None
        else:
            self.finish()

    def phase(self, direction, width):
        """Check a transfer after the command byte against the command's phases."""
        cmd = self.cmd
        pos = len(self.got) + self.n_in
        if cmd in self.READS:
            phases, data = self.READS[cmd], "in"
        elif cmd == 0x02:
            phases, data = ([(3, "out", 1)], 1), "out"
        else:
            if width != 1:
                raise Fail(f"flash: command {cmd:#04x} used at {width}-bit width")
            return "plain"
        for n, d, w in phases[0]:
            if pos < n:
                if (d, w) != (direction, width):
                    raise Fail(f"flash: command {cmd:#04x} byte {pos}: {direction} {width}-bit, expected {d} {w}-bit")
                return "head"
            pos -= n
        if direction != data or width != phases[1]:
            raise Fail(f"flash: command {cmd:#04x} data must be {phases[1]}-bit {data}, got {direction} {width}-bit")
        return "data"

    def out(self, b, width):
        if self.cs:
            raise Fail(f"flash: byte {b:#04x} sent with chip select high")
        if self.implicit and not self.got and width == 1 and b == 0xFF:
            self.cmd, self.implicit = 0xFF, False     # FF on one wire: leave continuous read
            return
        if self.cmd is None:
            if width != 1:
                raise Fail(f"flash: command byte {b:#04x} sent {width}-bit")
            self.cmd = b
            self.cmds[b] = self.cmds.get(b, 0) + 1
            known = set(self.READS) | set(self.ERASES) | {0x02, 0x06, 0x04, 0x50, 0x05, 0x35, 0x01, 0x31, 0x9F, 0x4B, 0x75, 0x7A, 0xFF}
            if b not in known:
                raise Fail(f"flash: command {b:#04x} is not in the model")
            return
        self.phase("out", width)
        self.got.append(b)

    def inp(self, width):
        if self.cs:
            raise Fail("flash: read with chip select high")
        cmd = self.cmd
        if cmd is None:
            raise Fail("flash: read before a command byte")
        kind = self.phase("in", width)
        k = self.n_in
        self.n_in += 1
        if cmd in self.READS:
            if kind == "head":
                return 0xFF
            if self.addr is None:
                self.addr = (self.got[0] << 16) | (self.got[1] << 8) | self.got[2]
            v = self.mem[self.addr % len(self.mem)]
            self.addr += 1
            return v
        if cmd == 0x05:
            busy = 1 if self.busy_reads > 0 else 0
            self.busy_reads = max(0, self.busy_reads - 1)
            return (self.sr1 & 0xFC) | (2 if self.wel else 0) | busy
        if cmd == 0x35:
            return self.sr2
        if cmd == 0x9F:
            return self.JEDEC[k % 3]
        if cmd == 0x4B:
            return (0x40 + k) & 0xFF
        raise Fail(f"flash: read inside command {cmd:#04x}")

    def finish(self):
        cmd, got = self.cmd, self.got
        if cmd is None:
            return
        if cmd in (0xBB, 0xEB):
            if len(got) >= 4:
                self.cont = cmd if got[3] & 0xF0 == 0xA0 else None
        elif cmd == 0xFF:
            self.cont = None
        elif cmd == 0x06 or cmd == 0x50:
            self.wel = True
        elif cmd == 0x04:
            self.wel = False
        elif cmd in self.ERASES:
            if len(got) != 3:
                raise Fail(f"flash: erase {cmd:#04x} with {len(got)} address bytes")
            size = self.ERASES[cmd]
            a = ((got[0] << 16) | (got[1] << 8) | got[2]) & ~(size - 1)
            if not self.wel:
                raise Fail(f"flash: erase at {a:#x} without write enable")
            self.mem[a:a + size] = b"\xff" * size
            self.ops.append((self.step(), "erase", a, size))
            self.wel, self.busy_reads = False, 1
            if self.dirty:
                self.dirty(a, size)
        elif cmd == 0x02:
            if len(got) < 4:
                raise Fail("flash: page program without data")
            a = (got[0] << 16) | (got[1] << 8) | got[2]
            data = got[3:]
            if not self.wel:
                raise Fail(f"flash: program at {a:#x} without write enable")
            if len(data) > 256:
                raise Fail(f"flash: {len(data)} bytes in one page program")
            page = a & ~0xFF
            for k, b in enumerate(data):
                self.mem[page | ((a + k) & 0xFF)] &= b
            self.ops.append((self.step(), "program", a, len(data)))
            self.wel, self.busy_reads = False, 1
            if self.dirty:
                self.dirty(page, 256)
        elif cmd in (0x01, 0x31):
            if not self.wel:
                raise Fail("flash: status write without write enable")
            if cmd == 0x01:
                self.sr1 = got[0] & 0xFC
                if len(got) > 1:
                    self.sr2 = got[1]
            else:
                self.sr2 = got[0]
            self.sr_writes.append((self.step(), cmd, bytes(got)))
            self.wel, self.busy_reads = False, 1
        self.cmd = None


# ------------------------------------------------------------------------------- the machine

def make_machine(sim, flash, opts):
    class MiniMemory(sim.Memory):
        def __init__(self):
            super().__init__()
            self.ram = bytearray(b"\xEE" * RAM_END)
            self.regs = {SFC_CON: 1 | (opts.sfc_mode << 8),
                         PORT_FLAG: 0x20 if opts.cs_pa13 else 0}
            self.cpu = None
            self.loading = False
            self.flash = flash
            flash.dirty = self.flash_dirty
            flash.step = lambda: self.cpu.steps if self.cpu else 0
            self.plain = {}                     # mapped 32-byte block number -> bytes
            self.other = set()                  # pages touched outside every known region
            self.low_inputs = {("A", 4), ("C", 2)} if opts.held else set()
            self.pin_events, self.driven = [], {}
            self.p33_bytes, self.p33_ops = [], []
            self.spi_pend = 0
            self.spi_use = 0
            self.uart = None
            self.reg_writes = {}

        # ---- flash controller
        @property
        def sfc_on(self):
            return self.regs[SFC_CON] & 1

        def flash_dirty(self, addr, length):
            first = (addr - mi.SFC_BASE) >> 5
            for blk in range(first, ((addr + length - 1 - mi.SFC_BASE) >> 5) + 1):
                self.plain.pop(blk, None)

        def window(self, a):
            return (self.reg(SFC_WIN_CON) & 2) and self.reg(SFC_WIN_BEG) <= a <= self.reg(SFC_WIN_END)

        def mapped(self, a, n):
            if not self.sfc_on:
                raise Fail(f"flash read at {a:#x} while the flash controller is suspended")
            out = bytearray()
            while n:
                off = a - MAPPED
                blk, pos = off >> 5, off & 31
                key = (blk, bool(self.window(a & ~31)))
                got = self.plain.get(blk)
                if got is None or got[0] != key[1]:
                    raw = bytes(self.flash.mem[mi.SFC_BASE + (blk << 5):mi.SFC_BASE + (blk << 5) + 32])
                    body = raw if key[1] else mi.enc(raw, opts.chip_key ^ ((blk << 3) & 0xFFFF))
                    got = self.plain[blk] = (key[1], body)
                take = min(n, 32 - pos)
                out += got[1][pos:pos + take]
                a += take
                n -= take
            return bytes(out)

        def sfc_resume(self):
            """The mask ROM's sfc_resume: the controller takes the bus back."""
            if self.flash.cs == 0:
                raise Fail("sfc_resume with the flash chip still selected")
            if self.sfc_on:
                raise Fail("sfc_resume while the flash controller is already running")
            want = {6: 0xBB, 7: 0xEB}.get(opts.sfc_mode)
            if self.flash.cont != want:
                raise Fail("sfc_resume with the flash chip " + ("out of" if want else "left in")
                           + " continuous read mode: the controller could not read it")
            self.regs[SFC_CON] |= 1
            self.regs[SPI_CON] = self.reg(SPI_CON) & ~1

        # ---- registers
        def reg(self, w):
            return self.regs.get(w, 0xFFFFFFFF if (w - 8) in PORTS else 0)

        @staticmethod
        def periph(a):
            return 0x1E0000 <= a < 0x200000 or 0x100000 <= a < 0x110000

        def port_in(self, base):
            name = PORTS[base]
            out, dirr, pu = self.reg(base), self.reg(base + 8), self.reg(base + 0x10)
            val = 0
            for pin in range(16):
                m = 1 << pin
                if dirr & m:
                    level = 0 if (name, pin) in self.low_inputs else (1 if pu & m else 0)
                else:
                    level = 1 if out & m else 0
                val |= level << pin
            return val

        def read_reg(self, w):
            if w - 4 in PORTS:
                return self.port_in(w - 4)
            if w == P33_CON:
                return self.reg(w) & ~0x2
            if w == SPI_CON:
                return (self.reg(w) & ~0xC000) | (self.spi_pend << 15)
            if w == CACHE_CON:
                return self.reg(w) | 0x20
            if w == TICK_CON:
                return self.reg(w) | 0x80
            if UT <= w < UT + 0x40 and self.uart:
                return self.uart.read(w - UT)
            return self.reg(w)

        def read(self, a, n):
            if a + n <= RAM_END:
                return bytes(self.ram[a:a + n])
            if MAPPED <= a < MAPPED_END:
                return self.mapped(a, n)
            if self.periph(a):
                w = a & ~3
                if a + n <= w + 4:
                    return struct.pack("<I", self.read_reg(w) & M)[a - w:a - w + n]
                return bytes(self.read(a + k, 1)[0] for k in range(n))
            self.other.add(a >> 12)
            return super().read(a, n)

        def write(self, a, data):
            if self.loading:
                return
            n = len(data)
            if a + n <= RAM_END:
                self.ram[a:a + n] = data
                return
            if MAPPED <= a < MAPPED_END:
                raise Fail(f"store to the mapped flash at {a:#x}")
            if not self.periph(a):
                self.other.add(a >> 12)
                return super().write(a, data)
            w = a & ~3
            if a + n > w + 4:
                for k in range(n):
                    self.write(a + k, data[k:k + 1])
                return
            old = self.reg(w)
            if n == 4:
                new = struct.unpack("<I", bytes(data))[0]
            else:
                buf = bytearray(struct.pack("<I", self.read_reg(w) & M))
                buf[a - w:a - w + n] = data
                new = struct.unpack("<I", bytes(buf))[0]
            self.write_reg(w, new, old)

        def write_reg(self, w, new, old):
            step = self.cpu.steps if self.cpu else 0
            self.reg_writes[w] = self.reg_writes.get(w, 0) + 1
            if UT <= w < UT + 0x40 and self.uart:
                self.uart.write(w - UT, new)
                return
            if w == SPI_CON:
                if new & 0x4000:
                    self.spi_pend = 0
                self.regs[w] = new & ~0xC000
                return
            if w == SPI_BUF:
                self.spi_byte(new & 0xFF)
                return
            if w == SPI_CNT:
                self.spi_dma(self.reg(SPI_ADR), new)
                return
            if w == SFC_CON:
                if (new & 1) and not (old & 1):
                    raise Fail("the flash controller was switched on by a register write (expected: ROM sfc_resume)")
                if (old & 1) and not (new & 1):
                    self.flash.select(self.cs_pin())
                self.regs[w] = new & 0x7FFFFFFF
                return
            if w in (SFC_WIN_CON, SFC_WIN_BEG, SFC_WIN_END):
                self.regs[w] = new
                self.plain.clear()
                return
            self.regs[w] = new
            if w in PORTS or (w - 8) in PORTS:
                self.note_pins(w if w in PORTS else w - 8, step)
                if not self.sfc_on:
                    self.flash.select(self.cs_pin())
            if w == P33_CON:
                if (new & 1) and not (old & 1):
                    self.p33_bytes = []
                if (new & 0x10) and not (old & 0x10):
                    self.p33_bytes.append(self.regs.get(P33_DAT, 0) & 0xFF)
                    self.regs[w] = new & ~0x10
                if (old & 1) and not (new & 1):
                    self.p33_frame(step)

        # ---- pins
        def cs_pin(self):
            base, bit = (0x1E5000, 13) if self.reg(PORT_FLAG) & 0x20 else (0x1E50C0, 3)
            if (self.reg(base + 8) >> bit) & 1:
                return 1                        # an input: the pull-up holds it high
            return (self.reg(base) >> bit) & 1

        def note_pins(self, base, step):
            name = PORTS[base]
            out, dirr = self.reg(base), self.reg(base + 8)
            for pin in range(16):
                m = 1 << pin
                level = None if dirr & m else (1 if out & m else 0)
                if self.driven.get((name, pin), "x") != level:
                    self.driven[(name, pin)] = level
                    if level is not None and name != "D" and not (name == "A" and pin == 13):
                        self.pin_events.append((step, name, pin, level))

        def p33_frame(self, step):
            b = self.p33_bytes
            if len(b) == 3:
                op = "or" if b[0] & 0x20 else ("and" if b[0] & 0x40 else "write")
                addr = ((b[0] & 3) << 8) | b[1]
                self.p33_ops.append((step, op, addr, b[2]))
                if op == "or" and addr == 0xA0 and b[2] & 0x10:
                    self.p33_bytes = []
                    raise Reset()
            self.p33_bytes = []

        # ---- SPI0
        def spi_width(self):
            con = self.reg(SPI_CON)
            return 4 if con & 0x800 else (2 if con & 0x400 else 1)

        def spi_check(self):
            if self.sfc_on:
                raise Fail("SPI0 transfer while the flash controller owns the bus")
            if not self.reg(SPI_CON) & 1:
                raise Fail("SPI0 transfer with SPI0 switched off")
            self.spi_use += 1

        def spi_byte(self, v):
            self.spi_check()
            if self.reg(SPI_CON) & 0x1000:
                self.regs[SPI_BUF] = self.flash.inp(self.spi_width())
            else:
                self.flash.out(v, self.spi_width())
            self.spi_pend = 1

        def spi_dma(self, addr, n):
            self.spi_check()
            w = self.spi_width()
            if self.reg(SPI_CON) & 0x1000:
                for k in range(n):
                    self.write(addr + k, bytes([self.flash.inp(w)]))
            else:
                for b in self.read(addr, n):
                    self.flash.out(b, w)
            self.spi_pend = 1

    class PState(sim.State):
        """The instruction models read a word, merge the stored bytes and drop the store when
        the word comes out unchanged. A hardware register must see every store (a data
        register written twice with one value transfers twice), so the second load of a
        register within one instruction returns a value that never compares equal."""

        def __init__(self, cpu, pc, size, tgt):
            super().__init__(cpu, pc, size, tgt)
            self.seen = set()

        def load(self, address, size=4):
            a = address & M
            v = int.from_bytes(self.mem.read(a, size), "little")
            if MiniMemory.periph(a):
                if (a, size) in self.seen:
                    return Never(v)
                self.seen.add((a, size))
            return v

    sim.State = PState

    class MiniCPU(sim.CPU):
        ssp = None
        hooks = {}
        trace = []

        def decode(self, pc):
            got = self.cache.get(pc)
            if got is None:
                got = super().decode(pc)
                RAW_IDS.add(id(got[1]))
            return got

        def plain_next(self, size):
            """Finish an instruction handled here that only falls through."""
            self.seq = self.pc + size
            if self.after_then is not None:
                self.after_then[0] -= 1
            self.pc += size
            self.steps += 1
            self.check_then()

        def step(self):
            pc = self.pc
            tr = self.trace
            tr.append(pc)
            if len(tr) > 4096:
                del tr[:2048]
            if pc >= MAPPED and not self.mem.sfc_on:
                raise Fail(f"instruction fetch from flash at {pc:#x} while the flash controller is suspended")
            hook = self.hooks.get(pc)
            if hook is not None:
                hook(self)
                self.steps += 1
                return
            insn, raw, size = self.decode(pc)
            i = insn.id
            if i == "li.sr_u32":
                if self.after_then is not None:
                    raise RuntimeError(f"{pc:#x}: li.sr_u32 inside an if block")
                s, n = raw["s"], raw["n"] & M
                if s == 14:
                    self.sp = n
                elif s == 13:
                    self.ssp = n
                else:
                    raise RuntimeError(f"{pc:#x}: li.sr_u32 to special register {s}")
                return self.plain_next(size)
            if i in SOFT_NOPS:
                return self.plain_next(size)
            if i == "mov.r_sr" and raw["s"] == 11:      # rN = icfg: the simulator's own icfg
                self.R[raw["r"]] = self.icfg & M
                return self.plain_next(size)
            if i == "mov.sr_r" and raw["s"] == 11:      # icfg = rN
                self.icfg = self.R[raw["r"]] & M
                return self.plain_next(size)
            return super().step()

    RAW_IDS = set()
    memo = {}
    plain_operands = sim.check.operands

    def operands(insn, raw):
        key = id(raw)
        hit = memo.get(key)
        if hit is None:
            hit = plain_operands(insn, raw)
            if key in RAW_IDS:
                memo[key] = hit
        return dict(hit)

    if not opts.slow:
        sim.check.operands = operands
    cpu = MiniCPU()
    cpu.mem = MiniMemory()
    cpu.mem.cpu = cpu
    return cpu


# no visible effect on one core (pi32v2-isa's hardware notes); trigger's model needs a
# hardware run's context
SOFT_NOPS = {"csync", "nop", "trigger", "ssync"}
SIM_OWN = {"tbb", "tbh", "cli", "sti", "cli.r", "sti.r", "lockset", "lockclr",
           "push.srl", "pop.srl", "push.srmask", "pop.srmask", "li.sr_u32", "mov.sr_r"} | SOFT_NOPS


# ------------------------------------------------------------------------------- UART1

class Uart:
    """UART1 with DMA receive, as the update driver uses it: bytes from the host land at
    RXSADR; a full block sets the receive flag (bit 14), a pause after a burst the time-out
    flag (bit 11); RDC (bit 7) latches the count into HRXCNT; writing TXCNT sends from TXADR
    and sets the transmit flag (bit 15). The host's bytes arrive when the core next reads
    CON0: there is no time here."""
    CON0, CON1, BAUD, OTCNT, TXADR, TXCNT, RXSADR, RXEADR, RXCNT, HRXCNT = (
        0x00, 0x04, 0x08, 0x10, 0x14, 0x18, 0x1C, 0x20, 0x24, 0x28)

    def __init__(self, mem, on_tx, echo):
        self.mem, self.on_tx, self.echo = mem, on_tx, echo
        self.r = {}
        self.txp = self.rxp = self.otp = 0
        self.pos = 0
        self.queue = bytearray()
        self.sent = self.received = 0
        self.bauds = []
        self.lost = 0

    @property
    def on(self):
        return self.r.get(self.CON0, 0) & 1

    def pump(self):
        q = self.queue
        if not q or not self.on or self.rxp:
            return
        size = self.r.get(self.RXCNT, 0)
        if not size:
            return
        n = min(len(q), size - self.pos)
        if n > 0:
            self.mem.write(self.r.get(self.RXSADR, 0) + self.pos, bytes(q[:n]))
            del q[:n]
            self.pos += n
            self.received += n
        if self.pos >= size:
            self.rxp = 1
        else:
            self.otp = 1

    def read(self, off):
        if off == self.CON0:
            self.pump()
            return (self.r.get(off, 0) & 0x037F) | (self.otp << 11) | (self.rxp << 14) | (self.txp << 15)
        return self.r.get(off, 0)

    def write(self, off, v):
        if off == self.CON0:
            if v & 0x2000:
                self.txp = 0
            if v & 0x1000:
                self.rxp = 0
            if v & 0x0400:
                self.otp = 0
            if v & 0x80:
                self.r[self.HRXCNT] = self.pos
            self.r[off] = v & 0x037F
            return
        self.r[off] = v
        if off == self.BAUD:
            self.bauds.append(v)
        elif off == self.RXCNT:
            self.pos = 0
        elif off == self.TXCNT:
            if not self.on:
                raise Fail("UART1 transmit with the UART off")
            data = self.mem.read(self.r.get(self.TXADR, 0), v)
            self.sent += len(data)
            self.txp = 1
            if self.echo:
                self.queue += data
            self.on_tx(bytes(data))


# ------------------------------------------------------------------------------- the host

def load_flasher():
    """fw/tools/mini_fw_update.py without its trailing main() call and without pyserial."""
    path = HERE.parent / "fw" / "tools" / "mini_fw_update.py"
    src = path.read_text()
    body = src.rstrip()
    if not body.endswith("\nmain()"):
        raise SystemExit("mini_fw_update.py no longer ends in main(): update load_flasher")
    sys.modules.setdefault("serial", types.ModuleType("serial"))
    mod = types.ModuleType("mini_fw_update")
    mod.__file__ = str(path)
    exec(compile(body[:-len("main()")], str(path), "exec"), mod.__dict__)
    mod.log = lambda msg: print("   host:", msg)
    return mod


class Host:
    def __init__(self, fl, image, uart):
        self.fl, self.uart = fl, uart
        self.frames = []            # (cmd, data) from the core
        self.results = []
        self.start(image)

    def start(self, image):
        self.image = image
        self.s = self.fl.Session(image)
        self.p = self.fl.Parser()
        self.pings = 0
        self.pong = False

    def send(self, frames):
        for f in frames:
            self.fl.check_outgoing(f, self.s)
            self.uart.queue += f

    def ping(self):
        self.pings += 1
        self.send(self.s.ping()[0])

    def rx(self, data):
        got = self.p.feed(data)
        if self.p.bad:
            raise Fail(f"the core sent a frame with a bad checksum: {self.p.bad[0][:40]}")
        for cmd, body in got:
            self.frames.append((cmd, bytes(body)))
            if cmd != self.fl.DATA or self.s.reads < 6 or self.s.reads % 8 == 0:
                print(f"   core: cmd {cmd} {bytes(body)[:12].hex()} at {self.uart.mem.cpu.steps}", flush=True)
            if self.s.phase == "ping":
                if cmd == self.fl.BAUD and not body:
                    self.pong = True
                    self.send(self.s.on_frame(cmd, body)[0])
                continue
            if cmd == self.fl.RESULT and body:
                self.results.append(body[0])
            frames, switch, flagged = self.s.on_frame(cmd, body)
            if flagged:
                raise Fail(f"the flasher refused: {flagged}")
            if switch:
                raise Fail(f"the flasher wants {switch} baud in the application phase")
            self.send(frames)


# ------------------------------------------------------------------------------- run

def word(mem, a):
    return struct.unpack("<I", mem.read(a, 4))[0]


def coverage(cpu, sim, exe):
    """Every instruction of every function, decoded once: which forms have no model here."""
    missing, undecoded, total = {}, 0, 0
    ram = bytes(cpu.mem.ram)
    for s in exe["sections"]:               # the RAM code is in flash until the start-up copies it
        if s["flags"] & 2 and s["type"] == 1 and s["addr"] + s["size"] <= RAM_END:
            cpu.mem.ram[s["addr"]:s["addr"] + s["size"]] = s["data"]
    for name, value, size, bind, typ, *_ in exe["symbols"]:
        if typ != 2 or not size:
            continue
        pc, end = value, value + size
        cpu.mem.regs[SFC_CON] |= 1
        while pc < end:
            try:
                insn, raw, n = sim.CPU.decode(cpu, pc)
            except (RuntimeError, Fail):
                undecoded += 1
                pc += 2
                continue
            total += 1
            base = insn.id[:-2] if insn.id.endswith(".p") else insn.id
            if base not in cpu.models and base not in SIM_OWN:
                missing.setdefault(base, []).append((pc, name))
            pc += n
    cpu.cache.clear()
    cpu.mem.ram[:] = ram
    print(f"coverage: {total} instructions in the functions, {undecoded} words not decoded (jump tables)")
    for i, where in sorted(missing.items()):
        pc, name = where[0]
        print(f"  no model: {i} x{len(where)}, first at {pc:#x} in {name}")
    return missing


def func_at(funcs, pc):
    for value, size, name in funcs:
        if value <= pc < value + max(size, 2):
            return f"{name}+{pc - value:#x}"
    return "?"


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--isa", required=True, type=Path)
    ap.add_argument("--elf", required=True, type=Path)
    ap.add_argument("--flash", required=True, type=Path)
    ap.add_argument("--ufw", type=Path)
    ap.add_argument("--scenario", choices=["update", "retry", "same", "ping", "system", "pass"], default="update")
    ap.add_argument("--trial", action="store_true",
                    help="a trial image (trial.S): start at the other firmware's entry, 0x01E00100; "
                         "ping then means the keys are held")
    ap.add_argument("--sfc-mode", type=int, default=0,
                    help="the flash controller's read mode, 0-7 (6 and 7: continuous read)")
    ap.add_argument("--cs-pa13", action="store_true", help="flash chip select on PA13, not PD3")
    ap.add_argument("--echo", action="store_true", help="the cable echoes what the radio sends")
    ap.add_argument("--wp", choices=["blank", "same", "differ"], default="same",
                    help="the flash's write-protect record: none, matching the status registers, or not")
    ap.add_argument("--chip-key", type=lambda x: int(x, 0), default=mi.CHIP_KEY)
    ap.add_argument("--steps", type=int, default=60_000_000)
    ap.add_argument("--stall", type=int, default=3_000_000,
                    help="give up after this many instructions without UART or flash activity")
    ap.add_argument("--slow", action="store_true", help="no operand cache")
    ap.add_argument("--coverage-only", action="store_true")
    o = ap.parse_args()
    if not 0 <= o.sfc_mode <= 7:
        raise SystemExit("the flash controller has read modes 0 to 7")
    o.held = o.scenario in ("update", "retry", "same") or (o.trial and o.scenario == "ping")
    sys.path.insert(0, str(o.isa / "tools" / "llvm"))
    import sim
    from pi32v2isa.oracle import read_exec

    image = bytearray(o.flash.read_bytes())
    # the write-protect record JieLi's driver reads at every start: 44 bytes at the flash's end
    vm_kb = None
    plain_bin = mi.uncipher(bytes(image[mi.BIN_AT:mi.BIN_AT + 0x7B000]), o.chip_key)
    ents = mi.table(plain_bin)
    vm = next(e for e in ents if e.name == "VM")
    vm_kb = vm.addr >> 10
    sr_want = (0x28, 0x40)
    if o.wp != "blank":
        arg = bytes([0x20]) + struct.pack("<BBH", 0, 0, 0) + struct.pack("<BBH", sr_want[0], sr_want[1], vm_kb)
        body = struct.pack("<H", len(arg)) + arg
        zone = struct.pack("<H", mi.crc16(body)) + body
        zone += b"\xff" * (44 - len(zone))
        image[mi.FLASH_SIZE - 44:] = zone
    before = bytes(image)
    chip = FlashChip(image, *(sr_want if o.wp == "same" else (0, 0)),
                     continuous={6: 0xBB, 7: 0xEB}.get(o.sfc_mode))
    cpu = make_machine(sim, chip, o)
    mem = cpu.mem
    elf = o.elf.read_bytes()
    exe = read_exec(elf)
    mem.loading = True
    syms = cpu.load_elf(elf)
    mem.loading = False
    funcs = sorted((v, s, n) for n, v, s, b, t, *_ in exe["symbols"] if t == 2 and n)
    missing = coverage(cpu, sim, exe)
    if o.coverage_only:
        return 1 if missing else 0

    # the bootloader's hand-off: r0 -> {flash head, flash offset and address of the app area,
    # chip key, trim, Bluetooth address}, on its own stack
    head = mi.enc(bytes(image[mi.BIN_AT:mi.BIN_AT + 32]), 0xFFFF)
    mem.write(BOOT_HEAD, head)
    mem.write(BOOT_ARG, struct.pack("<IIIHH8s", BOOT_HEAD, mi.SFC_BASE, MAPPED, o.chip_key, 0x1234,
                                    bytes(range(0xB0, 0xB8))))
    cpu.R[0] = BOOT_ARG
    cpu.sp = BOOT_SP
    cpu.pc = mi.ENTRY if o.trial else syms["_start"]
    cpu.hooks = {syms["sfc_resume"]: lambda c: (c.mem.sfc_resume(), setattr(c, "pc", c.rets))}

    fl = load_flasher()
    ufw = o.ufw.read_bytes() if o.ufw else b""
    bad_ufw = None
    if o.scenario == "retry":
        u = mi.Ufw(ufw)
        off, size = u.span("ota.bin")
        bad = bytearray(ufw)
        bad[off + 0x20 + 0x1000] ^= 0x01            # one bit inside the loader
        bad_ufw = bytes(bad)
    host = None
    uart = Uart(mem, lambda data: host.rx(data), o.echo)
    mem.uart = uart
    host = Host(fl, bad_ufw if bad_ufw else ufw, uart)
    sys_entry = None
    passed = {}
    if o.scenario == "pass":
        # keys up in a trial image: the replaced call must be made with the bootloader's r0
        # and stack, and the other firmware must go on right after its entry
        cpu.hooks[syms["base_boot_info_init"]] = lambda c: (
            passed.__setitem__("call", (c.R[0], c.sp)), setattr(c, "pc", c.rets))
        cpu.hooks[syms["base_resume"]] = lambda c: (_ for _ in ()).throw(Reset("system"))
    if o.scenario == "system":
        sys_entry = word(mem, 0x01E0C004)
        cpu.hooks[sys_entry] = lambda c: (_ for _ in ()).throw(Reset("system"))

    ended, err = "limit", None
    retried = False
    quiet_polls = 0
    import time
    t0 = time.time()

    def activity():
        return (uart.sent, uart.received, len(chip.ops), mem.spi_use, len(host.frames))

    seen, seen_at, told = activity(), 0, 0
    try:
        while cpu.steps < o.steps:
            for _ in range(2000):
                cpu.step()
            now = activity()
            if now != seen:
                seen, seen_at = now, cpu.steps
            elif cpu.steps - seen_at > o.stall and not (o.scenario == "ping" and host.pong):
                raise Fail(f"nothing on the UART or the flash for {o.stall} instructions")
            if cpu.steps - told >= 1_000_000:
                told = cpu.steps
                print(f"   .. {cpu.steps} instructions, in {func_at(funcs, cpu.pc)}, UART {uart.sent} out {uart.received} in, "
                      f"{len(chip.ops)} flash writes, host {host.s.phase} reads {host.s.reads}", flush=True)
            if uart.on and uart.r.get(Uart.RXCNT) and not uart.queue:
                if host.s.phase in ("listen", "ping") and not host.pong:
                    quiet_polls += 1
                    if quiet_polls >= 3:            # the flasher pings once a second until the pong
                        quiet_polls = 0
                        if host.pings >= 5:
                            raise Fail("five pings without a pong")
                        host.ping()
                elif o.scenario == "ping" and host.pong and host.s.phase == "app":
                    ended = "pong"
                    break
                elif host.s.phase == "done":
                    if o.scenario == "retry" and not retried:
                        print(f"   first file refused with result {host.results}: starting again with the good file", flush=True)
                        retried = True
                        host.start(ufw)
                    elif o.scenario == "same":
                        ended = "refused"
                        break
                    else:
                        raise Fail(f"the core ended the update with result {host.results}")
    except Reset as e:
        ended = "system" if e.args else "reset"
    except (Fail, RuntimeError) as e:
        ended, err = "error", str(e)
    dt = time.time() - t0

    print(f"{o.scenario}: ended by {ended} after {cpu.steps} instructions "
          f"({cpu.steps / max(dt, 1e-6) / 1000:.0f}k/s), pc {cpu.pc:#x} in {func_at(funcs, cpu.pc)}")
    if err:
        print("STOP:", err)
        last = []
        for pc in cpu.trace[-400:]:
            f = func_at(funcs, pc).split("+")[0]
            if not last or last[-1] != f:
                last.append(f)
        print("   last functions:", " > ".join(last[-24:]))
        print("   last pcs:", " ".join(f"{p:#x}" for p in cpu.trace[-12:]))
        print("   r0-r15:", " ".join(f"{r:x}" for r in cpu.R), f"sp {cpu.sp:x} rets {cpu.rets:x}")

    # ---- what happened
    clears = [s for s, op, addr, v in mem.p33_ops if op == "or" and addr == 0x80 and v == 0x40]
    gaps = [b - a for a, b in zip(clears, clears[1:])]
    state = {n: word(mem, syms[n]) for n in ("core_state", "core_update_state", "core_update_result",
                                             "core_last_result", "core_flash_status", "core_fault",
                                             "core_guard_refused") if n in syms}
    print("  ", " ".join(f"{k}={v:#x}" for k, v in state.items()))
    print(f"   watchdog: {len(clears)} clears, first at {clears[0] if clears else None}, largest gap "
          f"{max(gaps) if gaps else None} instructions")
    for step, port, pin, level in mem.pin_events[:12]:
        print(f"   pin P{port}{pin} -> {level} at {step}")
    print(f"   UART: {uart.sent} bytes out, {uart.received} in, BAUD register writes {uart.bauds}, "
          f"frames from the core: {len(host.frames)}, host reads {host.s.reads}, phase {host.s.phase}")
    kinds = {}
    for cmd, body in host.frames:
        kinds[cmd] = kinds.get(cmd, 0) + 1
    print(f"   frames by command: {kinds}; results {host.results}")
    print(f"   flash: {len(chip.ops)} writes/erases, status writes {[(c, b.hex()) for _, c, b in chip.sr_writes]}, "
          f"commands {{{', '.join(f'{k:#04x}: {v}' for k, v in sorted(chip.cmds.items()))}}}, "
          f"SR1 {chip.sr1:#04x} SR2 {chip.sr2:#04x}")
    lo, hi = vm.addr, vm.addr + vm.len
    outside = [(s, k, a, n) for s, k, a, n in chip.ops if a < lo or a + n > hi]
    if chip.ops:
        print(f"   flash writes span {min(a for _, _, a, _ in chip.ops):#x}..{max(a + n for _, _, a, n in chip.ops):#x} "
              f"(settings area {lo:#x}..{hi:#x})")
    changed = [k for k in range(0, mi.FLASH_SIZE, 0x100) if chip.mem[k:k + 0x100] != before[k:k + 0x100]]
    if changed:
        print(f"   flash pages changed: {len(changed)}, {changed[0]:#x}..{changed[-1] + 0x100:#x}")
    odd = sorted(p << 12 for p in mem.other)
    if odd:
        print("   memory touched outside RAM, flash and registers:", " ".join(f"{p:#x}" for p in odd[:16]))
    named = {SPI_CON, SPI_BUF, SPI_ADR, SPI_CNT, SFC_CON, P33_CON, P33_DAT, CACHE_CON, TICK_CON}
    others = sorted(w for w in mem.reg_writes if w not in named and not UT <= w < UT + 0x40
                    and not any(b <= w < b + 0x40 for b in PORTS))
    print("   other registers written:", " ".join(f"{w:#x}={mem.reg(w):#x}" for w in others))

    bad = []
    if err:
        bad.append(err)
    # a trial image first reads the keys (about 6,000 instructions) on the bootloader's stack
    first = 12_000 if o.trial else 200
    if o.scenario == "pass":
        if ended != "system" or passed.get("call") != (BOOT_ARG, BOOT_SP):
            bad.append(f"keys up: the other firmware was not entered as the bootloader would ({ended}, {passed})")
        if clears or mem.p33_ops or chip.ops or uart.sent or mem.spi_use or cpu.ssp is not None:
            bad.append("keys up: the trial touched the watchdog, the flash, the UART or a stack")
        ports = sorted({w for w in mem.reg_writes if any(b <= w < b + 0x40 for b in PORTS)})
        print("   port registers written:", " ".join(f"{w:#x}" for w in ports))
        if any(not (0x1E5000 <= w < 0x1E5040 or 0x1E5080 <= w < 0x1E50C0) for w in mem.reg_writes):
            bad.append("keys up: a register outside ports A and C was written")
        for b in bad:
            print("FAIL", b)
        print("PASS" if not bad else "FAILED")
        return 1 if bad else 0
    if not clears or clears[0] > first:
        bad.append(f"watchdog not cleared within {first} instructions of the entry")
    if not any(p == "B" and n == 10 and lv == 1 for _, p, n, lv in mem.pin_events):
        bad.append("PB10 power hold never driven high")
    if cpu.ssp is None or not 0x1000 <= cpu.ssp < 0x2BF00:
        bad.append("interrupt stack not set inside RAM")
    if outside:
        s, k, a, n = outside[0]
        bad.append(f"{len(outside)} flash writes outside the settings area, first {k} at {a:#x}+{n:#x}")
    if any(not lo <= k < hi for k in changed):
        bad.append("flash contents changed outside the settings area")
    if state.get("core_fault") or state.get("core_guard_refused"):
        bad.append("the core flagged a fault or its write guard refused a write")
    if o.wp == "same" and chip.sr_writes:
        bad.append("status registers written although they already matched the record")
    if o.wp == "differ" and (chip.sr1 & 0x7C, chip.sr2 & 0x40) != (sr_want[0] & 0x7C, sr_want[1] & 0x40):
        bad.append("status registers not brought to the write-protect record's values")
    if o.wp == "blank" and chip.sr_writes:
        bad.append("status registers written without a write-protect record")

    if o.scenario == "system":
        if ended != "system":
            bad.append("the core did not reach the system image's entry")
        elif cpu.R[0] != syms["boot_info"]:
            bad.append(f"r0 at the system entry is {cpu.R[0]:#x}, not boot_info")
        if state["core_state"] != 2:
            bad.append("core_state is not 2 (system)")
        if chip.ops or uart.sent or mem.spi_use:
            bad.append("the core used the flash or the UART before starting the system")
    elif o.scenario == "ping":
        if ended != "pong":
            bad.append("no pong: the core did not answer in update mode")
        if state["core_state"] != 3:
            bad.append("core_state is not 3 (update mode)")
        if chip.ops:
            bad.append("flash written before any update")
    elif o.scenario == "same":
        if ended != "refused" or host.results != [0x97]:
            bad.append(f"expected the update to be refused with 0x97, got {ended} {host.results}")
        if chip.ops:
            bad.append("flash written although the update was refused")
    else:
        bad += check_update(o, ended, cpu, mem, syms, chip, host, uart, ufw, vm, state)
        if o.scenario == "retry":
            if not retried:
                bad.append("the bad file was not refused")
            elif not host.results or host.results[0] == 0:
                bad.append("the bad file did not end in an error result")
    for b in bad:
        print("FAIL", b)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


def check_update(o, ended, cpu, mem, syms, chip, host, uart, ufw, vm, state):
    bad = []
    u = mi.Ufw(ufw)
    lent, ldata = mi.loader(u.blob("ota.bin"))
    if ended != "reset":
        bad.append("the update did not end in the P33 soft reset")
        return bad
    if state["core_state"] != 3 or state["core_update_state"] != 0x600D:
        bad.append("state variables are not those of a finished hand-over")
    if host.s.phase != "app" or host.s.reads == 0 or host.s.result is not None:
        bad.append(f"flasher session ended in phase {host.s.phase} with result {host.s.result}")
    if uart.bauds and uart.bauds[-1] != 48_000_000 // 9600 // 4 - 1:
        bad.append(f"UART divider left at {uart.bauds[-1]}")
    rec = mem.read(UPDATA_PARM_AT, 112)
    crc, typ, result, magic = struct.unpack_from("<HHHH", rec)
    tx, rx, baud, timeout = struct.unpack_from("<IIII", rec, 40)
    ota_addr, ext_len, ext_crc = struct.unpack_from("<IHH", rec, 72)
    print(f"   record in RAM: {rec[:80].hex()}")
    print(f"   record: type {typ:#x} result {result:#x} magic {magic:#x} pins {tx}/{rx} baud {baud} "
          f"ota_addr {ota_addr:#x} ext {ext_len}")
    if mi.crc16(rec[2:80]) != crc or not crc:
        bad.append("hand-over record checksum")
    if (typ, result, magic) != (0x5A04, 0x5A01, 0x5441):
        bad.append("hand-over record type, result or magic")
    if (tx, rx, baud, timeout) != (61, 62, 9600, 0):
        bad.append("hand-over record cable parameters")
    if rec[80:] != bytes(32) or ext_len or ext_crc:
        bad.append("hand-over record carries extra arguments (stock carries none)")
    lo, hi = vm.addr, vm.addr + vm.len
    if not lo <= ota_addr < hi:
        bad.append(f"ota_addr {ota_addr:#x} is outside the settings area")
        return bad
    head = mi.Entry(chip.mem[ota_addr:ota_addr + 32])
    stored = bytes(chip.mem[ota_addr + 32:ota_addr + 32 + lent.len])
    print(f"   loader head in flash at {ota_addr:#x}: {bytes(chip.mem[ota_addr:ota_addr + 32]).hex()}")
    print(f"   loader head: {head}")
    if stored != ldata:
        bad.append("the stored loader differs from uart_user.bin in the .ufw")
    if mi.crc16(stored) != lent.data_crc:
        bad.append("the stored loader's checksum")
    if head.len != lent.len + 32 and head.len != lent.len:
        bad.append(f"loader head length {head.len:#x}")
    # the copy of the record in flash: found by content, it must exist inside the settings area
    at = bytes(chip.mem).find(rec[:80], lo, hi)
    print(f"   record copy in flash at {at:#x}" if at >= 0 else "   record copy in flash: not found")
    if at < 0:
        bad.append("no copy of the hand-over record in the settings area")
    bad += bootloader_view(chip.mem, rec[:80], ota_addr)
    return bad


def lz4_linked(src, out):
    """One LZ4 block whose matches may reach back into the blocks before it."""
    i, start = 0, len(out)
    while i < len(src):
        token = src[i]
        i += 1
        n = token >> 4
        if n == 15:
            while True:
                n += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        out += src[i:i + n]
        i += n
        if i >= len(src):
            break
        back = src[i] | src[i + 1] << 8
        i += 2
        if not 0 < back <= len(out):
            raise ValueError("match offset outside the unpacked data")
        n = token & 15
        if n == 15:
            while True:
                n += src[i]
                i += 1
                if src[i - 1] != 255:
                    break
        for _ in range(n + 4):
            out.append(out[-back])
    return len(out) - start


def bootloader_view(flash, rec, ota_addr):
    """What the bootloader does after the reset, restated from a reading of JieLi's uboot.boot
    (fw-AC63_BT_SDK cpu/br23/tools, the same code as the bootloader in the public Mini image
    but for a three-byte build stamp). It takes the record from RAM if its checksum holds and
    the type is not zero; else it looks for the record in flash, 256 bytes below each 4 KB
    boundary from the end of the chip downward (magic 0x5441 and the checksum). It then reads
    the 32-byte head at ota_addr (length not zero), checks the checksum of the loader's own
    head behind it and unpacks the loader, LZ4 blocks of at most 4 KB, into RAM."""
    bad = []
    found = None
    at = len(flash) - 4096
    while at > 4096:
        r = bytes(flash[at - 256:at - 256 + 80])
        if struct.unpack_from("<H", r, 6)[0] == 0x5441 and mi.crc16(r[2:80]) == struct.unpack_from("<H", r)[0]:
            found = at - 256
            break
        at -= 4096
    if found is None:
        bad.append("the bootloader's scan of the flash would not find the hand-over record")
    elif bytes(flash[found:found + 80]) != rec:
        bad.append(f"the first record the bootloader's scan meets, at {found:#x}, is not this update's")
    else:
        print(f"   bootloader view: its flash scan finds the record at {found:#x}")
    head = mi.Entry(flash[ota_addr:ota_addr + 32])
    if not head.len or head.addr != ota_addr:
        bad.append(f"loader head: address {head.addr:#x}, length {head.len:#x}")
    inner = bytes(flash[ota_addr + 32:ota_addr + 64])
    if mi.crc16(inner[2:]) != struct.unpack_from("<H", inner)[0]:
        bad.append("the loader's own head fails its checksum")
        return bad
    data_crc, size, load = struct.unpack_from("<HII", inner, 2)
    at, end, code = ota_addr + 64, ota_addr + head.len, bytearray()
    try:
        while at + 8 <= end:
            packed, plain = struct.unpack_from("<II", flash, at)
            if packed > 4096 or not plain:
                break
            if lz4_linked(bytes(flash[at + 8:at + 8 + packed]), code) != plain:
                raise ValueError("a block unpacks to another size than it states")
            at += 8 + packed
    except (ValueError, IndexError) as e:
        bad.append(f"the stored loader does not unpack: {e}")
        return bad
    if len(code) != size or mi.crc16(bytes(code)) != data_crc or at != end:
        bad.append(f"the unpacked loader: {len(code)} bytes of {size}, checksum {mi.crc16(bytes(code)):#x} "
                   f"against {data_crc:#x}, {end - at} bytes left over")
    else:
        print(f"   bootloader view: the loader unpacks to {size} bytes for {load:#x}, checksum {data_crc:#x} holds")
    return bad


if __name__ == "__main__":
    sys.exit(main())
