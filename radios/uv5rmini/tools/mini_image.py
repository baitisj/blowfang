#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Mini firmware images for tests: read a .ufw, put our app into it, and lay out the 1 MB flash.

    python3 mini_image.py v004-base STOCK.ufw PATCH.json N39.ufw OUT.ufw
    python3 mini_image.py info FILE.ufw
    python3 mini_image.py build BASE.ufw CORE.bin OUT.ufw OUT.flash [--system SYSTEM.bin]
    python3 mini_image.py system OUT.bin [--bad-crc]
    python3 mini_image.py trial BASE.ufw TRIAL.bin OUT.ufw OUT.flash [--stamp N]
    python3 mini_image.py selftest BASE.ufw
    python3 mini_image.py boot FILE.ufw SDK_UBOOT.boot
    python3 mini_image.py check-trial BASE.ufw IMAGE.ufw

`build` takes a Mini .ufw as the base (in CI the public GPL build of UV-5R_MINI_RADIO_MOD,
fetched and checked by hash, never committed: it carries Baofeng's bootloader and resources),
replaces app.bin with our core (and, at the core's fixed 48 KB, a system image), and writes

  OUT.ufw    the container a flasher would send, every checksum redone
  OUT.flash  the radio's 1 MB internal flash as it would be with that image installed and
             the settings area erased: what the simulator's flash model starts from

`trial` keeps the base's own app.bin and adds the trial build of the core behind it (core/
trial.S): the base's first instruction becomes a jump to the trial's key check. `selftest`
proves the packer on the base itself: rebuilt from its own app.bin, the image must come out
byte for byte. `boot` compares the bootloader inside a .ufw with JieLi's SDK uboot.boot.
`check-trial` is the bench runner's gate before a trial image goes to a radio: the image must
be exactly the base with one trial blob.

`system` writes a system image: the core's header (magic "BFSY", entry, size, CRC-16 of the
body, CRC-16 of the header) and either a linked image's code (--body, --base its address) or,
for tests, a few bytes that are never run. `join` puts a system image behind a core: the
result is app.bin for `build`, or with --trial a trial blob for `trial` (the trial core starts
the system image 0xC000 after its own link address, once, at the first start after an update).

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
import hashlib
import json
import os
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


def _open(base):
    u = Ufw(base)
    raw = u.blob("flash.bin")
    plain = uncipher(raw)
    ents = table(plain)
    names = [e.name for e in ents]
    if names[:3] != ["app_area_head", "app.bin", "VM"]:
        raise ValueError(f"unexpected file table {names}")
    if ents[1].addr != APP_DATA - TABLE:
        raise ValueError("app.bin does not start 0x100 after the table")
    return u, raw, plain, ents


def _pack(u, raw, plain, ents, body):
    """(ufw bytes, flash bytes, facts) with `body` as app.bin: the rest of the app area is
    filled with 0xFF up to the bytes the packer leaves alone, then the same four checksums
    the vendored make_app_ufw.py sets (app.bin's data and head, the app area's data and head)."""
    area, vm = ents[0], ents[2]
    nxt = TABLE + area.len                       # the next file after the app area (resources)
    limit = nxt - TAIL_KEPT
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
        "table": [str(e) for e in table(plain)],
    }
    return ufw, bytes(flash), facts


def build(base, core, system=None):
    """(ufw bytes, flash bytes, facts) with app.bin = core [+ system at CORE_ROOM]."""
    u, raw, plain, ents = _open(base)
    if len(core) > CORE_ROOM:
        raise ValueError(f"core is {len(core)} bytes, over its {CORE_ROOM}")
    body = bytearray(core) if system is None else join(core, system)
    return _pack(u, raw, plain, ents, body)


def base_app(base):
    u, raw, plain, ents = _open(base)
    return bytes(plain[APP_DATA:APP_DATA + ents[1].len])


