#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Run a BLOWFANG system image for the Mini in the pi32v2-isa simulator, from the bootloader's
hand-off on: a trial image with the system behind its core, the cable loader's success record
in RAM, no key held.

    python3 emu_system.py --isa PATH/TO/pi32v2-isa --core-elf core.elf --elf system.elf \
        --flash trial-with-system.flash [--panel radio|both|none] [--rf ok|absent] [--short] [--echo]

What must happen: the trial's entry sees the record and enters the core; the core finds the
system image valid and starts it; the system reads the RF chip's ID, draws its screen, reads
the display's ID back, and says one report line on the cable. The run then presses keys (one
of the matrix, one direct key, both PTTs, two keys at once), asks for the report with "BFID",
asks for the screen with "BFSG" while a key is held (the lines it says, decoded with
tools/screen_grab.py, must be the panel model's glass pixel for pixel), turns the
power knob off and on, and sends "BFUP": the system must answer, leave the request record and
reset the chip. The reset is then followed with the same RAM: the trial's entry must take the
request, and the core must come up in update mode and answer the flasher's ping.

The board models added to the core's harness (core/emu_core.py, which this file uses) are
written from the same facts as the system image: the RF chip's three-wire bus (PC1, PA10,
PC0), the key matrix (columns PA6..PA9, rows PC2..PC5), and the panel's answer to a read of
its ID with the pins worked by hand. --panel says where that answer shows: on PB1 only (the
line the panel is written through), on PB1 and PB2, or nowhere. They check the image against
our reading of the board; the radio has the last word. Time is not modelled."""
import argparse
import struct
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent / "core"))
sys.path.insert(0, str(HERE.parents[2] / "tools"))
import screen_grab  # noqa: E402  (tools/screen_grab.py: the shared screen-grab lines, decoded)
import emu_core as ec  # noqa: E402
from emu_core import Fail, Reset, GO_ON, mi  # noqa: E402

RF_REGS = {0x00: 0x4829, 0x30: 0xBFF1}    # 0x30 as a radio that ran N39 before showed it
PANEL_ID = 0x83760F                 # what this radio's panel answers to command 0x04 (2026-12-06; the
                                    # UV-21's ST7735S says 7C 89 F0, the same with every bit turned over)


class RfChip:
    """The RF chip's bus: chip select low, eight address bits taken on the clock's rising edge
    (bit 7 set = read), then sixteen data bits; a read's bits change on the falling edge."""

    def __init__(self, mem, present):
        self.mem, self.present = mem, present
        self.frames = []
        self.n = None

    def release(self):
        self.mem.low_inputs.discard(("C", 0))
        self.mem.high_inputs.discard(("C", 0))

    def pin(self, name, pin, level, step):
        if (name, pin) == ("C", 1):
            if level == 0:
                self.n, self.addr, self.val, self.left = 0, 0, 0, 0
            elif self.n is not None:
                if self.n != 24:
                    raise Fail(f"RF bus: chip select let go after {self.n} clocks")
                self.frames.append((self.addr, self.val))
                self.n = None
                self.release()
            return
        if (name, pin) != ("A", 10) or self.n is None or level is None:
            return
        data = self.mem.driven.get(("C", 0))
        if level == 1:
            self.n += 1
            if self.n <= 8:
                if data is None:
                    raise Fail("RF bus: an address bit with the data line not driven")
                self.addr = (self.addr << 1) | data
                if self.n == 8 and self.addr & 0x80:
                    self.val = RF_REGS.get(self.addr & 0x7F, 0)
                    self.shift, self.left = self.val, 16
            elif self.addr & 0x80:
                if data is not None:
                    raise Fail("RF bus: the data line is driven while the chip answers")
            else:
                if data is None:
                    raise Fail("RF bus: a data bit with the data line not driven")
                self.val = ((self.val << 1) | data) & 0xFFFF
        elif self.left and self.present:
            self.release()
            (self.mem.high_inputs if self.shift & 0x8000 else self.mem.low_inputs).add(("C", 0))
            self.shift = (self.shift << 1) & 0xFFFF
            self.left -= 1


