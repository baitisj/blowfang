"""What a built image can write, read from its machine code (tools/fwcheck/README.md): the
stores whose address the register-following knows, the constants it carries, and who calls
whom, checked against a target's rules (tools/fwcheck/targets.py).

The rules say what must never happen (a store into the MCU's flash controller, a write command
to the SPI flash, an unlock key anywhere in the image, the RF chip's bus driven from outside its
driver) and what must always happen (every register write through the receive-only gate). Each
rule also says what it must have seen to mean anything: a rule that found nothing to look at
fails, because a check that sees nothing proves nothing.
SPDX-License-Identifier: MIT
"""
import re

from . import thumb
from .thumb import reg, imm, reglist
from .stack import Analysis

STORES = {
    "str": 4,
    "strb": 1,
    "strh": 2,
    "strd": 8,
    "stm": 4,
    "stmia": 4,
    "stmea": 4,
}


class Store:
    __slots__ = ("func", "ins", "addr", "value", "width")

    def __init__(self, func, ins, addr, value, width):
        self.func, self.ins, self.addr, self.value, self.width = func, ins, addr, value, width

    def where(self):
        v = "?" if self.value is None else f"0x{self.value:x}"
        a = "?" if self.addr is None else f"0x{self.addr:08x}"
        return f"{self.func}: {self.ins!r} (store {v} to {a})"


def mem_addr(state, op):
    """address of a [rN, #k] / [rN] / [rN, rM] / [rN, #k]! operand, or None; post-indexed
    "[rN], #k" stores at rN (the caller passes just "[rN]")"""
    m = thumb.MEM.match(op)
    if not m:
        return None
    base = state.get(reg(m.group(1)))
    if base is None or thumb.is_token(base):
        return None                  # unknown, or a stand-in (the followed stack, the API table)
    off = m.group(2)
    if not off:
        return base
    k = imm(off)
    if k is None:
        r = state.get(reg(off.split(",")[0]))
        if r is None:
            return None
        sh = re.search(r"lsl #(\d+)", off)
        k = r << int(sh.group(1)) if sh else r
    return (base + k) & 0xFFFFFFFF


def stores_in(name, walked):
    out = []
    for ins, state in walked:
        b = ins.base
        if b not in STORES or not ins.ops:
            continue
        if b in ("stm", "stmia", "stmea"):
            base = reg(ins.ops[0].rstrip("!"))
            a = state.get(base)
            for k, r in enumerate(reglist(ins.ops[-1])):
                out.append(Store(name, ins, None if a is None else a + 4 * k, state.get(r), 4))
            continue
        mem = next((o for o in ins.ops if o.startswith("[")), None)
        if mem is None:
            continue
        a = mem_addr(state, mem.rstrip("!"))
        if b == "strd":
            out.append(Store(name, ins, a, state.get(reg(ins.ops[0])), 4))
            out.append(Store(name, ins, None if a is None else a + 4, state.get(reg(ins.ops[1])), 4))
        else:
            out.append(Store(name, ins, a, state.get(reg(ins.ops[0])), STORES[b]))
    return out


class Image:
    """one ELF, read once: functions, every store, every call with the registers at it"""

    def __init__(self, prog):
        self.prog = prog
        self.stores = []
        self.calls = []          # (caller name, insn, target address or None, state)
        self.values = []         # (function name, insn, value) for every constant a register gets
        for f in prog.functions.values():
            if f.start in prog.outlined or not f.insns:
                continue
            walked = thumb.walk(f, prog.elf, prog)
            self._take(f.name, walked)
        self.analysis = Analysis(prog)

    def _take(self, name, walked, inner=False):
        prog = self.prog
        self.stores += stores_in(name, walked)
        for ins, state in walked:
            after = thumb.step(state, ins, prog.elf, prog)
            for d in thumb.dests(ins):
                if d in after:
                    self.values.append((name, ins, after[d]))
            frag = None if inner else thumb.fragment(prog, ins)
            if frag is not None:
                seq, _ = thumb.run_fragment(state, frag, prog.elf, prog)
                self._take(name, seq, inner=True)
                continue
            t = None
            f0 = prog.by_name.get(name)
            if f0 is not None and thumb.far_branch(ins, f0):
                continue
            if ins.base == "bl" or (ins.base == "b" and not ins.cond):
                t = ins.target()
                f = prog.function_at(t) if t is not None else None
                if ins.base == "b" and (f is None or f.start != t or f.name == name):
                    continue
            elif ins.base in ("blx", "bx") and ins.ops and reg(ins.ops[0]) != "lr":
                v = state.get(reg(ins.ops[0]))
                t = None if v is None else v & ~1
            else:
                continue
            self.calls.append((name, ins, t, state))

    def name(self, a):
        return self.prog.function_at(a).name if self.prog.function_at(a) else f"0x{a:08x}"


