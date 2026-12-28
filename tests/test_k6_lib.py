"""K6 SPI module library (c/k6/k6_lib.c, k6_lib.h) on this machine (c/k6/kl_host: the library
and the module loader on an emulated SPI flash, test key 00..0f): a module sent with the library
flag is checked as any module and written to its slot instead of being run; kl_info reads the
slot's header; kl_load reads it back, checks the tag again and arms km_run; a slot that wore or
was overwritten is refused; nothing is written while keyed, nor outside the library, nor across
a page; an old slot's serial doesn't open a replay. Needs make -C c/k6 kl_host.
SPDX-License-Identifier: MIT"""
import os
import random
import struct
import subprocess
import sys

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.path.join(ROOT, "c", "k6", "kl_host")
sys.path.insert(0, ROOT)
from modem import k6mod  # noqa: E402

KEY = bytes(range(16))
BASE = 0x110000
SLOT = 0x4000
KM_READY = 3
KM_BAD_TAG = -4
KM_OLD = -6
KL_EMPTY = -1
KL_BAD_HDR = -2
KL_BAD_TAG = -3
KL_IO = -4
pytestmark = pytest.mark.skipif(not os.path.exists(HOST), reason="needs make -C c/k6 kl_host")


def code(n, seed=1):
    return bytes(random.Random(seed).randrange(256) for _ in range(n))


def lib_image(n=900, serial=2000, slot=3, key=KEY, seed=1, tlm=0):
    return k6mod.image(code(n, seed), 4, serial, key, lib=slot, tlm=tlm)


def pkts(img, xfer=1):
    return ["pkt " + p.hex() for p in k6mod.packets(img, xfer, 128)]


def run(cmds):
    """kl_host's lines for the commands, as dicts of key=value (ints), and the tail: erases,
    programs and the RULE lines"""
    out = subprocess.run([HOST], input="".join(c + "\n" for c in cmds), check=True,
                         capture_output=True, text=True).stdout.split("\n")
    rules = [ln for ln in out if ln.startswith("RULE")]
    rows = []
    for ln in out:
        if ln.startswith("r=") or ln.startswith("erases="):
            rows.append({k: bytes.fromhex(v).decode() if k == "name" else int(v)
                         for k, v in (kv.split("=") for kv in ln.split())})
    return rows[:-1], rows[-1], rules


def finals(rows):
    """the rows that end a transfer (r != 1, a chunk)"""
    return [r for r in rows if r["r"] != 1]