def panel_stream(cmd, lcd=None):
    """What the panel sends after a read command: (idle bits, data bits), as the radio showed
    it through SPI1 (system images 1 and 2, 2026-12-06). "Read ID": one idle bit, 24 bits. The
    one-byte reads: no idle bit, and what was written comes back as written. "Read memory": nine
    idle bits, then three bytes a pixel, red, green, blue, each colour's six bits in a byte's top
    bits; red's and blue's sixth bit is green's lowest (F800 reads F8 00 00, 07E0 reads 04 FC
    04, 001F reads 00 00 F8), and the read goes round inside the window. `lcd` is the panel
    model, for what was written into it."""
    def said(c, default):
        for v, args in reversed(lcd.cmds if lcd else []):
            if v == c and args:
                return args[0]
        return default

    def bits(value, n):
        return [(value >> (n - 1 - k)) & 1 for k in range(n)]

    if cmd == 0x04:
        return 1, bits(PANEL_ID, 24)
    if cmd == 0xDA:
        return 0, bits(PANEL_ID >> 16, 8)
    if cmd == 0x0B:
        return 0, bits(said(0x36, 0xA8), 8)
    if cmd == 0x0C:
        return 0, bits(said(0x3A, 0x05), 8)
    if cmd == 0x0A:
        return 0, bits(0x9C, 8)                 # booster on, sleep out, normal mode, display on
    if cmd == 0x2E:
        out = []
        if lcd:
            x0, x1, y0, y1 = lcd.win
            pixels = [lcd.fb.get((x, y)) for y in range(y0, y1 + 1) for x in range(x0, x1 + 1)]
        else:
            pixels = PROBE_PIXELS
        for px in pixels * 2:                   # round the window again
            if px is None:
                raise Fail("read memory: a pixel that was never written")
            r, g, b = px >> 11, (px >> 5) & 0x3F, px & 0x1F
            for six in ((r << 1) | (g & 1), g, (b << 1) | (g & 1)):
                out += bits(six << 2, 8)
        return 9, out
    raise Fail(f"panel: read command {cmd:#04x} is not one the model knows")


PROBE_PIXELS = [0xF800, 0x07E0, 0x001F]     # what the image writes before it reads memory back
RADIO_SAID = {0x04: "41BB07FF", 0x0B: "A8FF", 0x0C: "05FF", 0x0A: "9CFF", 0x2E: "007C0000027E0200007C7C"}


def spi_answer(cmd, nbytes, wiring, two_lines, lcd=None):
    """The bytes SPI1 clocks in after `cmd`: the idle bits read 0, then the data, then ones.
    On two data lines SPI1 clocks in what its input pin PB2 sees: ones on the radio, the same
    answer on a board ("both") where the panel's line reaches PB2 as well. "none" answers
    nothing."""
    if wiring == "none" or (two_lines and wiring != "both"):
        return [0xFF] * nbytes
    idle, data = panel_stream(cmd, lcd)
    stream = ([0] * idle + data + [1] * (8 * nbytes))[:8 * nbytes]
    return [int("".join(map(str, stream[k:k + 8])), 2) for k in range(0, len(stream), 8)]