def check(img, rules, out):
    """run a target's write rules; returns the list of failures (strings)"""
    prog, fails = img.prog, []

    def fail(msg):
        fails.append(msg)

    known = [s for s in img.stores if s.addr is not None]
    need = rules.get("min_known_stores", 1)
    out(f"  stores: {len(img.stores)}, {len(known)} with an address the code fixes")
    if len(known) < need:
        fail(f"only {len(known)} stores with a known address (expected {need} or more): the following saw too little")

    for lo, hi, label, allowed in rules.get("forbid_stores", ()):
        hits = [s for s in known if lo <= s.addr < hi and s.func not in allowed]
        ok = [s for s in known if lo <= s.addr < hi and s.func in allowed]
        for s in hits:
            fail(f"store into {label}: {s.where()}")
        out(f"  {label} 0x{lo:08x}-0x{hi - 1:08x}: {len(hits)} forbidden stores"
            + (f", {len(ok)} allowed ({', '.join(sorted(allowed))})" if ok else ""))

    for addr, label, mask in rules.get("masked_stores", ()):
        seen = [s for s in img.stores if s.addr == addr]
        for s in seen:
            if s.value is None:
                fail(f"{label}: a value the code doesn't fix: {s.where()}")
            elif s.value & mask:
                fail(f"{label}: bits 0x{s.value & mask:x}: {s.where()}")
        out(f"  {label} (0x{addr:08x}): {len(seen)} stores, none with bits 0x{mask:x}")

    for spec in rules.get("store_values", ()):
        addr, label, test, need = spec["addr"], spec["label"], spec["test"], spec.get("min", 1)
        if isinstance(test, str):
            from .targets import CHECKS
            test = CHECKS[test]
        seen = [s for s in known if s.addr == addr]
        for s in seen:
            msg = test(s.value)
            if msg:
                fail(f"{label}: {msg}: {s.where()}")
        out(f"  {label} (0x{addr:08x}): {len(seen)} stores, each value checked")
        if len(seen) < need:
            fail(f"{label}: saw {len(seen)} stores to 0x{addr:08x}, expected {need} or more")

    words = list(prog.elf.words())
    for value, label in rules.get("forbid_words", ()):
        hits = [f"0x{a:08x}" for a, w in words if w == value]
        hits += [f"{n}: {i!r}" for n, i, v in img.values if v == value]
        for h in hits:
            fail(f"{label} (0x{value:08x}) in the image: {h}")
        out(f"  {label} 0x{value:08x}: {'absent' if not hits else f'{len(hits)} places'}")

    syms = [s.name for s in prog.elf.symbols]
    for pat, label in rules.get("forbid_symbols", ()):
        hits = [n for n in syms if re.search(pat, n)]
        for h in hits:
            fail(f"{label}: symbol {h} is linked in")
        out(f"  no {label} ({pat}): {'none' if not hits else ', '.join(hits)}")

    for spec in rules.get("sinks", ()):
        _sink(img, known, spec, fail, out)

    for callee, allowed in rules.get("callers_only", {}).items():
        f = prog.by_name.get(callee)
        if f is None:
            fail(f"callers_only: {callee} isn't in the image")
            continue
        callers = sorted({c for c, ins, t, st in img.calls if t == f.start})
        bad = [c for c in callers if c not in allowed]
        for c in bad:
            fail(f"{callee} called from {c} (only {', '.join(allowed)} may)")
        if f.start in img.analysis.escaped:
            fail(f"{callee}'s address escapes (a pointer could reach it from anywhere)")
        out(f"  {callee}: called only from {', '.join(callers) or 'nothing'}")
        if not callers:
            fail(f"{callee}: no caller found: the check saw nothing")

    for fname, guard, sink in rules.get("guarded", ()):
        _guarded(img, fname, guard, sink, fail, out)

    for spec in rules.get("arg_rules", ()):
        _arg_rule(img, spec, fail, out)
    return fails


def _sink(img, known, spec, fail, out):
    """a register only some functions store to, with only some known values (and the values
    passed to those functions, where the caller fixes them, checked the same)"""
    addr, label, writers, ok = spec["addr"], spec["label"], set(spec["writers"]), spec.get("values")
    bad_vals = spec.get("forbid_values", set())
    seen = [s for s in known if s.addr == addr]
    for s in seen:
        if s.func not in writers:
            fail(f"{label} written outside {', '.join(sorted(writers))}: {s.where()}")
        if s.value is not None and (s.value in bad_vals or (ok is not None and s.value not in ok)):
            fail(f"{label}: value 0x{s.value:x} not allowed: {s.where()}")
    out(f"  {label} (0x{addr:08x}): {len(seen)} stores, all in {', '.join(sorted(writers))}")
    if not seen:
        fail(f"{label}: no store to 0x{addr:08x} seen: the check saw nothing")
    arg = spec.get("arg")
    if arg is None:
        return
    targets = {img.prog.by_name[w].start for w in writers if w in img.prog.by_name}
    n_known = n_calls = 0
    for caller, ins, t, st in img.calls:
        if t not in targets:
            continue
        n_calls += 1
        v = st.get(f"r{arg}")
        if v is None:
            continue
        n_known += 1
        v &= spec.get("arg_mask", 0xFFFFFFFF)
        if v in bad_vals or (ok is not None and v not in ok):
            fail(f"{label}: {img.name(t)}(0x{v:x}) from {caller}: {ins!r}")
    out(f"  {label}: {n_calls} calls to its writers, {n_known} with the byte fixed by the caller, all allowed")
    if not n_known and spec.get("min_known_args", 1):
        fail(f"{label}: no call with a known byte seen: the check saw nothing")