def v004_base(stock, patch_data, donor):
    """Use only the N39 application. Keep the reference's OTA, directories and resources."""
    def require(data, digest, name):
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"{name}: SHA-256 mismatch")

    require(stock, "02419efb44081227faeccf1525bca0e6b0340c9d988ab80b2141c2ee48a7f74e",
            "V0.04 stock")
    require(patch_data, "55de01669b514a17eeee4062024ca5a5dccc8fc625e892b671298fa7e9c3fefe",
            "MM9PDY V0.04 1.0.0 patch")
    require(donor, "3de41f7a594b1bf2f16f2228809e387bcb3042cb0b9c0e5731f85402835db5fa",
            "N39 donor")
    patch = json.loads(patch_data)
    ref = bytearray(stock[:patch["truncate"]]) + bytes.fromhex(patch["append"])
    for edit in patch["edits"]:
        start, data = edit["offset"], bytes.fromhex(edit["hex"])
        ref[start:start + len(data)] = data
    require(ref, "9b6aa8a777c0c64540592db3b059ab67befbe73182b4277a5c173487dcb4c890",
            "V0.04 reference")
    u, raw, plain, entries = _open(ref)
    base, _, _ = _pack(u, raw, plain, entries, base_app(donor))
    require(base, "7e0c18d269b03c119c00a803f7ee8135e103e8a7ebd23176d8c0f6dbda7e29e8",
            "repacked V0.04 N39")
    return base


def selftest(base):
    """The packer must rebuild the base image, byte for byte, from the base's own app.bin."""
    u, raw, plain, ents = _open(base)
    ufw, _, _ = _pack(u, raw, plain, ents, base_app(base))
    return ufw == bytes(base)


def bootloader(base):
    """(header, body) of uboot.boot in a .ufw's flash.bin, both made plain. The 32-byte entries
    after the flash head (ENC key 0xFFFF each) name it; its 16-byte header and its body are
    stored as two ENC runs with key 0xFFFF."""
    raw = Ufw(base).blob("flash.bin")
    for k in range(1, 8):
        e = Entry(enc(raw[32 * k:32 * k + 32], 0xFFFF))
        if e.head_ok and e.name == "uboot.boot":
            blob = raw[e.addr:e.addr + e.len]
            return enc(blob[:16], 0xFFFF), enc(blob[16:], 0xFFFF)
    raise ValueError("no uboot.boot entry in flash.bin")


def boot_compare(base, sdk):
    """Compare a .ufw's bootloader with JieLi's uboot.boot as the SDK ships it (plain).
    Returns (same code, lines): the same code if the lengths and the load address agree and
    nothing differs but the build stamp, a constant loaded at the entry (body bytes 6 to 9)."""
    head, body = bootloader(base)
    lines = []
    for name, h, b in (("image", head, body), ("SDK", sdk[:16], sdk[16:])):
        kind, size, load, start, crc = struct.unpack_from("<HHIIH", h)
        lines.append(f"{name:<5} bootloader: {len(b)} bytes, header length {size:#x}, load {load:#x}, "
                     f"body checksum {'ok' if crc16(b) == crc else 'BAD'}")
    diff = [k for k in range(min(len(body), len(sdk) - 16)) if body[k] != sdk[16 + k]]
    lines.append(f"bytes that differ: {len(diff)}" + (f", at body offsets {diff[:12]}" if diff else ""))
    same = len(body) == len(sdk) - 16 and head[:12] == sdk[:12] and all(6 <= k <= 9 for k in diff)
    return same, lines


TRIAL_MAGIC = 0x52544642                         # "BFTR", core/trial.S
ENTRY = MAPPED + 0x100


def _jump(b, at):
    """Target of a 4-byte pc-relative call or goto: 20 signed bits, counted in half-words from
    the next instruction. Returns (kind, target) or None."""
    kind = {0x80: "call", 0xC0: "goto"}.get(b[0] & 0xF0)
    if kind is None or b[1] != 0xEA:
        return None
    imm = (b[0] & 0x0F) << 16 | b[3] << 8 | b[2]
    if imm & 0x80000:
        imm -= 0x100000
    return kind, at + 4 + 2 * imm


