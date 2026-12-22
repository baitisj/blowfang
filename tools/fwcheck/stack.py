"""Worst-case stack depth of a Thumb image, read from its machine code (tools/fwcheck/README.md).

Each function's frame comes from the instructions that move sp (push, vpush, sub sp, str ...
[sp, #-n]!, and the matching pops), tracked through the function so every call site knows how
deep the caller is at that point. Calls are followed through bl, b.w to another function (a tail
call), and blx/bx through a register whose value is known (tools/fwcheck/thumb.py). A call
through a register that isn't known may reach any function whose address the image keeps
somewhere other than a call (an "escaped" function), unless the target's settings say what it
reaches. A function that moves sp by a register amount (alloca, a variable-length array) or
calls itself, directly or around a loop, stops the check: no number could be trusted.
SPDX-License-Identifier: MIT
"""
import re

from . import thumb
from .thumb import reg, reglist, imm

INDIRECT = "<indirect>"
RANGE = re.compile(r"^r\d+-r\d+$")
MODULE = "<module>"


class StackError(Exception):
    pass


def regs_bytes(lst):
    n = 0
    for r in reglist(lst):
        n += 8 if r.startswith("d") else 4
    return n


def sp_delta(ins, state=None):
    """(bytes the instruction takes from the stack (+) or gives back (-), kind): kind is "dyn" for
    sp moved by a register amount, "restore" for sp set from a frame register, else None. state:
    the registers known before the instruction, for add sp, rN with rN a constant (Rust's big
    frames: ldr r6, =-1664; add sp, r6)"""
    b, ops = ins.base, ins.ops
    if b in ("push", "vpush"):
        return regs_bytes(ops[-1]), None
    if b in ("pop", "vpop"):
        return -regs_bytes(ops[-1]), None
    if b in ("stmdb", "stmfd") and ops and reg(ops[0].rstrip("!")) == "sp" and ops[0].endswith("!"):
        return regs_bytes(ops[-1]), None
    if b in ("ldm", "ldmia", "ldmfd") and ops and reg(ops[0].rstrip("!")) == "sp" and ops[0].endswith("!"):
        return -regs_bytes(ops[-1]), None
    if b in ("str", "strd", "strb", "strh", "vstr") and ops and ops[-1].endswith("!"):
        m = thumb.MEM.match(ops[-1])
        if m and reg(m.group(1)) == "sp":
            v = imm(m.group(2) or "#0") or 0
            return -v, None
    if b in ("ldr", "ldrd") and len(ops) >= 3 and ops[-2].startswith("[sp]"):
        v = imm(ops[-1])
        if v is not None:
            return -v, None
    if b in ("ldr",) and ops and ops[-1].endswith("!") and "[sp" in ops[-1]:
        m = thumb.MEM.match(ops[-1])
        v = imm(m.group(2)) if m and m.group(2) else 0
        return -(v or 0), None
    if b in ("sub", "add", "subw", "addw", "mov") and ops and reg(ops[0]) == "sp":
        src = ops[1] if len(ops) == 3 else ("sp" if len(ops) == 2 and b != "mov" else ops[1] if len(ops) == 2 else "")
        amount = ops[-1]
        v = imm(amount)
        if b == "mov":
            return 0, ("restore" if reg(ops[1]) != "sp" else None)
        if reg(src) != "sp":
            return 0, "restore"
        if v is None and state is not None and state.get(reg(amount)) is not None:
            v = state[reg(amount)]
            v = v - (1 << 32) if v & 0x80000000 else v
        if v is None:
            return 0, "dyn"
        return (v if b.startswith("sub") else -v), None
    if "sp" in [reg(o.rstrip("!")) for o in thumb.dests(ins)] and b not in ("ldr",):
        return 0, "dyn"
    return 0, None


def is_return(ins):
    b = ins.base
    if ins.cond:
        return False
    if b == "bx":
        return True
    if b in ("pop", "ldm", "ldmia", "ldmfd") and "pc" in reglist(ins.ops[-1]):
        return True
    if b == "ldr" and ins.ops and reg(ins.ops[0]) == "pc":
        return True
    if b == "mov" and ins.ops and reg(ins.ops[0]) == "pc":
        return True
    return False