class PanelRead:
    """The panel's answers to a read.

    By hand, SPI1 switched off: a command byte on PB1, taken on PB0's rising edge with the
    data/command line low; then the panel drives its data line from the next falling edge on.
    The radio gives no answer to that (wiring "radio", and "none"), for a reason not known; a
    board "both" answers on PB1 and PB2, and its input register shows its outputs.

    Through SPI1 switched to receive (emu_core's spi1_read): spi_answer() above, a byte at a
    time."""
    HAND = (0x04, 0xDA)

    def __init__(self, mem, wiring):
        self.mem, self.wiring = mem, wiring
        self.pins = [("B", 1), ("B", 2)] if wiring == "both" else []
        mem.in_shows_outputs = wiring == "both"
        self.reads = []
        self.n = None
        self.spi_at, self.spi_left, self.spi_reads = None, [], []

    def release(self):
        for p in (("B", 1), ("B", 2)):
            self.mem.low_inputs.discard(p)
            self.mem.high_inputs.discard(p)

    def pin(self, name, pin, level, step):
        if name != "B":
            return
        mem = self.mem
        if pin == 5:
            if level == 0 and not mem.reg(ec.SPI1_CON) & 1:
                self.n, self.cmd, self.bits, self.clocks = 0, 0, [], 0
            elif level != 0 and self.n is not None:
                if self.n:                      # (selected and let go without a clock: the pin test)
                    self.reads.append((self.cmd, self.clocks))
                self.n = None
                self.release()
            return
        if pin != 0 or self.n is None or level is None:
            return
        if mem.reg(ec.SPI1_CON) & 1:
            raise Fail("the display's clock pin worked by hand while SPI1 is on")
        data = mem.driven.get(("B", 1))
        if level == 1:
            self.n += 1
            if self.n <= 8:
                if data is None:
                    raise Fail("panel: a command bit with PB1 not driven")
                self.cmd = (self.cmd << 1) | data
                if self.n == 8:
                    if (mem.rtc[ec.R3_PR_OUT] >> 1) & 1:
                        raise Fail("panel: the command byte was sent with the data/command line high")
                    if self.cmd not in self.HAND:
                        raise Fail(f"panel: command {self.cmd:#04x} sent by hand, only ID reads are expected")
                    idle, data = panel_stream(self.cmd)
                    self.bits = [0] * idle + data
            else:
                self.clocks += 1
        elif self.n >= 8 and self.bits:
            if data is not None:
                raise Fail("panel: PB1 is still driven when the panel starts to answer")
            self.release()
            bit = self.bits.pop(0)
            for p in self.pins:
                (mem.high_inputs if bit else mem.low_inputs).add(p)

    def spi_read(self, con):
        """a byte for SPI1 in receive, after the last command the display code's way"""
        mem = self.mem
        two = bool(con & 0x8)
        how = "two lines" if two else ("one line" if con & 0x10 else "other edge")
        if mem.driven.get(("B", 5)) != 0:
            raise Fail("SPI1 receives with the panel unselected")
        if not (mem.rtc[ec.R3_PR_OUT] >> 1) & 1:
            raise Fail("SPI1 receives with the data/command line low")
        if self.spi_at != len(mem.lcd.cmds):
            self.spi_at = len(mem.lcd.cmds)
            self.spi_left = spi_answer(mem.lcd.cmd, 400 if mem.lcd.cmd == 0x2E else 16, self.wiring, two, mem.lcd)
            self.spi_reads.append([mem.lcd.cmd, 0, how])
        elif self.spi_reads[-1][2] != how:
            raise Fail("SPI1's receive set-up changed in the middle of a read")
        self.spi_reads[-1][1] += 1
        return self.spi_left.pop(0) if self.spi_left else 0xFF