def trial(base, blob, stamp=0):
    """The base image with the trial core (core/trial.S, `make trial`) behind its own app.bin
    and the app's first instruction replaced by the jump to the trial's entry check. Every
    address in the blob's head is checked against the base before anything is changed."""
    u, raw, plain, ents = _open(base)
    app = bytearray(plain[APP_DATA:APP_DATA + ents[1].len])
    magic, = struct.unpack_from("<I", blob)
    patch = bytes(blob[4:8])
    tramp, boot_info_init, resume, _, link = struct.unpack_from("<IIIII", blob, 8)
    if magic != TRIAL_MAGIC:
        raise ValueError("not a trial blob")
    if _jump(app[:4], ENTRY) != ("call", boot_info_init):
        raise ValueError(f"the base's entry is not a call to {boot_info_init:#x}: {bytes(app[:4]).hex()}")
    if _jump(patch, ENTRY) != ("goto", tramp):
        raise ValueError("the blob's entry patch does not jump to its own entry check")
    if resume != ENTRY + 4:
        raise ValueError("the blob does not return to the instruction after the base's entry")
    start = link - ENTRY                         # where the blob was linked, as an app.bin offset
    if start < len(app) or not link <= tramp < link + len(blob):
        raise ValueError(f"the trial blob, linked at {link:#x}, overlaps the base's app.bin or is not whole")
    blob = bytearray(blob)
    struct.pack_into("<I", blob, 20, stamp)
    app[:4] = patch
    body = app + b"\xff" * (start - len(app)) + blob
    return _pack(u, raw, plain, ents, body)


SYSTEM_BASE = MAPPED + 0xC000
SYSTEM_MAGIC = 0x59534642


def pack_system(body, base=SYSTEM_BASE, bad_crc=False):
    """A system image as the core checks it (core_main.c system_valid): "BFSY", the entry (the
    first byte after this 16-byte head), the size with the head, the body's CRC16, the head's."""
    head = struct.pack("<IIIH", SYSTEM_MAGIC, base + 16, 16 + len(body),
                       crc16(body) ^ (0x0100 if bad_crc else 0))
    return head + struct.pack("<H", crc16(head)) + bytes(body)


def test_system(bad_crc=False, base=SYSTEM_BASE):
    return pack_system(bytes((7 * k + 1) & 0xFF for k in range(240)), base, bad_crc)


TRIAL_ROOM = 0xC000      # the trial core's share: its system image starts at its link address + this


def join(core, system, room=CORE_ROOM):
    """The core with a system image behind it: the whole of app.bin for `build` (room
    CORE_ROOM), or a trial blob for `trial` (room TRIAL_ROOM: the trial core is linked at an
    address of its own and starts the system image TRIAL_ROOM bytes further on)."""
    if len(core) > room:
        raise ValueError(f"core is {len(core)} bytes, over its {room}")
    return bytes(core) + b"\xff" * (room - len(core)) + bytes(system)


def trial_system(blob):
    """The system image behind a trial core, judged as the core judges it (core_main.c
    system_valid): None when the blob is the core alone, else (ok, text)."""
    if len(blob) <= TRIAL_ROOM:
        return None
    link = struct.unpack_from("<I", blob, 24)[0]
    at = link + TRIAL_ROOM
    head = blob[TRIAL_ROOM:TRIAL_ROOM + 16]
    if len(head) < 16:
        return False, "less than a system head behind the trial core"
    magic, entry, size, crc, head_crc = struct.unpack("<IIIHH", head)
    if magic != SYSTEM_MAGIC or crc16(head[:14]) != head_crc:
        return False, "no system head (magic and its checksum) behind the trial core"
    if not 16 < size <= len(blob) - TRIAL_ROOM or at + size > MAPPED + 0x78000:
        return False, f"system size {size:#x} does not fit what follows the trial core"
    if not at + 16 <= entry < at + size or entry & 1:
        return False, f"system entry {entry:#x} is outside the image at {at:#x}"
    if crc16(blob[TRIAL_ROOM + 16:TRIAL_ROOM + size]) != crc:
        return False, "the system image's checksum is wrong"
    return True, f"system image of {size} bytes at {at:#x}, entry {entry:#x}"