def _guarded(img, fname, guard, sink, fail, out):
    """in fname, every path from the start to a call of sink passes a call of guard"""
    prog = img.prog
    f = prog.by_name.get(fname)
    g, s = prog.by_name.get(guard), prog.by_name.get(sink)
    if f is None or g is None or s is None:
        fail(f"guarded: {fname}/{guard}/{sink} not all in the image")
        return
    walked = thumb.walk(f, prog.elf, prog)
    states = {ins.addr: st for ins, st in walked}
    succ, _ = thumb.successors(f)

    def target(i):
        ins = f.insns[i]
        if ins.base == "bl" or (ins.base == "b" and not ins.cond):
            return ins.target()
        if ins.base in ("blx", "bx") and ins.ops:
            v = states.get(ins.addr, {}).get(reg(ins.ops[0]))
            return None if v is None else v & ~1
        return None

    sinks = [i for i in range(len(f.insns)) if target(i) == s.start]
    guards = {i for i in range(len(f.insns)) if target(i) == g.start}
    seen, stack, reach = {0}, [0], False
    while stack:
        i = stack.pop()
        if i in guards:
            continue
        if i in sinks:
            reach = True
            break
        for j in succ.get(i, ()):
            if j not in seen:
                seen.add(j)
                stack.append(j)
    if not sinks:
        fail(f"{fname}: no call of {sink} found: the check saw nothing")
    elif not guards:
        fail(f"{fname}: calls {sink} but never {guard}")
    elif reach:
        fail(f"{fname}: a path reaches {sink} without passing {guard}")
    out(f"  {fname}: {len(sinks)} calls of {sink}, every path through {guard} first")


def _arg_rule(img, spec, fail, out):
    """calls of callee whose argument is one of values come only from callers; a call whose
    argument isn't known comes only from a function in unknown_ok, which names the constant table
    the argument comes from (checked here to hold none of the values) or says why it's safe"""
    prog = img.prog
    f = prog.by_name.get(spec["callee"])
    if f is None:
        fail(f"arg_rules: {spec['callee']} isn't in the image")
        return
    arg, values, callers = spec["arg"], set(spec["values"]), set(spec["callers"])
    unknown_ok = spec.get("unknown_ok", {})
    for caller, why in unknown_ok.items():
        for sym, width in (why if isinstance(why, list) else []):
            s = prog.symbol(sym)
            raw = prog.elf.read(s.value, s.size) if s else None
            if raw is None:
                fail(f"{spec['label']}: table {sym} (for {caller}) isn't in the image")
                continue
            vals = [int.from_bytes(raw[k:k + width], "little") for k in range(0, len(raw) - width + 1, width)]
            bad = sorted(set(vals) & values)
            if bad:
                fail(f"{spec['label']}: table {sym} holds {', '.join(hex(b) for b in bad)}")
            out(f"  {sym} (for {caller}'s computed {f.name} argument): {len(vals)} entries, none of them")
    # wrappers: functions that pass their own argument straight on to callee (bk.c's out(pin,
    # level)): their callers are checked instead, as if they called callee
    targets = {f.start}
    wrappers = set(spec.get("wrappers", ()))
    for a, g in prog.functions.items():
        if g.name in wrappers:
            targets.add(a)
    hits = unknown = 0
    for caller, ins, t, st in img.calls:
        if t not in targets or (caller in wrappers and t == f.start):
            continue
        v = st.get(f"r{arg}")
        if v is None:
            unknown += 1
            if caller not in unknown_ok and caller not in callers:
                fail(f"{spec['label']}: {f.name} from {caller} with an argument the code doesn't fix: {ins!r}")
        elif v in values:
            hits += 1
            if caller not in callers:
                fail(f"{spec['label']}: {f.name}(0x{v:x}) from {caller}: {ins!r}")
    out(f"  {spec['label']}: {hits} calls with those arguments, all from {', '.join(sorted(callers))};"
        f" {unknown} with a computed argument, from {', '.join(sorted(set(unknown_ok) | callers))} only")
    if not hits:
        fail(f"{spec['label']}: none of the expected calls seen: the check saw nothing")