class Frame:
    """one function's stack use and its call sites"""

    def __init__(self, func, prog):
        self.func = func
        self.max = 0
        self.dynamic = []
        self.calls = []      # (offset, kind, target address or None, insn)
        self.escapes = set()
        self._scan(prog)

    def _scan(self, prog):
        f, elf = self.func, prog.elf
        cur, in_epi, pre = 0, False, 0
        at_target = {}
        for ins, state in thumb.walk(f, elf, prog):
            if ins.addr in at_target:
                cur = max(cur, at_target[ins.addr])
            d, kind = sp_delta(ins, state)
            if kind == "dyn" and not ins.cond:
                self.dynamic.append(ins)
            elif kind == "restore":
                if not in_epi:
                    in_epi, pre = True, cur
            elif d and not ins.cond:
                if d > 0:
                    in_epi = False
                    cur += d
                    self.max = max(self.max, cur)
                else:
                    if not in_epi:
                        in_epi, pre = True, cur
                    cur = max(0, cur + d)
            self._calls(ins, state, cur, prog)
            if ins.base in ("b", "cbz", "cbnz") or thumb.far_branch(ins, f):
                t = ins.target()
                if t is not None and f.start <= t < f.end and t > ins.addr:
                    at_target[t] = max(at_target.get(t, 0), cur)
            if thumb.far_branch(ins, f):
                pass
            elif is_return(ins) or self._is_tail(ins, f):
                if in_epi:
                    cur = pre
                in_epi = False
        self.max = max(self.max, cur)

    def _is_tail(self, ins, f):
        if ins.base == "b" and not ins.cond:
            t = ins.target()
            return t is not None and not (f.start <= t < f.end)
        return False

    def _calls(self, ins, state, cur, prog, inner=False):
        b, f = ins.base, self.func
        if thumb.far_branch(ins, f):
            return
        frag = None if inner else thumb.fragment(prog, ins)
        if frag is not None:
            # the fragment's own calls, made with this function's registers at this depth
            seq, _ = thumb.run_fragment(state, frag, prog.elf, prog)
            for fi, fs in seq:
                self._calls(fi, fs, cur, prog, inner=True)
            return
        # escaped functions: an address of a function in a register that something other than a
        # call uses is noted where it is loaded (see Program-wide escapes in Analysis)
        if b == "bl":
            t = ins.target()
            self.calls.append((cur, "direct", t, ins))
        elif b == "blx":
            if ins.ops and ins.ops[0].startswith("0x"):
                self.calls.append((cur, "direct", ins.target(), ins))
            else:
                v = state.get(reg(ins.ops[0])) if ins.ops else None
                if thumb.api_entry(v) is not None:
                    self.calls.append((cur, "api", thumb.api_entry(v), ins))
                elif v is not None:
                    self.calls.append((cur, "direct", v & ~1, ins))
                else:
                    self.calls.append((cur, "indirect", None, ins))
        elif b == "b":
            t = ins.target()
            if t is not None and not (f.start <= t < f.end if not inner else False):
                self.calls.append((cur, "direct", t, ins))
        elif b == "bl" and inner:
            pass
        elif b == "bx" and ins.ops and reg(ins.ops[0]) != "lr":
            v = state.get(reg(ins.ops[0]))
            if thumb.api_entry(v) is not None:
                self.calls.append((cur, "api", thumb.api_entry(v), ins))
            elif v is not None:
                self.calls.append((cur, "direct", v & ~1, ins))
            else:
                self.calls.append((cur, "indirect", None, ins))


def escaped_functions(prog, frames, module=False):
    """functions whose address the image keeps for use other than a direct call: in a data or
    constant word that no literal load turns into a call, or in a register used by something other
    than blx/bx. A position-independent module is linked at 0, where small numbers look like its
    first functions' addresses, so there only an address made from pc (add rX, pc; adr) counts"""
    funcs = prog.functions
    called_lits = set()       # literal-pool addresses consumed only as call targets
    used_lits = set()
    out = set()
    for f in prog.functions.values():
        walked = thumb.walk(f, prog.elf, prog)
        for i, (ins, state) in enumerate(walked):
            after = thumb.step(state, ins, prog.elf, prog)
            if module and not (ins.base == "adr" or (ins.base == "add" and "pc" in [reg(o) for o in ins.ops])):
                continue
            for d in thumb.dests(ins):
                v = after.get(d)
                if v is None or (v & ~1) not in funcs or not (v & 1):
                    continue
                lit = ins.literal_addr() if ins.base == "ldr" else None
                if only_called(walked, i, d):
                    if lit is not None:
                        called_lits.add(lit)
                else:
                    out.add(v & ~1)
                    if lit is not None:
                        used_lits.add(lit)
    if module:
        return out
    for a, w in prog.elf.words():
        if (w & 1) and (w & ~1) in funcs and a not in called_lits:
            out.add(w & ~1)
    return out