KEY_PLACEHOLDER = b"sotto-K6MOD-key!"     # c/common/mod_core.c: an image with it refuses every module


def system_at(blob):
    """where the system image starts in a system image alone, or in a core with one behind it"""
    for at in (0, CORE_ROOM, TRIAL_ROOM):
        if len(blob) >= at + 16 and struct.unpack_from("<I", blob, at)[0] == SYSTEM_MAGIC:
            return at
    raise ValueError("no system image here (no BFSY head at the start or behind a core)")


def wants_key(blob):
    """True when the system image holds the module key's placeholder: it takes RAM modules and
    refuses every one until `key_blob` has written a key in (an image from before the RAM
    arena, and one that is keyed, have none)"""
    at = system_at(blob)
    size = struct.unpack_from("<I", blob, at + 8)[0]
    return blob[at + 16:at + size].count(KEY_PLACEHOLDER) == 1


def key_blob(blob, key):
    """The module key written over the placeholder in the system image (alone, or behind a
    core), and the image's head made right again: the body's checksum covers the key."""
    key = bytes(key)
    if len(key) != 16 or key == KEY_PLACEHOLDER:
        raise ValueError("the module key is 16 bytes, and not the placeholder")
    at = system_at(blob)
    magic, entry, size, crc, head_crc = struct.unpack_from("<IIIHH", blob, at)
    body = bytes(blob[at + 16:at + size])
    if crc16(blob[at:at + 14]) != head_crc or crc16(body) != crc or len(body) != size - 16:
        raise ValueError("the system image's head or checksum is wrong before the key goes in")
    if body.count(KEY_PLACEHOLDER) != 1:
        raise ValueError(f"the key placeholder is in the system image {body.count(KEY_PLACEHOLDER)} times, "
                         "want once (already keyed, or an image without the RAM arena)")
    body = body.replace(KEY_PLACEHOLDER, key)
    head = struct.pack("<IIIH", magic, entry, size, crc16(body))
    return bytes(blob[:at]) + head + struct.pack("<H", crc16(head)) + body + bytes(blob[at + size:])


def read_key(path):
    """a module key file: 32 hex digits (modem/picmod.py new_key writes one)"""
    key = bytes.fromhex(open(os.path.expanduser(path)).read().strip())
    if len(key) != 16:
        raise ValueError(f"{path}: want 32 hex digits")
    return key