def screen_text(lcd):
    rows, problem = lcd.half_art()
    if problem:
        raise Fail("screen: " + problem)
    return "\n".join(rows) + "\n"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--isa", required=True, type=Path)
    ap.add_argument("--core-elf", required=True, type=Path, help="the trial core (build/core-trial/core.elf)")
    ap.add_argument("--elf", required=True, type=Path, help="the system image (build/system-trial/system.elf)")
    ap.add_argument("--flash", required=True, type=Path, help="mini_image.py trial ... --stamp 1, with the system joined")
    ap.add_argument("--panel", choices=["radio", "both", "none"], default="radio",
                    help="radio: as measured on the radio; both: a board whose panel answers every read, on PB1 and "
                         "PB2; none: nothing answers")
    ap.add_argument("--rf", choices=["ok", "absent"], default="ok")
    ap.add_argument("--short", action="store_true", help="the first report, then straight to BFUP")
    ap.add_argument("--echo", action="store_true", help="the cable brings the radio's own bytes back to it")
    ap.add_argument("--screens", type=Path, default=HERE / "screens")
    ap.add_argument("--screens-out", type=Path, help="write the screens seen instead of comparing")
    ap.add_argument("--chip-key", type=lambda x: int(x, 0), default=mi.CHIP_KEY)
    ap.add_argument("--steps", type=int, default=120_000_000)
    ap.add_argument("--stall", type=int, default=20_000_000)
    o = ap.parse_args()
    o.sfc_mode, o.cs_pa13, o.held, o.slow = 0, False, False, False
    sys.path.insert(0, str(o.isa / "tools" / "llvm"))
    import sim
    from pi32v2isa.oracle import read_exec

    image = bytearray(o.flash.read_bytes())
    before = bytes(image)
    chip = ec.FlashChip(image, 0x28, 0x40)
    cpu = ec.make_machine(sim, chip, o)
    mem = cpu.mem
    core_exe = read_exec(o.core_elf.read_bytes())
    mem.loading = True
    core = cpu.load_elf(o.core_elf.read_bytes())
    mem.loading = False
    sys_exe = read_exec(o.elf.read_bytes())
    syssym = {n: v for n, v, *_ in sys_exe["symbols"] if n}
    funcs = sorted((v, s, n) for exe in (core_exe, sys_exe) for n, v, s, b, t, *_ in exe["symbols"] if t == 2 and n)
    if ec.coverage(cpu, sim, core_exe) or ec.coverage(cpu, sim, sys_exe):
        print("FAILED: instructions without a model")
        return 1

    rf = RfChip(mem, o.rf == "ok")
    panel = PanelRead(mem, o.panel)
    mem.on_pin = lambda *a: (rf.pin(*a), panel.pin(*a))
    mem.spi1_read = panel.spi_read

    def boot(result):
        """the bootloader's hand-off after a restart that left `result` in the record"""
        head = mi.enc(bytes(chip.mem[mi.BIN_AT:mi.BIN_AT + 32]), 0xFFFF)
        mem.write(ec.BOOT_HEAD, head)
        mem.write(ec.BOOT_ARG, struct.pack("<IIIHH8s", ec.BOOT_HEAD, mi.SFC_BASE, ec.MAPPED, o.chip_key, 0x1234,
                                           bytes(range(0xB0, 0xB8))))
        cpu.R[0], cpu.sp, cpu.pc, cpu.ssp = ec.BOOT_ARG, ec.BOOT_SP, mi.ENTRY, None

    rec = bytearray(80)
    struct.pack_into("<HH", rec, 4, 0x5A02, 0x5A04)
    struct.pack_into("<H", rec, 0, mi.crc16(bytes(rec[2:])))
    mem.write(ec.UPDATA_PARM_AT, bytes(rec))
    boot(0x5A02)

    seen = {}
    sys_entry = ec.word(mem, core["trial_base"] + 0xC004)
    if sys_entry != syssym["_start"]:
        print(f"FAILED: the image's entry {sys_entry:#x} is not the system ELF's _start: wrong --flash or --elf")
        return 1
    cpu.hooks = {
        core["sfc_resume"]: lambda c: (c.mem.sfc_resume(), setattr(c, "pc", c.rets)),
        core["lcd_wait"]: lambda c: (mem.lcd.wait(c.R[0]), c.R.__setitem__(0, min(c.R[0], 1)), GO_ON)[2],
        syssym["lcd_wait"]: lambda c: (mem.lcd.wait(c.R[0]), c.R.__setitem__(0, min(c.R[0], 1)), GO_ON)[2],
        core["_start"]: lambda c: (seen.setdefault("core", []).append(mem.read(ec.UPDATA_PARM_AT, 8)), GO_ON)[1],
        sys_entry: lambda c: (seen.__setitem__("entry", (c.R[0], c.steps, len(chip.ops), mem.spi_use,
                                                         ec.word(mem, core["core_state"]))), GO_ON)[1],
    }

    out = bytearray()
    lines, grabbed, glass = [], [], {}

    def on_tx(data):
        out.extend(data)
        while b"\r\n" in out:
            line, _, rest = bytes(out).partition(b"\r\n")
            del out[:len(line) + 2]
            text = line.decode("ascii", "replace")
            if text.startswith("scr "):
                grabbed.append(text)            # the screen grab's lines: checked as a whole below
                continue
            lines.append(text)
            print(f"   radio: {lines[-1]}   (at {cpu.steps})", flush=True)

    uart = ec.Uart(mem, on_tx, o.echo)
    mem.uart = uart
    bad, shots = [], {}

    def shot(name):
        try:
            shots[name] = screen_text(mem.lcd)
        except Fail as e:
            bad.append(f"{name}: {e}")

    def report(key, ptt):
        ones = o.panel != "both"
        lcd1 = lcd2 = 0x1FFFFFF if ones else PANEL_ID
        id1 = 0xFF if ones else PANEL_ID >> 16

        def got(cmd, n, two=False):
            return "".join(f"{b:02X}" for b in spi_answer(cmd, n, o.panel, two))

        r0, r30 = (RF_REGS[0], RF_REGS[0x30]) if o.rf == "ok" else (0xFFFF, 0xFFFF)
        return (f"BFSY 3 rf={r0:04X} r30={r30:04X} lcd1={lcd1:07X} lcd2={lcd2:07X} id1={id1:02X} spi={got(0x04, 4)} "
                f"spr={got(0x04, 4)} bid={got(0x04, 4, True)} mad={got(0x0B, 2)} col={got(0x0C, 2)} pm={got(0x0A, 2)} "
                f"px={got(0x2E, 11)} loop={'2A' if ones else '3F'} key={key:02X} ptt={ptt} lcdfault=0")

    for cmd, said in RADIO_SAID.items():
        if bytes(spi_answer(cmd, len(said) // 2, "radio", False)).hex().upper() != said:
            print(f"FAILED: the model's answer to read command {cmd:#04x} is not what the radio said ({said})")
            return 1

    hold = lambda: [lv for _, p, n, lv in mem.pin_events if (p, n) == ("B", 10)]  # noqa: E731
    # the run: (what to do, the line that must come next) or (what to do, a test of the pins)
    script = [(None, report(0xFF, 0), "boot")]
    if not o.short:
        script += [
            (lambda: mem.keys.add((2, 1)), report(0x21, 0), "key"),
            (lambda: (mem.keys.clear(), mem.low_inputs.add(("C", 5))), report(0xD3, 0), None),
            (lambda: (mem.low_inputs.discard(("C", 5)), mem.low_inputs.update({("A", 4), ("A", 12)})),
             report(0xFF, 3), "ptt"),
            (lambda: (mem.low_inputs.discard(("A", 4)), mem.low_inputs.discard(("A", 12)),
                      mem.keys.update({(0, 0), (3, 2)})), report(0xFE, 0), "many"),
            (lambda: mem.keys.clear(), report(0xFF, 0), None),
            (lambda: uart.queue.extend(b"\x70BFID\r\n"), report(0xFF, 0), None),
            # the screen, asked for with a key held: what the panel holds must come back, pixel for pixel
            (lambda: mem.keys.add((0, 3)), report(0x03, 0), None),
            (lambda: (glass.update(mem.lcd.fb), uart.queue.extend(b"BFSG\r\n")),
             lambda: bool(grabbed) and grabbed[-1].startswith("scr e "), None),
            (lambda: mem.keys.clear(), report(0xFF, 0), None),
            (lambda: mem.low_inputs.discard(("B", 11)), lambda: hold()[-1:] == [0], None),
            (lambda: mem.low_inputs.add(("B", 11)), lambda: hold()[-1:] == [1], None),
        ]
    script += [(lambda: uart.queue.extend(b"BFUP"), "BFSY 3 restart", None)]

    ended, err = "limit", None
    stage, said, since = 0, 0, 0
    try:
        while cpu.steps < o.steps:
            for _ in range(2000):
                cpu.step()
            act, want, name = script[stage] if stage < len(script) else (None, None, None)
            if want is None:
                if cpu.steps - since > o.stall:
                    raise Fail("no reset after the restart line")
                continue
            if callable(want):
                done = want()
            else:
                done = len(lines) > said
                if done and lines[said] != want:
                    raise Fail(f"stage {stage}: the radio said {lines[said]!r}, expected {want!r}")
                said += done
            if done:
                if name:
                    shot(name)
                stage += 1
                since = cpu.steps
                if stage < len(script) and script[stage][0]:
                    script[stage][0]()
            elif cpu.steps - since > o.stall:
                raise Fail(f"stage {stage}: nothing for {o.stall} instructions (waiting for {want!r})")
    except Reset as e:
        ended = "reset" if not e.args else "?"
    except (Fail, RuntimeError) as e:
        ended, err = "error", str(e)

    print(f"system: ended by {ended} after {cpu.steps} instructions, pc {cpu.pc:#x} in {ec.func_at(funcs, cpu.pc)}")
    if err:
        print("STOP:", err)
        last = []
        for pc in cpu.trace[-400:]:
            f = ec.func_at(funcs, pc).split("+")[0]
            if not last or last[-1] != f:
                last.append(f)
        print("   last functions:", " > ".join(last[-24:]))
        bad.append(err)

    # ---- the system's run
    clears = [s for s, op, addr, v in mem.p33_ops if op == "or" and addr == 0x80 and v == 0x40]
    gaps = [b - a for a, b in zip(clears, clears[1:])]
    lcd = mem.lcd
    lit = [s for s, p, n, lv in mem.pin_events if (p, n, lv) == ("B", 7, 1)]
    print(f"   entry: {seen.get('entry')}, core entries {[r.hex() for r in seen.get('core', [])]}")
    worst = max(range(len(gaps)), key=gaps.__getitem__) if gaps else None
    print(f"   watchdog: {len(clears)} clears, largest gap {max(gaps) if gaps else None} instructions"
          + (f" (from {clears[worst]})" if gaps else ""))
    print(f"   RF bus frames: {[(hex(a), hex(v)) for a, v in rf.frames]}; panel reads by hand: {panel.reads}, "
          f"through SPI1: {panel.spi_reads[:7]} and {len(panel.spi_reads) - 7} more")
    print(f"   display: {mem.spi1_bytes} bytes on SPI1, {lcd.pixels} pixels, display first on at {lcd.first_on_step}, "
          f"backlight at {lit[:1]}, problems {lcd.problems}, stray {lcd.stray}")
    print(f"   UART: {uart.sent} bytes out, {uart.received} in, BAUD writes {uart.bauds}; PB10 {hold()}")
    named = {ec.P33_CON, ec.P33_DAT, ec.SPI1_CON, ec.SPI1_BAUD, ec.SPI1_BUF, ec.PORT_FLAG}
    others = sorted(w for w in mem.reg_writes if w not in named and not ec.UT <= w < ec.UT + 0x40
                    and not any(b <= w < b + 0x40 for b in ec.PORTS))
    print("   other registers written:", " ".join(f"{w:#x}={mem.reg(w):#x}" for w in others))
    got = seen.get("entry")
    if not got:
        bad.append("the core did not start the system image")
    else:
        if got[0] != core["boot_info"] or got[4] != 2:
            bad.append(f"at the system's entry r0 is {got[0]:#x} and core_state {got[4]}, not boot_info and 2")
        if got[2] or got[3]:
            bad.append("the core used the flash before it started the system")
    if len(seen.get("core", [])) != 1 or seen["core"][0][6:8] != b"\x01\xbf":
        bad.append("the core was not entered once, with the reason 'updated' in the record")
    if ended != "reset" and not err:
        bad.append(f"the run ended by {ended}, not by the system's reset")
    if chip.ops or mem.spi_use or bytes(chip.mem) != before:
        bad.append("the system touched the internal flash")
    if rf.frames != [(0x80, RF_REGS[0]), (0xB0, RF_REGS[0x30])]:
        bad.append("the RF chip was not read exactly twice (registers 0 and 0x30), or was written")
    spi_want = [[0x04, 4, "one line"], [0x04, 4, "other edge"], [0x04, 4, "two lines"], [0x0B, 2, "one line"],
                [0x0C, 2, "one line"], [0x0A, 2, "one line"], [0x2E, 11, "one line"]]
    rows_read = [] if o.short else [[0x2E, 386, "one line"]] * 128      # the screen grab: a read a row
    if panel.reads != [(0x04, 25), (0xDA, 8)] or panel.spi_reads != spi_want + rows_read:
        bad.append(f"the panel was not read by hand (0x04, 25 clocks; 0xDA, 8) and then through SPI1 as planned: "
                   f"{panel.reads} {panel.spi_reads[:10]} ({len(panel.spi_reads)} reads)")
    if [mem.lcd.fb.get((32 + k, 0)) for k in range(3)] != [0, 0, 0]:
        bad.append("the three probe pixels were not drawn over by the screen that follows")
    if not o.short and not err:
        try:
            w, h, fmt, px = screen_grab.grab("\n".join(grabbed))
            size = sum(len(x) + 2 for x in grabbed)
            print(f"   screen grab: {len(grabbed)} lines, {size} characters on the cable, {w} x {h}, format {fmt}")
            want_px = {y: [glass.get((32 + x, y)) for x in range(128)] for y in range(128)}
            if (w, h, fmt) != (128, 128, 1):
                bad.append(f"the screen grab says {w} x {h}, format {fmt}")
            elif o.panel == "none":
                pass                            # nothing answers: whatever it read, it said it whole
            elif px != want_px:
                rows = [y for y in range(128) if px[y] != want_px[y]]
                bad.append(f"the screen grab differs from the panel in rows {rows[:8]}")
            elif len({v for r in px.values() for v in r}) != 2:
                bad.append("the grabbed screen is not text in two colours")
        except screen_grab.Bad as e:
            bad.append(f"the screen grab: {e}")
    if lcd.problems or lcd.stray:
        bad.append(f"display: {lcd.problems or 'bytes with the panel unselected'}")
    if not lit or lcd.first_on_step is None or lit[0] < lcd.first_on_step:
        bad.append("the backlight came on before the display did")
    for port, pin, what in (("B", 8, "audio power"), ("B", 9, "speaker amplifier")):
        if [lv for _, p, n, lv in mem.pin_events if (p, n) == (port, pin)] != [0]:
            bad.append(f"P{port}{pin} ({what}) was not driven low and left there")
    if any((p, n) == ("C", 7) for _, p, n, lv in mem.pin_events):
        bad.append("PC7 (the RF band switch) was driven")
    if hold() != ([1] if o.short else [1, 0, 1]):
        bad.append(f"PB10 went {hold()}: not held, and let go only while the knob was off")
    # the longest stretch is one 2 KB piece of the core's checksum over the system image, about
    # 57 instructions a byte. (Up to image 2 the core took the whole image in one piece: 392,000
    # instructions for image 2, 477,000 for image 3, and growing with every image.)
    if not gaps or max(gaps) > 250_000:
        bad.append("the watchdog went unfed for more than 250,000 instructions")
    if len(uart.bauds) != 1:
        bad.append("the cable's baud rate was set more than once")
    left = mem.read(ec.UPDATA_PARM_AT, 80)
    want_rec = bytearray(80)
    struct.pack_into("<HH", want_rec, 4, 0x5AB1, 0x5A04)
    struct.pack_into("<H", want_rec, 0, mi.crc16(bytes(want_rec[2:])))
    print(f"   record after the reset: {left[:8].hex()}")
    if left != bytes(want_rec):
        bad.append("the request record is not as the core expects it")

    names = {"boot": "sys3-boot", "key": "sys3-key", "ptt": "sys3-ptt", "many": "sys3-many"}
    if o.panel == "radio" and o.rf == "ok":
        for k, text in shots.items():
            f = (o.screens_out or o.screens) / (names[k] + ".txt")
            if o.screens_out:
                o.screens_out.mkdir(parents=True, exist_ok=True)
                f.write_text(text)
            elif not f.exists() or f.read_text() != text:
                bad.append(f"the screen at '{k}' is not {f.name}")
        if not o.short and set(shots) != set(names) and not err:
            bad.append("not every screen was seen")

    # ---- after the reset: the same RAM, every register fresh
    if not bad:
        mem.power_on()
        mem.on_pin = None
        fl = ec.load_flasher()
        host = None
        uart = ec.Uart(mem, lambda data: host.rx(data), False)
        mem.uart = uart
        host = ec.Host(fl, b"", uart)
        seen.clear()
        boot(0x5AB1)
        start, quiet, ended = cpu.steps, 0, "limit"
        try:
            while cpu.steps - start < 6_000_000:
                for _ in range(2000):
                    cpu.step()
                if uart.on and uart.r.get(ec.Uart.RXCNT) and not uart.queue:
                    if host.pong and host.s.phase == "app":
                        ended = "pong"
                        break
                    quiet += 1
                    if quiet >= 3:
                        quiet = 0
                        if host.pings >= 5:
                            raise Fail("five pings without a pong")
                        host.ping()
        except Reset:
            ended = "reset"
        except (Fail, RuntimeError) as e:
            ended = "error"
            bad.append(str(e))
        state = {n: ec.word(mem, core[n]) for n in ("core_state", "core_entry_reason", "core_last_result")}
        print(f"restart: ended by {ended} after {cpu.steps - start} instructions; "
              + " ".join(f"{k}={v:#x}" for k, v in state.items())
              + f"; core entries {[r.hex() for r in seen.get('core', [])]}, system entered: {'entry' in seen}")
        if ended != "pong" or state["core_state"] != 3 or state["core_entry_reason"] != 2:
            bad.append("after the request the core did not come up in update mode and answer the ping")
        if "entry" in seen:
            bad.append("after the request the system was started again")
        if len(seen.get("core", [])) != 1 or seen["core"][0][6:8] != b"\x02\xbf":
            bad.append("the core was not entered once, with the reason 'request' in the record")
        try:
            if screen_text(mem.lcd) != (HERE.parent / "core" / "screens" / "trial1-ready.txt").read_text():
                bad.append("the update screen after the request is not core/screens/trial1-ready.txt")
        except Fail as e:
            bad.append(str(e))
        if chip.ops:
            bad.append("flash written before any update")

    for b in bad:
        print("FAIL", b)
    print("PASS" if not bad else "FAILED")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