def only_called(walked, i, r):
    """after instruction i writes r, is r only ever read as a call/branch target before it's
    overwritten, the path splits, or the function ends?"""
    for ins, _ in walked[i + 1:]:
        uses = reads(ins)
        if ins.base in ("blx", "bx") and ins.ops and reg(ins.ops[0]) == r:
            if ins.base == "bx":
                return True
            continue
        if r in uses:
            return False
        if r in thumb.dests(ins) or (ins.base in ("bl", "blx") and r in thumb.CALL_CLOBBER):
            return True
        if is_return(ins) or (ins.base == "b" and not ins.cond):
            return True
    return True


def reads(ins):
    """registers an instruction may read (generously)"""
    ds = thumb.dests(ins)
    out = set()
    if ins.base in ("pop", "ldm", "ldmia", "ldmfd", "ldmdb", "vpop"):
        m = ins.ops[0].rstrip("!") if len(ins.ops) > 1 else "sp"
        return {reg(m)}
    for k, o in enumerate(ins.ops):
        if k == 0 and ds and o.strip("!") == ds[0] and ins.base not in ("str", "strb", "strh", "strd", "push", "stm",
                                                                         "stmia", "stmdb", "cmp", "tst", "cmn"):
            continue
        for tok in o.replace("[", " ").replace("]", " ").replace("{", " ").replace("}", " ").replace(",", " ").replace(
                "!", " ").split():
            t = reg(tok)
            if t in thumb.REGS:
                out.add(t)
            elif RANGE.match(tok):
                out.update(r for r in reglist("{" + tok + "}") if r in thumb.REGS)
    return out


class Analysis:
    """the whole image: frames, escapes, and depths from chosen roots"""

    def __init__(self, prog, indirect=None, module_call_in=(), allow_recursion=None, module=False, stop=None):
        self.prog = prog
        self.module = module                     # a RAM module: unknown calls go to the base's API
        self.frames = {a: Frame(f, prog) for a, f in prog.functions.items() if f.insns}
        self.escaped = escaped_functions(prog, self.frames, module)
        self.indirect = indirect or {}           # function name -> list of target names, or "api"
        self.module_call_in = set(module_call_in)
        self.allow_recursion = allow_recursion or {}
        self.stop = stop or {}                   # function name -> bytes: not followed (the settings say why)
        self.memo = {}
        self.cut = set()
        self.unresolved = set()
        self.api_depth = 0
        self.api_costs = {}                      # API table offset -> that function's depth
        self.api_calls = [0, 0]                  # module calls into the API: [resolved, not]

    def name(self, a):
        f = self.prog.function_at(a)
        return f.name if f else f"0x{a:08x}"

    def depth(self, addr, stack=(), via_pointer=False, ptrs=()):
        """(deepest path in bytes, deepest path to a module call or None, path names)

        A loop that closes through a call by pointer is cut there (counted in self.cut): any
        function whose address escapes is a possible target of every such call, which loops back
        far more often than the code can. A loop of direct calls is recursion and stops the check
        unless the settings bound it."""
        addr &= ~1
        if addr in self.memo:
            return self.memo[addr]
        fr = self.frames.get(addr)
        if fr is not None and fr.func.name in self.stop:
            return (self.stop[fr.func.name], None, [fr.func.name + " (budget, not followed)"])
        if fr is None:
            self.unresolved.add(addr)
            return (0, None, [self.name(addr) + "?"])
        if addr in stack and (via_pointer or any(ptrs[stack.index(addr) + 1:])):
            self.cut.add((self.name(stack[-1]), fr.func.name))
            return (0, None, [fr.func.name + " (loop through a pointer, cut)"])
        if addr in stack:
            nm = fr.func.name
            if nm in self.allow_recursion:
                return (self.allow_recursion[nm], None, [nm + " (recursion budget)"])
            cyc = " -> ".join(self.name(a) for a in stack[stack.index(addr):]) + " -> " + nm
            raise StackError(f"recursion: {cyc}")
        if fr.dynamic:
            raise StackError(f"{fr.func.name}: sp moved by a register amount at {fr.dynamic[0]!r}")
        best, best_path, mod = fr.max, [fr.func.name], None
        for off, kind, target, ins in fr.calls:
            if kind == "api":
                c = self.api_costs.get(target)
                self.api_calls[c is None] += 1
                d = self.api_depth if c is None else c
                if off + d > best:
                    best, best_path = off + d, [fr.func.name, f"(api +0x{target:x}: {d} B)"]
                continue
            if kind == "direct":
                outs = [target]
            else:
                outs = self.indirect_targets(fr.func.name)
            for t in outs:
                if t == MODULE:
                    mod = max(mod or 0, off)
                    continue
                if t == INDIRECT:
                    self.api_calls[1] += 1
                    d, m, p = self.api_depth, None, ["(api call, entry unknown)"]
                else:
                    d, m, p = self.depth(t, stack + (addr,), via_pointer=kind != "direct",
                                         ptrs=ptrs + (via_pointer,))
                if off + d > best:
                    best, best_path = off + d, [fr.func.name] + p
                if m is not None:
                    mod = max(mod or 0, off + m)
        r = (best, mod, best_path)
        self.memo[addr] = r
        return r

    def indirect_targets(self, fname):
        if fname in self.module_call_in:
            return [MODULE]
        spec = self.indirect.get(fname)
        if spec is None:
            spec = next((v for k, v in self.indirect.items()
                         if k.startswith("re:") and re.search(k[3:], fname)), None)
        if spec == "api" or (spec is None and self.module):
            return [INDIRECT] + sorted(self.escaped)
        if spec is not None and spec != "api":
            out = []
            for n in spec:
                if n.startswith("vtable:"):  # slot n of every Rust vtable: a dyn Trait method call
                    out += vtable_slot(self.prog, int(n[7:], 0))
                    continue
                if n.startswith("re:"):      # every function whose name matches (Rust's generic copies)
                    rx = re.compile(n[3:])
                    hits = [f.start for nm, f in self.prog.by_name.items() if rx.search(nm)]
                    if not hits:
                        raise StackError(f"settings: {fname} -> {n}: matches no function")
                    out += hits
                    continue
                f = self.prog.by_name.get(n)
                if f is None:
                    raise StackError(f"settings: {fname} -> {n}: no such function")
                out.append(f.start)
            return out
        return sorted(self.escaped)