def check_trial(base, image):
    """Is `image` exactly what trial() makes from `base` and the trial blob found inside it?
    Then it is the base firmware, four bytes of its entry aside, plus that blob and nothing
    else. Returns (ok, text)."""
    try:
        app = base_app(image)
        own = base_app(base)
        at = app.find(struct.pack("<I", TRIAL_MAGIC), len(own))
        if at < 0:
            return False, "no trial blob behind the base's app.bin"
        blob = app[at:]
        stamp, link = struct.unpack_from("<II", blob, 20)
        if link - ENTRY != at:
            return False, f"the trial blob lies at {at:#x} but is linked for {link - ENTRY:#x}"
        ufw, _, _ = trial(base, blob, stamp)
    except (ValueError, struct.error, IndexError) as e:
        return False, str(e)
    if ufw != bytes(image):
        return False, "the image is not the base with this trial blob and nothing else"
    return True, f"the base's firmware with a trial blob of {len(blob)} bytes at {link:#x}, stamp {stamp}"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    v = sub.add_parser("v004-base", help="prepare an NRFB V0.04 HW V1.7 trial base")
    v.add_argument("stock")
    v.add_argument("patch")
    v.add_argument("donor")
    v.add_argument("out")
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
    t.add_argument("--base", type=lambda x: int(x, 0), default=SYSTEM_BASE)
    t.add_argument("--body", help="a linked system image's code (default: a stand-in for tests)")
    j = sub.add_parser("join")
    j.add_argument("core")
    j.add_argument("system")
    j.add_argument("out")
    j.add_argument("--trial", action="store_true", help="a trial core: the system image starts 0xC000 further on")
    r = sub.add_parser("trial")
    r.add_argument("base")
    r.add_argument("blob")
    r.add_argument("out_ufw")
    r.add_argument("out_flash")
    r.add_argument("--stamp", type=lambda x: int(x, 0), default=0)
    c = sub.add_parser("selftest")
    c.add_argument("base")
    bt = sub.add_parser("boot")
    bt.add_argument("ufw")
    bt.add_argument("sdk_uboot")
    k = sub.add_parser("key", help="write the module key into a system image (alone, or behind a core)")
    k.add_argument("blob")
    k.add_argument("key_file", help="32 hex digits; the key is never printed")
    k.add_argument("out")
    ct = sub.add_parser("check-trial")
    ct.add_argument("base")
    ct.add_argument("image")
    a = ap.parse_args()
    if a.cmd == "v004-base":
        try:
            with open(a.stock, "rb") as stock, open(a.patch, "rb") as patch, open(a.donor, "rb") as donor:
                base = v004_base(stock.read(), patch.read(), donor.read())
            with open(a.out, "xb") as out:
                out.write(base)
        except (ValueError, OSError) as e:
            print(f"Cannot create V0.04 base: {e}", file=sys.stderr)
            return 1
        return 0
    if a.cmd == "check-trial":
        ok, text = check_trial(open(a.base, "rb").read(), open(a.image, "rb").read())
        print(("trial image: " if ok else "NOT a trial image of this base: ") + text)
        return 0 if ok else 1
    if a.cmd == "key":
        try:
            out = key_blob(open(a.blob, "rb").read(), read_key(a.key_file))
        except ValueError as e:
            print(f"NOT KEYED: {e}")
            return 1
        open(a.out, "wb").write(out)
        print(f"keyed: {a.out}, {len(out)} bytes, sha256 {hashlib.sha256(out).hexdigest()}")
        return 0
    if a.cmd == "boot":
        same, lines = boot_compare(open(a.ufw, "rb").read(), open(a.sdk_uboot, "rb").read())
        print("\n".join(lines))
        print("the image's bootloader is the SDK's (build stamp aside)" if same else "FAIL: another bootloader")
        return 0 if same else 1
    if a.cmd == "system":
        if a.body:
            open(a.out, "wb").write(pack_system(open(a.body, "rb").read(), a.base, a.bad_crc))
        else:
            open(a.out, "wb").write(test_system(a.bad_crc, a.base))
        return 0
    if a.cmd == "join":
        open(a.out, "wb").write(join(open(a.core, "rb").read(), open(a.system, "rb").read(),
                                     TRIAL_ROOM if a.trial else CORE_ROOM))
        return 0
    if a.cmd == "selftest":
        ok = selftest(open(a.base, "rb").read())
        print("the packer rebuilds the base image byte for byte" if ok else "FAIL: the rebuilt image differs from the base")
        return 0 if ok else 1
    if a.cmd == "info":
        u = Ufw(open(a.ufw, "rb").read())
        print(f"chip {u.chip}, {u.count} records")
        for r in u.recs:
            off, size = struct.unpack_from("<II", r, 8)
            name = bytes(r[0x40:]).split(bytes(1))[0].decode()
            print(f"  {name:<10} at {off:#x}, {size:#x} bytes")
        raw = u.blob("flash.bin")
        head, fsize, align = flash_head(raw)
        print(f"flash head {head.hex()} (size field {fsize:#x}, align field {align})")
        for e in table(uncipher(raw)):
            print("  " + str(e))
        le, ld = loader(u.blob("ota.bin"))
        print(f"loader {le}, data crc {'ok' if crc16(ld) == le.data_crc else 'BAD'}")
        return 0
    if a.cmd == "trial":
        ufw, flash, facts = trial(open(a.base, "rb").read(), open(a.blob, "rb").read(), a.stamp)
    else:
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