def test_install_then_load():
    img = lib_image()
    rows, tail, rules = run(pkts(img) + ["info 3", "load 3", "info 4", "load 4"])
    inst, info, load, info4, load4 = finals(rows)
    assert inst == {"r": KM_READY, "armed": 0, "install": len(img)}   # kept, never run from the air
    assert info == {"r": 0, "code_len": 900, "entry": 4, "serial": 2000, "level": k6mod.LEVEL, "flags": 1,
                    "name": ""}
    assert load == {"r": 900, "armed": 1, "code_len": 900}
    assert info4 == {"r": KL_EMPTY} and load4["r"] == KL_EMPTY and load4["armed"] == 1
    assert tail == {"erases": 1, "progs": -(-len(img) // 256)}
    assert rules == []


def test_install_spans_sectors_and_replaces():
    big = lib_image(n=9000, slot=11, serial=10)
    small = lib_image(n=300, slot=11, serial=11, seed=2)
    rows, tail, rules = run(pkts(big) + pkts(small, 2) + ["load 11", "info 11"])
    a, b, load, info = finals(rows)
    assert a["install"] == len(big) and b["install"] == len(small)
    assert load["r"] == 300 and info["serial"] == 11
    assert tail["erases"] == 3 + 1      # 9,024 B: three sectors; then one for the small image
    assert rules == []


def test_largest_module_fits_a_slot():
    # the 11,776 B arena's largest module (11,752 B with header and tag) goes in a 16 KB slot
    img = lib_image(n=11752 - 24, slot=0)
    rows, _, rules = run(pkts(img) + ["load 0"])
    inst, load = finals(rows)
    assert inst["install"] == len(img) and load["r"] == 11752 - 24 and rules == []
    with pytest.raises(ValueError):
        k6mod.image(code(SLOT - 23), 0, 1, KEY, lib=0)
    with pytest.raises(ValueError):
        k6mod.image(code(100), 0, 1, KEY, lib=32)


def test_worn_slot_is_refused():
    img = lib_image()
    for at, want in [(BASE + 3 * SLOT + 100, KL_BAD_TAG),        # in the code: the tag catches it
                     (BASE + 3 * SLOT + 16 + 900 + 2, KL_BAD_TAG),   # in the tag
                     (BASE + 3 * SLOT + 0, KL_BAD_HDR)]:         # 'K' -> 'J'
        rows, _, _ = run(pkts(img) + [f"flip {at:x}", "load 3"])
        load = finals(rows)[-1]
        assert load["r"] == want and load["armed"] == 0, hex(at)


def test_wrong_key_never_installs():
    img = lib_image(key=bytes(16))
    rows, tail, _ = run(pkts(img) + ["info 3"])
    got, info = finals(rows)
    assert got == {"r": KM_BAD_TAG, "armed": 0} and info["r"] == KL_EMPTY
    assert tail == {"erases": 0, "progs": 0}


def test_keyed_refuses_writes():
    img = lib_image()
    rows, tail, _ = run(["keyed 1"] + pkts(img) + ["keyed 0", "info 3"])
    inst, info = finals(rows)
    assert inst["install"] == KL_IO and info["r"] == KL_EMPTY
    assert tail == {"erases": 0, "progs": 0}


def test_slot_serial_does_not_open_a_replay():
    # a slot installed with serial 50, then a module with serial 60 over the air: loading the
    # slot must not lower the loader's serial, so the serial-55 module is still a replay
    lib = lib_image(serial=50)
    newer = k6mod.image(code(200, 3), 0, 60, KEY)
    older = k6mod.image(code(200, 4), 0, 55, KEY)
    rows, _, _ = run(pkts(lib) + pkts(newer, 2) + ["load 3"] + pkts(older, 3))
    inst, run60, load, run55 = finals(rows)
    assert inst["install"] == len(lib) and run60 == {"r": KM_READY, "armed": 1}
    assert load["r"] == 900 and run55["r"] == KM_OLD


def test_plain_module_still_runs():
    img = k6mod.image(code(400), 0, 7, KEY)
    rows, tail, _ = run(pkts(img))
    assert finals(rows) == [{"r": KM_READY, "armed": 1}]
    assert tail == {"erases": 0, "progs": 0}


def test_tools_ask_for_the_library():
    from modem import pager
    rec = pager.parse_control(pager.control_packet(9, None, "lib", 64, arg=5))
    assert rec[5] == 11 and rec[4] == 5
    img = lib_image(slot=7)
    assert img[13] == k6mod.LIB_FLAG and img[15] == 7
    plain = k6mod.image(code(100), 0, 1, KEY)
    assert plain[13] == 0 and plain[15] == 0


def page_image(n=600, serial=3000, slot=10, seed=5):
    """a code page (tools/k6_pages.py): its first word, then code; entry 0"""
    body = struct.pack("<I", 0x0C01504B) + code(n - 4, seed)
    return k6mod.image(body, 0, serial, KEY, lib=slot, page=True)


def test_page_installs_and_loads_without_arming():
    img = page_image()
    rows, _, rules = run(pkts(img) + ["info 10", "page 10", "load 10"])
    inst, info, page, load = finals(rows)
    assert inst == {"r": KM_READY, "armed": 0, "install": len(img)}   # kept, never run
    assert info["flags"] == k6mod.LIB_FLAG | k6mod.PAGE_FLAG
    assert page == {"r": 600, "armed": 0, "code": 0x0C01504B}           # never armed
    assert load["r"] == KL_BAD_HDR and load["armed"] == 0                # never run as a module
    assert rules == []


def test_module_is_not_a_page_and_worn_page_is_refused():
    mod = lib_image(slot=3)
    pg = page_image()
    rows, _, _ = run(pkts(mod) + pkts(pg, 2) + ["page 3", f"flip {BASE + 10 * SLOT + 200:x}", "page 10"])
    _, _, page3, page10 = finals(rows)
    assert page3["r"] == KL_BAD_HDR and page3["armed"] == 0
    assert page10["r"] == KL_BAD_TAG and page10["armed"] == 0
    with pytest.raises(ValueError):
        k6mod.image(code(100), 0, 1, KEY, page=True)    # a page goes into a slot


# ---- the release plan (Jeff 2026-11-13): 32 slots, module names, help card decks ----

def named(name, n=600, seed=7):
    """code that starts with a K6_MODULE_NAME block, as module.ld lays it out"""
    return k6mod.NAME_MAGIC + name.encode().ljust(k6mod.NAME_LEN, b"\0") + code(n - 16, seed)


def test_thirty_two_slots_up_to_0x18ffff():
    assert k6mod.LIB_SLOTS == 32
    img = k6mod.image(named("LAST"), 16, 40, KEY, lib=31)
    rows, tail, rules = run(pkts(img) + ["info 31", "load 31"])
    inst, info, load = finals(rows)
    assert inst["install"] == len(img) and info["name"] == "LAST" and load["r"] == 600
    assert rules == []                          # the last slot ends at 0x18FFFF, inside the library
    assert BASE + 31 * SLOT + SLOT == 0x190000


def test_names_read_from_the_slot():
    imgs = [k6mod.image(named("SURF"), 16, 50, KEY, lib=16),
            k6mod.image(named("TWELVE CHARS", seed=8), 16, 51, KEY, lib=17),   # no NUL: all 12
            lib_image(slot=18, serial=52)]                                     # no name block
    cmds = []
    for i, img in enumerate(imgs):
        cmds += pkts(img, i + 1)
    rows, _, rules = run(cmds + ["info 16", "info 17", "info 18"])
    infos = finals(rows)[3:]
    assert [i["name"] for i in infos] == ["SURF", "TWELVE CHARS", ""]
    assert rules == []


def test_a_deck_is_kept_and_never_run():
    deck = k6mod.image(named("NOT A NAME"), 0, 60, KEY, lib=12, cards=True)
    assert deck[13] == k6mod.LIB_FLAG | k6mod.CARDS_FLAG
    rows, _, rules = run(pkts(deck) + ["info 12", "load 12", "page 12"])
    inst, info, load, page = finals(rows)
    assert inst == {"r": KM_READY, "armed": 0, "install": len(deck)}
    assert info["flags"] == 5 and info["name"] == ""        # a deck has no module name
    assert load["r"] == KL_BAD_HDR and load["armed"] == 0
    assert page["r"] == KL_BAD_HDR and page["armed"] == 0
    with pytest.raises(ValueError):
        k6mod.image(code(100), 0, 1, KEY, cards=True)       # a deck goes into a slot
    with pytest.raises(ValueError):
        k6mod.image(code(100), 0, 1, KEY, lib=12, cards=True, page=True)


def test_module_name_macro_lands_first(tmp_path):
    import shutil
    if not (shutil.which("clang") and shutil.which("ld.lld")):
        pytest.skip("needs clang and ld.lld")
    src = tmp_path / "named.c"
    src.write_text('#include "k6_mod.h"\nK6_MODULE_NAME("SPECTRUM");\n'
                   "int k6_main(const k6_api_t *api) { return api->level; }\n")
    c, entry = k6mod.build(str(src))
    assert k6mod.module_name(c) == "SPECTRUM" and entry == 16
    assert k6mod.bin_entry(c) == 16             # a .bin upload finds it too (it took 0: the K6 hung)
    plain = tmp_path / "plain.c"
    plain.write_text('#include "k6_mod.h"\nint k6_main(const k6_api_t *api) { return api->level; }\n')
    c, entry = k6mod.build(str(plain))
    assert k6mod.module_name(c) is None and entry == 0       # modules without a name: as before
    assert k6mod.bin_entry(c) == 0
    for m in ("edtrial", "libls"):              # the named modules in the tree
        c, entry = k6mod.build(os.path.join(ROOT, "c", "k6", "mod", m + ".c"))
        assert entry == k6mod.bin_entry(c) == 16, m


def test_libls_lists_names_on_an_emulated_m0():
    import shutil
    if not (shutil.which("clang") and shutil.which("ld.lld")):
        pytest.skip("needs clang and ld.lld")
    from test_k6_i2s import START, run as m0
    src = os.path.join(ROOT, "c", "k6", "mod", "libls.c")
    c, entry = k6mod.build(src)
    assert k6mod.source_level(src) == 5 and k6mod.module_name(c) == "LIBLS"
    mem = bytearray(b"\xff" * (0x200000 - 0x0F0000))

    def put(img, slot):
        a = BASE + slot * SLOT - 0x0F0000
        mem[a:a + len(img)] = img

    put(k6mod.image(named("SURF"), 16, 1, KEY, lib=3), 3)
    put(k6mod.image(code(300), 0, 2, KEY, lib=9, page=True), 9)
    put(k6mod.image(b"K6SC" + code(296), 0, 3, KEY, lib=12, cards=True), 12)
    put(k6mod.image(code(300), 0, 4, KEY, lib=17), 17)
    put(b"AURA" + bytes(12), 20)
    put(k6mod.image(named("LAST ONE"), 16, 5, KEY, lib=31, level=6), 31)
    fl = {"mem": mem}
    ret, said, _, _ = m0(START, code=(c, entry), level=5, flash=fl, spare=4072 - len(c))
    assert said == ["LIB 3 code=600 lvl=1 fl=01 SURF",
                    "LIB 9 code=300 lvl=1 fl=03 PAGE",
                    "LIB 12 code=300 lvl=1 fl=05 CARDS K6SC",
                    "LIB 17 code=300 lvl=1 fl=01 -",
                    "LIB 20 BAD",
                    "LIB 31 code=600 lvl=6 fl=01 LAST ONE",
                    "LIB used=6 of 32"], said
    assert ret == 6 and fl["progs"] == fl["erases"] == 0
    ret, said, _, _ = m0(START, code=(c, entry), level=4, flash={}, spare=4072 - len(c))
    assert ret == -3 and said == []


# ---- what a slot holds, packed or not (Jeff, 2026-12-27) ----

def packable(name, n=3000):
    """a named module's code that packs (repeats, as real code has them)"""
    return named(name, 400) + (code(40, 9) * (n // 40 + 1))[:n - 400]


def library():
    """slot -> image: Jeff's K6 as libls found it on 2026-12-27, near enough: every module packed,
    but slot 23's, the voice cells in 14"""
    lib = {}
    for n in (*range(0, 9), *range(16, 32)):
        c = packable({16: "CW LISTEN", 17: "POCSAG", 18: "DMR RX", 23: "USB TRX", 31: "TWELVE CHARS"}.get(n, f"MOD {n}"))
        lib[n] = k6mod.image(c, 16, 100 + n, KEY, lib=n, level=21, lz4=n != 23)
    for n in range(9, 13):
        lib[n] = k6mod.image(packable("PAGE"), 0, 100 + n, KEY, lib=n, page=True, lz4=True)
    for n, magic in ((13, b"K6HC"), (14, b"K6SC"), (15, b"K6HC")):
        lib[n] = k6mod.image(magic + code(700), 0, 100 + n, KEY, lib=n, cards=True)
    return lib


def test_libls_names_packed_modules_and_an_unreadable_slot():
    import shutil
    if not (shutil.which("clang") and shutil.which("ld.lld")):
        pytest.skip("needs clang and ld.lld")
    from test_k6_i2s import START, run as m0
    c, entry = k6mod.build(os.path.join(ROOT, "c", "k6", "mod", "libls.c"))
    assert len(c) < 1400                              # a small module (1,024 B with clang 18)
    lib = library()
    lib[21] = k6mod.image(packable("NOT A NAME")[16:], 0, 5, KEY, lib=21, lz4=True)      # no name block
    cut = bytearray(lib[22])
    cut[4:6] = b"\x02\0"                               # packed, and too short to hold a length
    lib[22] = bytes(cut)
    mem = bytearray(b"\xff" * (0x200000 - 0x0F0000))
    for n, img in lib.items():
        mem[BASE + n * SLOT - 0x0F0000:BASE + n * SLOT - 0x0F0000 + len(img)] = img
    fl, lcd = {"mem": mem, "unread": {BASE + 20 * SLOT}}, {}
    ret, said, _, _ = m0(START, code=(c, entry), level=21, flash=fl, lcd=lcd, paint=True, spare=4072 - len(c))
    by = {int(ln.split()[1]): ln for ln in said[:-1]}
    assert len(said) == 33 and list(by) == list(range(32))
    packed = struct.unpack_from("<H", lib[18], 4)[0]
    assert by[18] == f"LIB 18 code={packed} raw=3000 lvl=21 fl=09 DMR RX"
    assert by[23] == "LIB 23 code=3000 lvl=21 fl=01 USB TRX"
    assert by[31].endswith(" fl=09 TWELVE CHARS")      # all 12 characters
    assert by[14].endswith(" fl=05 CARDS K6SC") and by[13].endswith(" fl=05 CARDS K6HC")
    assert by[9].endswith(" fl=0b PAGE") and by[21].endswith(" fl=09 -")
    assert by[20] == "LIB 20 UNREADABLE" and by[22] == "LIB 22 BAD"
    assert said[-1] == "LIB used=31 of 32" and ret == 31      # and it went on past the unreadable one
    assert max(map(len, said)) <= k6mod.TLM_PART        # a line fits a telemetry part
    assert fl["progs"] == fl["erases"] == 0
    assert lcd["st"]["stack"] < 400, lcd["st"]["stack"]


def test_slot_info_agrees_with_the_radio():
    """modem.k6mod.slot_info (the PC's reading of a slot's first bytes) against kl_info"""
    lib = library()
    lib[2] = lib_image(slot=2, serial=102)             # no name block
    cmds = []
    for i, (_, img) in enumerate(sorted(lib.items())):     # serials only go up
        cmds += pkts(img, i + 1)
    rows, _, rules = run(cmds + [f"info {n}" for n in range(32)])
    assert rules == []
    for n, r in enumerate(finals(rows)[-32:]):
        s = k6mod.slot_info(lib[n])
        assert r["r"] == 0
        for k in ("code_len", "level", "flags", "serial"):
            assert s[k] == r[k], (n, k)
        assert (s["name"] if s["kind"] == "module" else None) == (r["name"] or None), n
    assert k6mod.slot_info(lib[14])["name"] == "VOICE CELLS" and k6mod.slot_info(lib[13])["name"] == "HELP"
    assert k6mod.slot_info(b"\xff" * 64)["kind"] == "empty"
    assert k6mod.slot_info(b"AURA" + bytes(60))["kind"] == "bad"
    with pytest.raises(ValueError):
        k6mod.slot_info(lib[0][:40])


def test_menu_rows_are_not_slots():
    """Jeff's K6 on 2026-12-27: CW LISTEN on 13 of 28, POCSAG on 14, DMR RX on 15"""
    lib = library()
    slots = [k6mod.slot_info(lib[n]) for n in range(32)]
    assert [k6mod.menu_row(slots, n) for n in (0, 8, 16, 17, 18, 31)] == [
        (4, 28), (12, 28), (13, 28), (14, 28), (15, 28), (28, 28)]
    assert k6mod.menu_row(slots, 9) is None and k6mod.menu_row(slots, 14) is None    # a page, a deck
    slots[5] = k6mod.slot_info(b"\xff" * 64)            # an empty slot moves every row after it up
    assert k6mod.menu_row(slots, 18) == (14, 27) and k6mod.menu_row(slots, 5) is None
    core = open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "pager.rs")).read()
    assert f"const MENU_CORE: u8 = {k6mod.MENU_CORE};" in core
