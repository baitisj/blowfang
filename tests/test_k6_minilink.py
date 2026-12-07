"""The K6's end of the data link with the UV-5R Mini (c/k6/mod/minilink.c, the packet in
c/k6/mod/minilink.h) on an emulated Cortex-M0, against a model of the FD6818's FSK modem with a
far end that sends what the Mini would:

  - a data packet from the far end is said on the cable, byte for byte, and comes back as an
    echo ("E:" and the bytes), whichever way round the far chip packs a FIFO word's bytes;
  - the beacon build sends its own data packets;
  - the transmit rules: 440.850 only, never on a busy channel, the PA off (ML_PA 0), only the
    FSK and tone registers written while keyed, every over ends in AG7EW in Morse.
SPDX-License-Identifier: MIT"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from test_k6_i2s import START, need_clang, run  # noqa: E402
from test_k6_gw import BLOCK, FSK_REGS, RF_HZ, TX_ON_US, build, overs, rssi_reg  # noqa: E402
from test_k6_txrules import morse  # noqa: E402

MAGIC, DATA, ECHO = 0xAB, 1, 2
BAUD = 2400                                     # PHY D: plain FSK, REG_58 0x00E9, REG_72 0x60CB
SYNC = bytes([0x07, 0x6B, 0x3E, 0x36])
PRE = 44                                        # minilink.h ML_PRE: 0x55 bytes in the FIFO before the sync
LEAD = 16 + 4 + PRE + 4                         # bytes on the air before a packet's first
WORD_US = 16 * 1_000_000 // BAUD
PKT_US = (LEAD + 64) * 8 * 1_000_000 // BAUD
LISTEN = {0x58: 0x00E9, 0x72: 0x60CB, 0x5A: 0x076B, 0x5B: 0x3E36, 0x5C: 0x5625, 0x5D: 0x3F00, 0x5E: 0x0203}
SEND = {0x58: 0x00E9, 0x72: 0x60CB, 0x5A: 0x5555, 0x5B: 0x5555, 0x5C: 0x5625, 0x5D: (PRE + 4 + 64 - 1) << 8,
        0x70: 0x00E0}


def pn9(b):
    s, out = 0x1FF, bytearray(b)
    for i in range(64):
        out[i] ^= s & 0xFF
        for _ in range(8):
            s = (s >> 1) | (((s ^ (s >> 5)) & 1) << 8)
    return bytes(out)


def crc16(b):
    c = 0xFFFF
    for x in b:
        c ^= x << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


def frame(kind, seq, data):
    """the 64 bytes on the air (c/k6/mod/minilink.h ml_frame)"""
    p = bytearray(64)
    p[0], p[1], p[2], p[3] = MAGIC, kind, seq, len(data)
    p[4:4 + len(data)] = data
    p[46:51] = b"AG7EW"
    p[62:64] = crc16(p[:62]).to_bytes(2, "big")
    return pn9(p)


def parse(air):
    """-> (type, seq, data) of 64 bytes off the air, or None"""
    p = pn9(air)
    if p[0] != MAGIC or p[3] > 40 or crc16(p[:62]) != int.from_bytes(p[62:64], "big"):
        return None
    assert p[46:51] == b"AG7EW"
    return p[1], p[2], bytes(p[4:4 + p[3]])


class LinkAir:
    """The FD6818's FSK modem as the module drives it (test_k6_gw.Air's chip, without its game):
    sends: [(us, 64 bytes, swapped)] the far end's overs, each the packet twice (300 and 750 ms
    in) inside 3.6 s of carrier; swapped hands the K6 each word's bytes the other way round."""

    def __init__(self, sends=(), busy=(), dbm=-40):
        self.dbm = dbm                          # the far end's level at the K6
        self.irq = self.latch = self.en = self.ctrl = 0
        self.keyed = False
        self.fifo_tx, self.tx_done = [], None
        self.k6_pkts = []                       # (us, 64 bytes) of every packet the K6 sent
        self.k6_air = []                        # (its whole FIFO, the modem's registers then)
        self.regs = {0x2B: 0xC000}              # (as this K6's chip reads)
        self.heard_with = []                    # the registers at each sync the K6 was given
        self.rx = None
        self.copies = [(us + 300_000 + k * 450_000, pkt, sw) for us, pkt, sw in sends for k in range(2)]
        self.carriers = [(us, us + 3_600_000) for us, _, _ in sends] + list(busy)
        self.keyed_writes = []

    def _irq(self, bit):
        if self.en & bit:
            self.irq |= bit

    def _advance(self, us):
        if self.rx is None and self.ctrl & 0x1000 and not self.keyed:
            for t, pkt, sw in self.copies:
                sync = t + (LEAD * 8 * 1_000_000) // BAUD
                if sync <= us < sync + WORD_US:
                    self.rx = {"sync": sync, "pkt": pkt, "sw": sw, "read": 0, "full_at": 3, "done": False}
                    self.heard_with.append(dict(self.regs))
                    self._irq(0x0002)
        if self.rx:
            r = self.rx
            avail = min(32, (us - r["sync"]) // WORD_US)
            if avail - r["read"] > 8:
                r["over"] = True
            if avail - r["read"] >= 3 and avail >= r["full_at"]:
                r["full_at"] = r["read"] + 6
                self._irq(0x1000)
            if avail == 32 and not r["done"]:
                r["done"] = True
                self._irq(0x2000)
        if self.tx_done and us >= self.tx_done:
            self.tx_done = None
            self._irq(0x8000)

    def read(self, reg, us):
        self._advance(us)
        if reg == 0x0C:
            return 1 if self.irq else 0
        if reg == 0x02:
            return self.latch
        if reg == 0x5F:
            r = self.rx
            if r is None:
                return 0
            i = r["read"]
            avail = min(32, (us - r["sync"]) // WORD_US)
            r["read"] = min(i + 1, 32)
            if i >= avail or r.get("over"):
                return 0xA5A5
            b = r["pkt"]
            return b[2 * i + 1] | b[2 * i] << 8 if r["sw"] else b[2 * i] | b[2 * i + 1] << 8
        if reg == 0x67:
            return rssi_reg(self.dbm if any(a <= us < b for a, b in self.carriers) else -121)
        if reg == 0x2B:
            return self.regs[0x2B]
        return None

    def write(self, reg, v, us):
        self._advance(us)
        if self.keyed:
            self.keyed_writes.append((reg, v, us))
        self.regs[reg] = v
        if reg == 0x02:
            self.latch, self.irq = self.irq, 0
        elif reg == 0x3F:
            self.en = v
        elif reg == 0x5F:
            self.fifo_tx.append(v)
        elif reg == 0x59:
            if v & 0x4000:
                self.rx = None
            if v & 0x8000:
                self.fifo_tx = []
            if v & 0x0800 and self.keyed:
                raw = b"".join(bytes([w & 0xFF, w >> 8]) for w in self.fifo_tx)
                self.k6_air.append((raw, dict(self.regs)))
                self.k6_pkts.append((us, raw[-64:]))
                self.tx_done = us + PKT_US
            self.ctrl = v

    def key(self, name, us):
        self.keyed = name == "tx_on"
        return TX_ON_US if name == "tx_on" else 0


def play(air, count=400_000_000, rx_hz=RF_HZ, keys=(), **defs):
    code, entry = build("minilink", **defs)
    tx = {}
    ret, said, regs, _ = run(dict(START), code=(code, entry), level=7, lcd={}, spare=BLOCK - len(code),
                             count=count, rx_hz=rx_hz, tx=tx, fsk=air, keys=keys)
    return ret, said, tx


def check_tx_rules(tx, air):
    ov = overs(tx)
    assert ov and all(n in ("tx_on", "tx_off", "tx_pa") for n, *_ in tx["log"])
    assert max(a for n, a, _ in tx["log"] if n == "tx_on") <= 10_000
    # the PA goes off right after every key-up and is never turned on again
    pa = [(a, us) for n, a, us in tx["log"] if n == "tx_pa"]
    assert len(pa) == len(ov) and all(a == 0 for a, _ in pa)
    for t_on, t_off in ov:
        assert (t_off - t_on) / 1000 < 8000
        assert not any(a <= t_on < b for a, b in air.carriers)       # never on a busy channel
    assert {r for r, v, us in air.keyed_writes} <= FSK_REGS
    # a packet on the air: 64 bytes of 0x55 (the chip's 16, its sync word as four more, 44 from
    # the FIFO), the sync, the packet, at 2400 baud plain FSK
    for raw, regs in air.k6_air:
        assert raw[:PRE] == b"\x55" * PRE and raw[PRE:PRE + 4] == SYNC and len(raw) == PRE + 4 + 64, raw.hex()
        assert {r: regs.get(r) for r in SEND} == SEND, {r: hex(regs.get(r, 0)) for r in SEND}
    # and the receiver is the pager's D/2400 for every packet heard and again behind every over;
    # at the end the modem is off and the audio filters are as found
    assert all(w[0x2B] == 0x8400 and {r: w.get(r) for r in LISTEN} == LISTEN for w in air.heard_with)
    assert air.regs[0x5A] == 0x076B and air.regs[0x5B] == 0x3E36 and air.regs[0x5D] == 0x3F00
    assert air.regs[0x58] == 0 and air.regs[0x2B] == 0xC000
    for t_on, t_off in ov:
        ev = [(bool(v & 0x8000), us) for r, v, us in tx["w"] if r == 0x70 and t_on <= us <= t_off]
        ev = [e for i, e in enumerate(ev) if i == 0 or e[0] != ev[i - 1][0]]
        ev = [e for e in ev if e[1] >= ev[0][1]] + [(False, t_off)]
        spans = [(on, ev[i + 1][1] - us) for i, (on, us) in enumerate(ev[:-1])]
        assert morse(spans).endswith("AG7EW"), morse(spans)


@need_clang
def test_fits_a_module():
    code, entry = build("minilink")
    assert len(code) <= BLOCK and entry == 16


@need_clang
def test_data_is_said_and_echoed_either_byte_order():
    a, b = b"PING 1 FROM HAMLET", bytes(range(200, 240))            # (the second: all 40 bytes)
    air = LinkAir([(2_000_000, frame(DATA, 7, a), False), (14_000_000, frame(DATA, 8, b), True)])
    ret, said, tx = play(air, ML_SECONDS=26)
    assert ret == 2, (ret, said)
    assert "ml rx D q=07 n=12 r=-40 w=1" in said and "ml d " + a.hex() in said
    assert "ml rx D q=08 n=28 r=-40 w=2" in said
    assert "ml d " + b[:20].hex() in said and "ml d " + b[20:].hex() in said
    assert "ml tx E q=07 r=0" in said and "ml tx E q=08 r=0" in said
    assert said[-1] == "ml end rx=02 tx=02 bad=00"
    got = [parse(p) for _, p in air.k6_pkts]
    assert got == [(ECHO, 7, b"E:" + a)] * 2 + [(ECHO, 8, b"E:" + b[:38])] * 2      # each over: twice
    check_tx_rules(tx, air)


@need_clang
def test_quiet_after_the_last_packet_ends_it_early():
    """ML_QUIET_S: a bench job's K6 end returns soon after the far end has finished, and a K6
    that has heard nothing yet keeps listening for all of ML_SECONDS"""
    a = b"PING 01"
    air = LinkAir([(2_000_000, frame(DATA, 1, a), False), (12_000_000, frame(DATA, 2, a), False)])
    ret, said, tx = play(air, ML_SECONDS=60, ML_QUIET_S=5)
    assert ret == 2 and said[-1] == "ml end rx=02 tx=02 bad=00", said
    ov = overs(tx)
    assert len(ov) == 2
    check_tx_rules(tx, air)
    air = LinkAir([(9_000_000, frame(DATA, 1, a), False)])
    ret, said, tx = play(air, ML_SECONDS=20, ML_QUIET_S=5)       # nothing for 9 s, more than the quiet: still there
    assert ret == 1 and "ml tx E q=01 r=0" in said, said
    air = LinkAir([(2_000_000, frame(DATA, 1, a), False), (24_000_000, frame(DATA, 2, a), False)])
    ret, said, tx = play(air, ML_SECONDS=60, ML_QUIET_S=3)       # the second comes after the quiet: never heard
    assert ret == 1 and said[-1] == "ml end rx=01 tx=01 bad=00", said


@need_clang
def test_a_weak_far_end_is_not_talked_over():
    """the Mini with its amplifier off reads -93 dBm at the K6, under the -90 that counts as a busy
    channel: the echo still waits for the Mini's over to end (bench, 2026-12-07 job
    mini-k6-link-171e9b0-e1: the K6 keyed 1.4 s into the Mini's over and the Mini heard nothing)"""
    a = b"MINI PING 01"
    air = LinkAir([(2_000_000, frame(DATA, 1, a), False)], dbm=-93)
    ret, said, tx = play(air, ML_SECONDS=14)
    assert ret == 1 and "ml rx D q=01 n=0c r=-93 w=1" in said and "ml tx E q=01 r=0" in said, said
    assert overs(tx)[0][0] >= 2_000_000 + 3_600_000 + 450_000      # (the clear time, from its last busy reading)
    check_tx_rules(tx, air)


@need_clang
def test_a_damaged_packet_is_counted_not_answered():
    bad = bytearray(frame(DATA, 1, b"x"))
    bad[20] ^= 0x10
    air = LinkAir([(2_000_000, bytes(bad), False)])
    ret, said, tx = play(air, ML_SECONDS=8)
    assert ret == 0 and said[-1] == "ml end rx=00 tx=00 bad=02" and "log" not in tx


@need_clang
def test_beacons_go_out_and_wait_for_a_clear_channel():
    air = LinkAir(busy=[(0, 9_000_000)])
    ret, said, tx = play(air, ML_SECONDS=40, ML_BEACON_S=10, ML_BEACONS=2)
    got = [parse(p) for _, p in air.k6_pkts]
    assert got == [(DATA, 1, b"K6 BEACON 00")] * 2 + [(DATA, 2, b"K6 BEACON 01")] * 2
    assert said[0] == "ml start hz=440850000 beacon=0a pa=0"
    assert overs(tx)[0][0] >= 9_000_000
    check_tx_rules(tx, air)


@need_clang
def test_only_on_440_850():
    ret, said, tx = play(LinkAir(), rx_hz=446_000_000, ML_BEACON_S=5)
    assert ret == -6 and "log" not in tx and not said


@need_clang
def test_a_held_key_ends_it():
    ret, said, tx = play(LinkAir(), ML_SECONDS=60, keys=[(3_000_000, 5_000_000)])
    assert said[-1] == "ml end rx=00 tx=00 bad=00" and "log" not in tx


@need_clang
def test_inverted_bits_are_read():
    a = b"UPSIDE DOWN"
    air = LinkAir([(2_000_000, bytes(x ^ 0xFF for x in frame(DATA, 3, a)), False)])
    ret, said, tx = play(air, ML_SECONDS=12)
    assert "ml rx D q=03 n=0b r=-40 w=3" in said and "ml d " + a.hex() in said, said
    check_tx_rules(tx, air)


@need_clang
def test_alt_sends_even_overs_the_plain_way():
    air = LinkAir()
    ret, said, tx = play(air, ML_SECONDS=30, ML_BEACON_S=5, ML_BEACONS=2, ML_ALT=1)
    assert [len(raw) for raw, _ in air.k6_air] == [PRE + 4 + 64] * 2 + [64] * 2
    plain = air.k6_air[2][1]
    assert plain[0x5A] == 0x076B and plain[0x5B] == 0x3E36 and plain[0x5D] == 0x3F00
    assert [parse(p) for _, p in air.k6_pkts] == [(DATA, 1, b"K6 BEACON 00")] * 2 + [(DATA, 2, b"K6 BEACON 01")] * 2
