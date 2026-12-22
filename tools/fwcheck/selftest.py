"""The checkers' own tests, on hand-written Thumb code in a small ELF made here: no compiler, no
radio build. Run by `python3 tools/fw_check.py --selftest` and tests/test_fwcheck.py.

Each case writes a few functions as llvm-objdump would list them, links them into an ELF with
their symbols and literal words, and checks what the stack and writes checks make of them.
SPDX-License-Identifier: MIT
"""
import os
import struct
import tempfile

from . import stack, thumb, writes

TEXT = 0x08000000
WIDE = {"bl", "movw", "movt", "ldr.w", "str.w", "b.w", "push.w", "pop.w", "sub.w", "add.w"}


class Code:
    """functions and words laid out from TEXT, listed and linked"""

    def __init__(self):
        self.funcs = []          # (name, start, [(addr, text)])
        self.words = {}          # address -> 32-bit word
        self.objects = []        # (name, addr, size)
        self.at = TEXT

    def func(self, name, lines, align=4):
        self.at = (self.at + align - 1) & ~(align - 1)
        start, out = self.at, []
        for ln in lines:
            if ln.startswith(".word "):
                self.at = (self.at + 3) & ~3
                self.words[self.at] = int(ln.split()[1], 0)
                out.append((self.at, f".word\t0x{self.words[self.at]:08x}"))
                self.at += 4
                continue
            mnem = ln.split()[0]
            out.append((self.at, ln.replace(" ", "\t", 1)))
            self.at += 4 if mnem in WIDE else 2
        self.funcs.append((name, start, out))
        return start

    def table(self, name, words):
        self.at = (self.at + 3) & ~3
        start = self.at
        for w in words:
            self.words[self.at] = w
            self.at += 4
        self.objects.append((name, start, 4 * len(words)))
        return start

    def addr(self, name):
        return next(s for n, s, _ in self.funcs if n == name)

    def listing(self):
        rows = []
        for name, start, lines in self.funcs:
            rows.append(f"{start:08x} <{name}>:")
            rows += [f" {a:x}:      \t{t}" for a, t in lines]
            rows.append("")
        return "\n".join(rows)

    def elf(self, path):
        size = self.at - TEXT
        text = bytearray(size)
        for a, w in self.words.items():
            struct.pack_into("<I", text, a - TEXT, w)
        strtab = bytearray(b"\0")
        syms = [b"\0" * 16]

        def name_off(n):
            o = len(strtab)
            strtab.extend(n.encode() + b"\0")
            return o
        for k, (name, start, lines) in enumerate(self.funcs):
            end = self.funcs[k + 1][1] if k + 1 < len(self.funcs) else max(a for a, _ in lines) + 4
            syms.append(struct.pack("<IIIBBH", name_off(name), start | 1, end - start, 0x12, 0, 1))
        for name, start, sz in self.objects:
            syms.append(struct.pack("<IIIBBH", name_off(name), start, sz, 0x11, 0, 1))
        shstr = b"\0.text\0.symtab\0.strtab\0.shstrtab\0"
        symtab = b"".join(syms)
        off_text = 52
        off_sym = off_text + len(text)
        off_str = off_sym + len(symtab)
        off_shs = off_str + len(strtab)
        shoff = (off_shs + len(shstr) + 3) & ~3
        hdr = b"\x7fELF\x01\x01\x01" + b"\0" * 9 + struct.pack(
            "<HHIIIIIHHHHHH", 2, 40, 1, TEXT | 1, 0, shoff, 0x5000000, 52, 0, 0, 40, 5, 4)
        secs = [
            (0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
            (1, 1, 6, TEXT, off_text, len(text), 0, 0, 4, 0),
            (7, 2, 0, 0, off_sym, len(symtab), 3, 1, 4, 16),
            (15, 3, 0, 0, off_str, len(strtab), 0, 0, 1, 0),
            (23, 3, 0, 0, off_shs, len(shstr), 0, 0, 1, 0),
        ]
        body = hdr + bytes(text) + symtab + bytes(strtab) + shstr
        body += b"\0" * (shoff - len(body))
        body += b"".join(struct.pack("<IIIIIIIIII", *s) for s in secs)
        with open(path, "wb") as f:
            f.write(body)

    def program(self, d):
        path = os.path.join(d, "t.elf")
        self.elf(path)
        return thumb.Program(path, listing=self.listing())


def _ldr_lit(reg, at, word_at):
    return f"ldr {reg}, [pc, #0x{(word_at - ((at + 4) & ~3)):x}] @ 0x{word_at:x}"


CASES = []


def case(fn):
    CASES.append(fn)
    return fn


@case
def frames_and_calls(d):
    """push + sub sp sum up; a call adds the callee at the caller's depth; a literal-loaded blx
    is a direct call"""
    c = Code()
    c.func("leaf", ["push {r7, lr}", "pop {r7, pc}"])
    g = (c.at + 3) & ~3
    # g: push 8, sub 16, call leaf by a literal register, return
    c.func("g", ["push {r4, lr}", "sub sp, #0x10", _ldr_lit("r3", g + 4, g + 12), "blx r3",
                 "add sp, #0x10", "pop {r4, pc}", ".word " + hex(c.addr("leaf") | 1)])
    c.func("main", ["push {r7, lr}", f"bl 0x{c.addr('g'):x} <g>", "pop {r7, pc}"])
    p = c.program(d)
    a = stack.Analysis(p)
    depth, _, path = a.depth(c.addr("main"))
    assert stack.Frame(p.by_name["g"], p).max == 24, stack.Frame(p.by_name["g"], p).max
    assert depth == 8 + 24 + 8, (depth, path)
    assert path == ["main", "g", "leaf"], path


@case
def recursion_fails_unless_bounded(d):
    c = Code()
    c.func("r", ["push {r7, lr}", "bl 0x{:x} <r>".format(TEXT), "pop {r7, pc}"])
    p = c.program(d)
    try:
        stack.Analysis(p).depth(c.addr("r"))
    except stack.StackError as e:
        assert "recursion" in str(e)
    else:
        raise AssertionError("recursion not caught")
    d2, _, _ = stack.Analysis(p, allow_recursion={"r": 8}).depth(c.addr("r"))
    assert d2 == 16, d2


@case
def big_frame_through_a_register(d):
    """Rust's ldr r6, =-1664; add sp, r6 takes 1664 B"""
    c = Code()
    f = c.at
    c.func("big", ["push {r4, r5, r6, r7, lr}", _ldr_lit("r6", f + 2, f + 12), "add sp, r6",
                   "nop", "nop", ".word 0xfffff980"])
    p = c.program(d)
    fr = stack.Frame(p.by_name["big"], p)
    assert not fr.dynamic and fr.max == 20 + 1664, (fr.max, fr.dynamic)


@case
def api_calls_resolved_through_a_spill(d):
    """a module's entry gets the API table in r0; spilled, reloaded after a call, and called
    through entry 0x10: that entry's cost, not the deepest"""
    c = Code()
    c.func("helper", ["bx lr"])
    c.func("k6_main", ["push {r7, lr}", "sub sp, #0x8", "str r0, [sp, #0x4]",
                       f"bl 0x{c.addr('helper'):x} <helper>", "ldr r1, [sp, #0x4]", "ldr r2, [r1, #0x10]",
                       "blx r2", "add sp, #0x8", "pop {r7, pc}"])
    p = c.program(d)
    fails, depth = stack.check_module(p, "k6_main", 1000, 900, lambda s: None,
                                      api_costs={0x10: 40, 0x14: 900})
    assert not fails and depth == 16 + 40, (fails, depth)
    fails, depth = stack.check_module(p, "k6_main", 1000, 900, lambda s: None)
    assert depth == 16 + 900, depth


@case
def forbidden_store_and_key(d):
    """a store to a fixed forbidden address fails, one outside passes; a flash key in the
    constants fails"""
    c = Code()
    f = c.at
    c.func("w", [_ldr_lit("r1", f, f + 8), "movs r0, #0x1", "str r0, [r1, #0x10]", "bx lr",
                 ".word 0x40022000"])
    f2 = c.at
    c.func("k", [_ldr_lit("r0", f2, f2 + 4), "bx lr", ".word 0x45670123"])
    p = c.program(d)
    img = writes.Image(p)
    rules = {"forbid_stores": [(0x40022004, 0x40022400, "flash", set())]}
    assert writes.check(img, rules, lambda s: None), "the store at 0x40022010 passed"
    rules = {"forbid_stores": [(0x40022100, 0x40022400, "flash", set())]}
    assert not writes.check(img, rules, lambda s: None)
    assert writes.check(img, {"forbid_words": [(0x45670123, "key 1")]}, lambda s: None)


@case
def conditional_store_in_it_block(d):
    """movne r0, #k; strne r0, [r1]: the store's value is k"""
    c = Code()
    f = c.at
    c.func("it", [_ldr_lit("r1", f, f + 12), "cmp r2, #0x0", "itt ne", "movne r0, #0x5",
                  "strne r0, [r1]", "bx lr", ".word 0x40000010"])
    p = c.program(d)
    img = writes.Image(p)
    seen = []
    rules = {"store_values": [{"addr": 0x40000010, "label": "reg", "min": 1,
                               "test": lambda v: seen.append(v) or (None if v == 5 else "not 5")}]}
    assert not writes.check(img, rules, lambda s: None) and seen == [5], seen


def main():
    bad = 0
    with tempfile.TemporaryDirectory() as d:
        for fn in CASES:
            try:
                fn(d)
                print(f"ok   {fn.__name__}")
            except Exception as e:  # noqa: BLE001 - report every case
                bad += 1
                print(f"FAIL {fn.__name__}: {type(e).__name__}: {e}")
    print(f"{len(CASES) - bad} of {len(CASES)} self-tests passed")
    return 1 if bad else 0
