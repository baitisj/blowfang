#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Mini firmware images for tests: read a .ufw, put our app into it, and lay out the 1 MB flash.

    python3 mini_image.py info FILE.ufw
    python3 mini_image.py build BASE.ufw CORE.bin OUT.ufw OUT.flash [--system SYSTEM.bin]
    python3 mini_image.py system OUT.bin [--bad-crc]

`build` takes a Mini .ufw as the base (in CI the public GPL build of UV-5R_MINI_RADIO_MOD,
fetched and checked by hash, never committed: it carries Baofeng's bootloader and resources),
replaces app.bin with our core (and, at the core's fixed 48 KB, a system image), and writes

  OUT.ufw    the container a flasher would send, every checksum redone
  OUT.flash  the radio's 1 MB internal flash as it would be with that image installed and
             the settings area erased: what the simulator's flash model starts from

`system` writes a stand-in system image for tests: the core's header (magic "BFSY", entry,
size, CRC-16 of the body, CRC-16 of the header) and a few bytes that are never run.

Nothing made here is for a radio: the outputs exist to test the update core in the simulator.

The layout follows fw/tools/make_app_ufw.py (GPL-3, the vendored Mini firmware's own packer):
  .ufw      0x40-byte header and 0x50-byte records, ENC cipher key 0xFFFF; record "flash.bin"
            and record "ota.bin" (the loaders), all checksums CRC-16/XMODEM
  flash.bin sits in the flash at +0x1000; from 0x3000 on it is ENC-ciphered in 32-byte blocks,
            key = chip key ^ ((offset - 0x3000) >> 2), chip key 0xB50F on these radios
  0x3000    (flash 0x4000, mapped at 0x01E00000) the file table: app_area_head, app.bin, VM,
            PRCT, BTIF; app.bin's data starts 0x100 after the table
"""
import argparse
import struct
import sys

CHIP_KEY = 0xB50F
FLASH_SIZE = 0x100000
BIN_AT = 0x1000              # flash.bin's place in the flash
TABLE = 0x3000               # the file table's place in flash.bin
APP_DATA = 0x3100            # app.bin's data in flash.bin (runs at 0x01E00100)
MAPPED = 0x01E00000          # where flash offset SFC_BASE is mapped
SFC_BASE = BIN_AT + TABLE    # 0x4000
CORE_ROOM = 0xC000 - 0x100   # the core's share of app.bin; a system image starts right after
TAIL_KEPT = 0x30             # bytes before the next file that the packer leaves alone


def crc16(data, c=0):
    for b in data:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) & 0xFFFF if c & 0x8000 else (c << 1) & 0xFFFF
    return c


_STREAMS = {}


def keystream(key, n=32):
    s = _STREAMS.get((key, n))
    if s is None:
        out, k = bytearray(n), key
        for i in range(n):
            out[i] = k & 0xFF
            k = ((k << 1) ^ 0x1021) & 0xFFFF if k & 0x8000 else (k << 1) & 0xFFFF
        s = _STREAMS[(key, n)] = bytes(out)
    return s


def enc(data, key):
    """JieLi's ENC cipher (its own inverse): XOR with the low bytes of a CRC-16 shift register."""
    ks = keystream(key, len(data))
    return bytes(a ^ b for a, b in zip(data, ks))


def block_key(off, chip_key=CHIP_KEY):
    """Key of the 32-byte block at flash.bin offset `off` (>= TABLE)."""
    return chip_key ^ (((off - TABLE) >> 2) & 0xFFFF)


def uncipher(raw, chip_key=CHIP_KEY):
    """flash.bin as stored -> plain (the part below TABLE is the bootloader's, left as it is)."""
    out = bytearray(raw[:TABLE])
    for off in range(TABLE, len(raw), 32):
        out += enc(raw[off:off + 32], block_key(off, chip_key))
    return out


cipher = uncipher


class Entry:
    """A 32-byte file entry: head CRC, data CRC, address, length, attribute, index, name."""
    FMT = "<HHIIBBH16s"

    def __init__(self, b):
        (self.head_crc, self.data_crc, self.addr, self.len, self.attr, self.res, self.index,
         name) = struct.unpack(self.FMT, bytes(b[:32]))
        self.raw_name = name
        self.name = name.split(b"\0")[0].split(b"\xff")[0].decode("latin1")
        self.head_ok = crc16(bytes(b[2:32])) == self.head_crc

    def __str__(self):
        return (f"{self.name:<14} addr {self.addr:#9x} len {self.len:#8x} attr {self.attr:#04x} "
                f"index {self.index} data crc {self.data_crc:04x} head {'ok' if self.head_ok else 'BAD'}")


class Ufw:
    def __init__(self, data):
        self.data = bytearray(data)
        self.head = bytearray(enc(self.data[:0x40], 0xFFFF))
        if crc16(self.head[2:]) != struct.unpack_from("<H", self.head)[0]:
            raise ValueError("not a .ufw: header checksum")
        self.count = struct.unpack_from("<H", self.head, 8)[0]
        self.chip = bytes(self.head[16:32]).split(b"\0")[0].decode("latin1")
        self.recs = [bytearray(enc(self.data[0x40 + i * 0x50:0x90 + i * 0x50], 0xFFFF))
                     for i in range(self.count)]
        if crc16(self.data[0x40:0x40 + self.count * 0x50]) != struct.unpack_from("<H", self.head, 2)[0]:
            raise ValueError("not a .ufw: record table checksum")

    def rec(self, name):
        for r in self.recs:
            if bytes(r[0x40:]).split(b"\0")[0] == name.encode():
                return r
        raise KeyError(name)

    def span(self, name):
        return struct.unpack_from("<II", self.rec(name), 8)

    def blob(self, name):
        off, size = self.span(name)
        return bytes(self.data[off:off + size])

    def set_blob(self, name, blob):
        off, size = self.span(name)
        if len(blob) != size:
            raise ValueError("a replaced file must keep its size")
        self.data[off:off + size] = blob
        struct.pack_into("<H", self.rec(name), 4, crc16(blob))

    def pack(self):
        for i, r in enumerate(self.recs):
            self.data[0x40 + i * 0x50:0x90 + i * 0x50] = enc(bytes(r), 0xFFFF)
        struct.pack_into("<H", self.head, 2, crc16(self.data[0x40:0x40 + self.count * 0x50]))
        struct.pack_into("<H", self.head, 0, crc16(self.head[2:]))
        self.data[:0x40] = enc(bytes(self.head), 0xFFFF)
        return bytes(self.data)


def table(plain):
    """The file table of a plain flash.bin: entries up to the first with a non-zero index."""
    out = []
    for k in range(8):
        e = Entry(plain[TABLE + 32 * k:TABLE + 32 * k + 32])
        if not e.head_ok:
            break
        out.append(e)
        if e.index and k:
            break
    return out


def loader(ota):
    """(entry, bytes) of uart_user.bin, the cable loader, in ota.bin."""
    for k in range(len(ota) // 32):
        e = Entry(ota[32 * k:32 * k + 32])
        if not e.head_ok:
            break
        if e.name == "uart_user.bin":
            return e, ota[e.addr:e.addr + e.len]
    raise ValueError("no uart_user.bin in ota.bin")


def flash_head(raw):
    """The 32-byte head at the start of flash.bin (ENC key 0xFFFF): the bootloader hands the app
    a pointer to its copy. Returns (plain bytes, flash size field, align field)."""
    h = enc(raw[:32], 0xFFFF)
    return h, struct.unpack_from("<I", h, 8)[0], h[13]


def build(base, core, system=None):
    """(ufw bytes, flash bytes, facts) with app.bin = core [+ system at CORE_ROOM]."""
    u = Ufw(base)
    raw = u.blob("flash.bin")
    plain = uncipher(raw)
    ents = table(plain)
    names = [e.name for e in ents]
    if names[:3] != ["app_area_head", "app.bin", "VM"]:
        raise ValueError(f"unexpected file table {names}")
    area, app, vm = ents[0], ents[1], ents[2]
    if app.addr != APP_DATA - TABLE:
        raise ValueError("app.bin does not start 0x100 after the table")
    nxt = TABLE + area.len                       # the next file after the app area (resources)
    limit = nxt - TAIL_KEPT
    if len(core) > CORE_ROOM:
        raise ValueError(f"core is {len(core)} bytes, over its {CORE_ROOM}")
    body = bytearray(core)
    if system is not None:
        body += b"\xff" * (CORE_ROOM - len(core)) + system
    if APP_DATA + len(body) > limit:
        raise ValueError("app.bin does not fit the app area")
    plain[APP_DATA:limit] = bytes(body) + b"\xff" * (limit - APP_DATA - len(body))
    struct.pack_into("<I", plain, TABLE + 32 + 8, len(body))
    struct.pack_into("<H", plain, TABLE + 32 + 2, crc16(plain[APP_DATA:APP_DATA + len(body)]))
    struct.pack_into("<H", plain, TABLE + 32, crc16(plain[TABLE + 34:TABLE + 64]))
    struct.pack_into("<H", plain, TABLE + 2, crc16(plain[TABLE + 32:nxt]))
    struct.pack_into("<H", plain, TABLE, crc16(plain[TABLE + 2:TABLE + 32]))
    new_raw = cipher(plain)
    assert new_raw[:TABLE] == raw[:TABLE] and uncipher(new_raw) == plain
    u.set_blob("flash.bin", new_raw)
    ufw = u.pack()
    Ufw(ufw)                                     # the checksums hold
    flash = bytearray(b"\xff" * FLASH_SIZE)
    flash[BIN_AT:BIN_AT + len(new_raw)] = new_raw
    lent, ldata = loader(u.blob("ota.bin"))
    head, fsize, align = flash_head(new_raw)
    facts = {
        "vm_addr": vm.addr, "vm_len": vm.len, "app_len": len(body),
        "loader_len": lent.len, "loader_crc": lent.data_crc, "loader_attr": lent.attr,
        "flash_head": head.hex(), "flash_size_field": fsize, "align_field": align,
        "table": [str(e) for e in ents],
    }
    return ufw, bytes(flash), facts


SYSTEM_BASE = MAPPED + 0xC000
SYSTEM_MAGIC = 0x59534642


def test_system(bad_crc=False):
    body = bytes((7 * k + 1) & 0xFF for k in range(240))
    head = struct.pack("<IIIH", SYSTEM_MAGIC, SYSTEM_BASE + 16, 16 + len(body),
                       crc16(body) ^ (0x0100 if bad_crc else 0))
    return head + struct.pack("<H", crc16(head)) + body


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    i = sub.add_parser("info")
    i.add_argument("ufw")
    b = sub.add_parser("build")
    b.add_argument("base")
    b.add_argument("core")
    b.add_argument("out_ufw")
    b.add_argument("out_flash")
    b.add_argument("--system")
    t = sub.add_parser("system")
    t.add_argument("out")
    t.add_argument("--bad-crc", action="store_true")
    a = ap.parse_args()
    if a.cmd == "system":
        open(a.out, "wb").write(test_system(a.bad_crc))
        return 0
    if a.cmd == "info":
        u = Ufw(open(a.ufw, "rb").read())
        print(f"chip {u.chip}, {u.count} records")
        for r in u.recs:
            off, size = struct.unpack_from("<II", r, 8)
            print(f"  {bytes(r[0x40:]).split(b'\\0')[0].decode():<10} at {off:#x}, {size:#x} bytes")
        raw = u.blob("flash.bin")
        head, fsize, align = flash_head(raw)
        print(f"flash head {head.hex()} (size field {fsize:#x}, align field {align})")
        for e in table(uncipher(raw)):
            print("  " + str(e))
        le, ld = loader(u.blob("ota.bin"))
        print(f"loader {le}, data crc {'ok' if crc16(ld) == le.data_crc else 'BAD'}")
        return 0
    core = open(a.core, "rb").read()
    system = open(a.system, "rb").read() if a.system else None
    ufw, flash, facts = build(open(a.base, "rb").read(), core, system)
    open(a.out_ufw, "wb").write(ufw)
    open(a.out_flash, "wb").write(flash)
    for k, v in facts.items():
        if k == "table":
            for line in v:
                print("  " + line)
        else:
            print(f"{k}: {v:#x}" if isinstance(v, int) else f"{k}: {v}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