def vector_handlers(prog, sym, count=None):
    """{handler address: [vector numbers]} from the vector table at symbol sym (entry 0 is the
    stack top, 1 Reset). sym may be a list of symbols, each a table of handlers only (cortex-m-rt
    splits its table: __RESET_VECTOR, __EXCEPTIONS, __INTERRUPTS)."""
    if isinstance(sym, (list, tuple)):
        out, words = {}, set()
        for name in sym:
            t = prog.symbol(name)
            if t is None:
                raise StackError(f"no vector table symbol {name}")
            for k in range(t.size // 4):
                w = prog.elf.word(t.value + 4 * k)
                if w and (w & 1):
                    out.setdefault(w & ~1, []).append((name, k))
                words.add(t.value + 4 * k)
        return out, words
    s = prog.symbol(sym)
    if s is None:
        raise StackError(f"no vector table symbol {sym}")
    n = count or s.size // 4
    out = {}
    for k in range(1, n):
        w = prog.elf.word(s.value + 4 * k)
        if w and (w & 1):
            out.setdefault(w & ~1, []).append(k)
    return out, set(range(s.value, s.value + 4 * n, 4))


def vtable_slot(prog, k):
    """the functions at byte offset k of every Rust vtable in the image's constants: rustc lays a
    vtable out as drop_in_place (or 0), size, align, then the trait's methods"""
    if not hasattr(prog, "_vtables"):
        ws = dict(prog.elf.words())
        fs = prog.functions
        isf = lambda x: x is not None and (x & 1) and (x & ~1) in fs  # noqa: E731
        prog._vtables = [a for a, w in ws.items()
                         if (w == 0 or isf(w)) and ws.get(a + 4) is not None and ws[a + 4] < 0x10000
                         and ws.get(a + 8) in (1, 2, 4, 8) and isf(ws.get(a + 12))]
        prog._vtable_words = ws
    out = set()
    for a in prog._vtables:
        w = prog._vtable_words.get(a + k)
        if w is not None and (w & 1) and (w & ~1) in prog.functions:
            out.add(w & ~1)
    return sorted(out)


def table_entries(prog, sym):
    """{offset in the table: function address} for an API table"""
    s = prog.symbol(sym)
    if s is None:
        raise StackError(f"no API table symbol {sym}")
    out = {}
    for a in range(s.value, s.value + s.size, 4):
        w = prog.elf.word(a)
        if w and (w & 1) and prog.function_at(w & ~1) and prog.function_at(w & ~1).start == w & ~1:
            out[a - s.value] = w & ~1
    return out


def module_entry_states(prog, entry, rounds=8):
    """which argument registers hold the API table in each of a module's functions: the entry
    gets it in r0; a function every direct caller passes it to (in the same register) has it too.
    A function whose address is taken gets nothing (its callers aren't all known)."""
    base = {"sp": thumb.SP_BASE}
    for f in prog.functions.values():
        f.entry_state = dict(base)
    first = prog.by_name.get(entry)
    if first is None:
        return
    first.entry_state = dict(base, r0=thumb.API_BASE)
    escaped = escaped_functions(prog, None, module=True)
    for _ in range(rounds):
        seen = {}
        for f in prog.functions.values():
            if not f.insns or f.name.startswith("OUTLINED_FUNCTION"):
                continue
            for ins, state in thumb.walk(f, prog.elf, prog):
                if ins.base != "bl" or thumb.far_branch(ins, f):
                    continue
                t = ins.target()
                g = prog.function_at(t) if t is not None else None
                if g is None or g is first or g.start != t:
                    continue
                args = {r: state[r] for r in ("r0", "r1", "r2", "r3")
                        if state.get(r) is not None and thumb.API_BASE <= state[r] < thumb.API_BASE + thumb.API_SPAN}
                seen[g.start] = args if g.start not in seen else thumb.meet(seen[g.start], args)
        changed = False
        for a, f in prog.functions.items():
            if f is first:
                continue
            new = dict(base, **({} if a in escaped else seen.get(a, {})))
            if new != f.entry_state:
                f.entry_state, changed = new, True
        if not changed:
            break


def table_functions(prog, sym):
    """the functions an API table (a const struct of pointers at symbol sym) points to"""
    s = prog.symbol(sym)
    if s is None:
        raise StackError(f"no API table symbol {sym}")
    out = []
    for a in range(s.value, s.value + s.size, 4):
        w = prog.elf.word(a)
        if w and (w & 1) and prog.function_at(w & ~1) and prog.function_at(w & ~1).start == w & ~1:
            out.append(w & ~1)
    return out


def exception_frame(fpu):
    """what the core pushes on an exception entry: 8 words, 26 with the FPU's context, and up to
    one word of alignment padding"""
    return (104 if fpu else 32) + 4


def check_base(prog, st, out):
    """the image's own stack: Reset's deepest path plus every interrupt level's on top, against
    the room between the statics and the stack top. -> (fails, result dict for its modules)"""
    fails = []
    sym = prog.symbol
    top, bottom = sym(st["top"]), sym(st["bottom"])
    if top is None or bottom is None:
        return [f"stack bounds {st['top']}/{st['bottom']} not in the image"], {}
    room = top.value - bottom.value
    margin = st.get("margin", 64)
    rec = {k: v[0] for k, v in st.get("recursion", {}).items()}
    ind = {k: v[0] for k, v in st.get("indirect", {}).items()}
    stop = {k: v[0] for k, v in st.get("stop", {}).items()}
    a = Analysis(prog, indirect=ind, module_call_in=st.get("module_call_in", ()), allow_recursion=rec,
                 stop=stop)
    try:
        handlers, vec_words = vector_handlers(prog, st["vectors"])
    except StackError as e:
        return [str(e)], {}
    for h in handlers:
        a.escaped.discard(h)
    if st.get("api_table") and prog.symbol(st["api_table"]) is not None:
        # an API function whose address the image keeps only in the API table is called by
        # modules alone: not a target of the base's own calls through pointers
        t = prog.symbol(st["api_table"])
        api = set(table_functions(prog, st["api_table"]))
        kept = {(w & ~1) for a_, w in prog.elf.words()
                if (w & 1) and (w & ~1) in api and not t.value <= a_ < t.value + t.size}
        for f in api - kept:
            a.escaped.discard(f)
    reset = prog.by_name.get(st.get("reset", "Reset"))
    if reset is None:
        return [f"no reset handler {st.get('reset', 'Reset')}"], {}
    for name in list(rec) + list(ind) + list(stop):
        if name.startswith("re:"):
            found = any(re.search(name[3:], n) for n in prog.by_name)
        else:
            found = name in prog.by_name
        if not found and not st.get("optional_names"):
            fails.append(f"settings name {name}, which isn't in the image")
    api_path = []
    try:
        if st.get("api_table"):
            fns = table_functions(prog, st["api_table"])
            if not fns:
                fails.append(f"API table {st['api_table']}: no functions in it")
            deep = max((a.depth(f) for f in fns), default=(0, None, []), key=lambda r: r[0])
            a.api_depth, api_path = deep[0], deep[2]
            a.api_costs = {o: a.depth(fa)[0] for o, fa in table_entries(prog, st["api_table"]).items()}
        d_main, mod_path, path = a.depth(reset.start)
        levels = st.get("levels")
        if levels is None:
            levels = [[prog.function_at(h).name] for h in handlers if h != reset.start]
        isr, isr_rows = 0, []
        frame = exception_frame(st.get("fpu", False))
        named = set()
        for lv in levels:
            deepest, who = 0, ""
            for n in lv:
                optional = n.endswith("?")   # a handler only some builds have
                n = n.rstrip("?")
                f = prog.by_name.get(n)
                if f is None:
                    if not optional:
                        fails.append(f"interrupt level names {n}, which isn't in the image")
                    continue
                named.add(f.start)
                d = a.depth(f.start)[0]
                if d >= deepest:
                    deepest, who = d, n
            isr += frame + deepest
            isr_rows.append(f"{who or '/'.join(lv)} {deepest} + {frame}")
        for h in handlers:
            if h != reset.start and h not in named:
                fails.append(f"vector table handler {prog.function_at(h).name} is in no interrupt level")
    except StackError as e:
        return fails + [str(e)], {}
    if a.unresolved:
        fails.append("calls into code with no function symbol: "
                     + ", ".join(f"0x{x:08x}" for x in sorted(a.unresolved)))
    total = d_main + isr
    reached = len(a.memo)
    out(f"  stack room {room} B ({st['bottom']} 0x{bottom.value:08x} to {st['top']} 0x{top.value:08x}),"
        f" margin {margin}")
    out(f"  deepest from {reset.name}: {d_main} B: " + " > ".join(path))
    out(f"  interrupts on top: {isr} B ({'; '.join(isr_rows)})")
    out(f"  worst case {total} B of {room - margin}: {room - margin - total} B to spare; {reached} functions followed,"
        f" {len(a.escaped)} reachable through pointers")
    skip = st.get("skip_total")
    if skip:
        out(f"  (the whole image's worst case isn't checked: {skip})")
    elif total > room - margin:
        fails.append(f"worst case {total} B is over the room {room - margin} B (room {room} less margin {margin})")
    if reached < st.get("min_functions", 10):
        fails.append(f"only {reached} functions followed: the check saw too little")
    result = {"api_depth": a.api_depth, "api_costs": a.api_costs}
    if st.get("module_call_in"):
        if mod_path is None:
            fails.append(f"no module call found in {', '.join(st['module_call_in'])}: the check saw nothing")
        else:
            mroom = room - margin - isr - mod_path
            result["module_room"] = mroom
            out(f"  a module starts {mod_path} B deep: it has {mroom} B, API calls take up to {a.api_depth} B of it")
            if st.get("api_table"):
                out("  deepest API call: " + " > ".join(api_path))
            if mroom <= 0:
                fails.append(f"a module gets no stack: {mroom} B")
    return fails, result


def check_module(prog, entry, room, api_depth, out, settings=None, api_costs=None):
    """one RAM module: its deepest path from entry, the base's API calls included, within room.
    A call whose table entry is known costs that API function's depth (api_costs), any other
    the deepest of them (api_depth)."""
    settings = settings or {}
    rec = {k: v[0] for k, v in settings.get("recursion", {}).items()}
    if api_costs:
        module_entry_states(prog, entry)
    a = Analysis(prog, allow_recursion=rec, module=True)
    a.api_depth = api_depth
    a.api_costs = dict(api_costs or {})
    f = prog.by_name.get(entry)
    if f is None:
        return [f"no entry {entry}"], 0
    try:
        d, _, path = a.depth(f.start)
    except StackError as e:
        return [str(e)], 0
    fails = []
    if a.unresolved:
        fails.append("calls into code with no function symbol: "
                     + ", ".join(f"0x{x:08x}" for x in sorted(a.unresolved)))
    if d > room:
        fails.append(f"{d} B deep, over the {room} B a module has: " + " > ".join(path))
    return fails, d
