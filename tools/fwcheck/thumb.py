"""Thumb code (ARMv6-M and ARMv7-M) read from llvm-objdump's disassembly, one function at a time,
with what each register holds when it can be known: the constant-following that the stack and
write checks share (tools/fwcheck/README.md).

The model is deliberately small. Inside one function, a register's value is known after a literal
load (ldr rX, [pc, #n]: the word read from the image), a move of a constant (movs, movw, movt,
mvn), a copy of a known register, and add/sub/orr/and/bic/eor/lsl/lsr/uxt of known values
(add rX, pc gives the position-independent modules' addresses). Everything is forgotten at a
branch target (a path we didn't follow may arrive there), r0-r3, r12 and lr after a call, and any
register an instruction writes that the model doesn't know. So a known value is a fact about
every path to that instruction; an unknown one is just unknown.
SPDX-License-Identifier: MIT
"""
import re
import subprocess

from .elf import Elf

REGS = ("r0", "r1", "r2", "r3", "r4", "r5", "r6", "r7", "r8", "r9", "r10", "r11", "r12", "sp", "lr", "pc")
ALIAS = {
    "sb": "r9",
    "sl": "r10",
    "fp": "r11",
    "ip": "r12",
}
CONDS = ("eq", "ne", "cs", "hs", "cc", "lo", "mi", "pl", "vs", "vc", "hi", "ls", "ge", "lt", "gt", "le", "al")
CALL_CLOBBER = ("r0", "r1", "r2", "r3", "r12", "lr")
LINE = re.compile(r"^\s*([0-9a-f]+):\s+(.*)$")
FUNC_HDR = re.compile(r"^([0-9a-f]+) <(.+)>:$")
TARGET = re.compile(r"0x([0-9a-f]+)(?: <[^>]*>)?")
IMM = re.compile(r"^#(-?)(0x[0-9a-f]+|\d+)$")
MEM = re.compile(r"^\[(\w+)(?:,\s*(.+?))?\](!?)$")
DATA_HEX = re.compile(r"^([0-9a-f]{2} ){1,3}[0-9a-f]{2}(\s|$)")
# mnemonics that write no general register (beyond a base's writeback, handled apart)
NO_DEST = {
    "str",
    "strb",
    "strh",
    "strd",
    "strex",
    "stm",
    "stmia",
    "stmea",
    "stmdb",
    "stmfd",
    "push",
    "cmp",
    "cmn",
    "tst",
    "teq",
    "b",
    "bl",
    "blx",
    "bx",
    "cbz",
    "cbnz",
    "it",
    "ite",
    "itt",
    "itte",
    "itet",
    "ittt",
    "itee",
    "iteee",
    "itttt",
    "nop",
    "dsb",
    "dmb",
    "isb",
    "cpsid",
    "cpsie",
    "msr",
    "wfi",
    "wfe",
    "sev",
    "bkpt",
    "svc",
    "udf",
    "vstr",
    "vpush",
    "vstm",
    "vstmia",
    "vstmdb",
    "vcmp",
    "vcmpe",
    "vmsr",
    "tbb",
    "tbh",
    "pld",
    "yield",
}


def reg(s):
    s = s.strip().lower()
    return ALIAS.get(s, s)


def imm(s):
    m = IMM.match(s.strip())
    if not m:
        return None
    v = int(m.group(2), 0)
    return -v if m.group(1) else v


def split_ops(s):
    """operands at top-level commas: "r0, [r1, #4]" -> ["r0", "[r1, #4]"]"""
    out, depth, cur = [], 0, ""
    for ch in s:
        if ch in "[{":
            depth += 1
        elif ch in "]}":
            depth -= 1
        if ch == "," and depth == 0:
            out.append(cur.strip())
            cur = ""
        else:
            cur += ch
    if cur.strip():
        out.append(cur.strip())
    return out


def reglist(s):
    """"{r4, r5, r7, lr}" or "{d8-d9}" -> ["r4", "r5", "r7", "lr"] / ["d8", "d9"]"""
    out = []
    for part in s.strip("{} ").split(","):
        part = part.strip()
        if "-" in part:
            a, b = part.split("-")
            pre = a.rstrip("0123456789")
            out += [f"{pre}{i}" for i in range(int(a[len(pre):]), int(b[len(pre):]) + 1)]
        elif part:
            out.append(reg(part))
    return out


class Insn:
    __slots__ = ("addr", "text", "mnem", "base", "cond", "ops", "comment", "data")

    def __init__(self, addr, text):
        self.addr = addr
        self.text = text
        code, _, comment = text.partition("@")
        self.comment = comment.strip()
        code = code.strip()
        self.data = bool(DATA_HEX.match(code)) or code.startswith(".")
        parts = code.split(None, 1)
        self.mnem = parts[0].lower() if parts else ""
        self.ops = split_ops(parts[1]) if len(parts) > 1 else []
        self.base, self.cond = split_mnem(self.mnem)

    def target(self):
        """a branch's or call's absolute target"""
        for o in self.ops:
            m = TARGET.search(o)
            if m:
                return int(m.group(1), 16)
        return None

    def literal_addr(self):
        """for ldr rX, [pc, #n]: the address objdump worked out (in its comment)"""
        m = TARGET.search(self.comment)
        return int(m.group(1), 16) if m else None

    def __repr__(self):
        return f"{self.addr:08x}: {self.text}"


FLAG_S = ("add", "sub", "mov", "mvn", "orr", "orn", "and", "eor", "bic", "lsl", "lsr", "asr", "ror", "rsb",
          "adc", "sbc", "mul", "neg", "mla", "umull", "smull", "rrx")


def split_mnem(m):
    """"addseq.w" -> ("add", "eq"): the operation without flags, width or condition"""
    m = m.split(".")[0]
    if m in ("bl", "blx", "bx", "b") or m.startswith("it"):
        return m, None
    for base in ("blx", "bl", "bx", "b"):
        if m.startswith(base) and m[len(base):] in CONDS:
            return base, m[len(base):]

    def plain(x):
        if x.endswith("s") and x[:-1] in FLAG_S:
            return x[:-1]
        return x
    p = plain(m)
    if p != m or m in FLAG_S:
        return p, None
    if len(m) > 2 and m[-2:] in CONDS:
        q = plain(m[:-2])
        if q in FLAG_S or q in KNOWN:
            return q, m[-2:]
    return m, None


KNOWN = {
    "ldr",
    "ldrb",
    "ldrh",
    "ldrsb",
    "ldrsh",
    "ldrd",
    "str",
    "strb",
    "strh",
    "strd",
    "push",
    "pop",
    "cmp",
    "cmn",
    "tst",
    "teq",
    "movw",
    "movt",
    "uxtb",
    "uxth",
    "sxtb",
    "sxth",
    "ldm",
    "stm",
    "ubfx",
    "sbfx",
    "bfi",
    "bfc",
    "clz",
    "rev",
    "udiv",
    "sdiv",
    "vmov",
    "vpop",
    "vpush",
}


class Function:
    def __init__(self, name, start, end):
        self.name, self.start, self.end = name, start, end
        self.insns = []

    def __repr__(self):
        return f"<{self.name} {self.start:08x}-{self.end:08x}>"


class Program:
    """an ELF's functions, their instructions, and per-instruction register knowledge"""

    def __init__(self, elf_path, objdump="llvm-objdump", listing=None, mcpu=None):
        """mcpu: the core, for ELFs without .ARM.attributes (the modules' link scripts drop them,
        and llvm-objdump then can't decode Thumb-2)"""
        self.elf = Elf(elf_path)
        args = [objdump, "-d", "--no-show-raw-insn"] + ([f"--mcpu={mcpu}"] if mcpu else []) + [elf_path]
        text = listing if listing is not None else subprocess.run(args, check=True, capture_output=True,
                                                                  text=True).stdout

        funcs = self.elf.functions()
        starts = sorted(funcs)
        self.functions = {}
        for i, a in enumerate(starts):
            name, size = funcs[a]
            end = a + size if size else (starts[i + 1] if i + 1 < len(starts) else a)
            self.functions[a] = Function(name, a, end)
        self._demangle()
        self.by_name = {f.name: f for f in self.functions.values()}
        self._attach(text, starts)
        # the machine outliner's fragments: pieces of their callers' code, run with the callers'
        # registers (and free to change any of them), so they are followed in place
        self.outlined = {a: f for a, f in self.functions.items() if f.name.startswith("OUTLINED_FUNCTION")}
        for f in self.functions.values():
            f.prog = self

    def _demangle(self):
        """Rust's (and C++'s) symbol names read as source paths, aura::app::pager::run_module,
        so settings name them without the build hash. A demangled name two functions share keeps
        its mangled form."""
        fs = [f for f in self.functions.values() if f.name.startswith(("_R", "_ZN"))]
        if not fs:
            return
        try:
            r = subprocess.run(["llvm-cxxfilt"], input="\n".join(f.name for f in fs) + "\n",
                               check=True, capture_output=True, text=True)
        except (OSError, subprocess.CalledProcessError):
            return
        pretty = r.stdout.splitlines()
        if len(pretty) != len(fs):
            return
        count = {}
        for p in pretty:
            count[p] = count.get(p, 0) + 1
        for f, p in zip(fs, pretty):
            f.mangled = f.name
            if count[p] == 1:
                f.name = p

    def _attach(self, text, starts):
        import bisect
        for line in text.splitlines():
            m = LINE.match(line)
            if not m:
                continue
            addr = int(m.group(1), 16)
            i = bisect.bisect_right(starts, addr) - 1
            if i < 0:
                continue
            f = self.functions[starts[i]]
            if addr >= f.end:
                continue
            ins = Insn(addr, m.group(2))
            if "<unknown>" in ins.text:
                raise ValueError(f"{self.elf.path}: {f.name}: llvm-objdump couldn't decode the instruction at"
                                 f" 0x{addr:08x} (pass the core: mcpu)")
            if not ins.data and ins.mnem:
                f.insns.append(ins)

    def symbol(self, name):
        """an ELF symbol by its name, or by its demangled name (Rust statics: aura::app::pager::MOD_API)"""
        s = self.elf.symbol(name)
        if s is not None or "::" not in name:
            return s
        if not hasattr(self, "_pretty_syms"):
            mangled = [y for y in self.elf.symbols if y.name.startswith(("_R", "_ZN"))]
            pretty = []
            try:
                pretty = subprocess.run(["llvm-cxxfilt"], input="\n".join(y.name for y in mangled) + "\n",
                                        check=True, capture_output=True, text=True).stdout.splitlines()
            except (OSError, subprocess.CalledProcessError):
                pass
            self._pretty_syms = dict(zip(pretty, mangled)) if len(pretty) == len(mangled) else {}
        return self._pretty_syms.get(name)

    def function_at(self, addr):
        return self.functions.get(addr & ~1)


def branch_targets(f):
    out = set()
    for ins in f.insns:
        if ins.base in ("b", "cbz", "cbnz") or far_branch(ins, f):
            t = ins.target()
            if t is not None and f.start <= t < f.end:
                out.add(t)
        if ins.base in ("tbb", "tbh"):
            out.add(None)          # a jump table: every later instruction may be a target
    return out


def dests(ins):
    """the general registers an instruction writes (besides writeback)"""
    b = ins.base
    if b in NO_DEST or b.startswith("it") or not ins.ops:
        return []
    if b in ("pop", "ldm", "ldmia", "ldmfd", "ldmdb"):
        lst = ins.ops[-1] if ins.ops[-1].startswith("{") else ""
        return [r for r in reglist(lst) if r in REGS]
    if b in ("ldrd", "ldrexd", "umull", "smull", "umlal", "smlal", "vmov") and len(ins.ops) >= 2:
        return [reg(o) for o in ins.ops[:2] if reg(o) in REGS]
    d = reg(ins.ops[0])
    return [d] if d in REGS else []


def writeback(ins):
    """the base register an addressing mode writes back, or None"""
    if any(o.endswith("!") for o in ins.ops):
        m = MEM.match(next(o for o in ins.ops if o.endswith("!")))
        if m:
            return reg(m.group(1))
        return reg(ins.ops[0].rstrip("!"))
    for i, o in enumerate(ins.ops):
        if o.startswith("[") and o.endswith("]") and i + 1 < len(ins.ops) and "," not in o:
            return reg(MEM.match(o).group(1)) if MEM.match(o) else None
    return None


MASK = 0xFFFFFFFF


def operand_value(state, o):
    v = imm(o)
    if v is not None:
        return v & MASK
    r = reg(o)
    return state.get(r)


def fragment(prog, ins):
    """the outliner fragment a bl/b goes to, or None"""
    if prog is None or ins.base not in ("bl", "b") or ins.cond:
        return None
    return prog.outlined.get(ins.target())


def run_fragment(state, frag, elf, prog):
    """[(insn, state before)] through an outliner fragment, entered with the caller's state"""
    out, s = [], dict(state)
    for ins in frag.insns:
        out.append((ins, s))
        s = step(s, ins, elf, prog)
        if ends_flow(ins) or ins.base in ("bl", "blx") or (ins.base == "b" and not ins.cond):
            if ins.base in ("b", "bx", "bl", "blx"):
                for r in CALL_CLOBBER:
                    s.pop(r, None)
            break
    return out, s


# A RAM module gets the base's API table as an argument. Its address is unknown when the module
# is checked, so it stands in as API_BASE (no real address on these radios), and a word loaded
# from API_BASE + n as API_FN + n: a call through that register is a call to the table's entry n.
API_BASE = 0xA5A00000
API_FN = 0xA5B00000
API_SPAN = 0x10000


# A function's stack, when its argument registers are followed (module_entry_states): sp starts
# at SP_BASE and the words stored at sp-relative addresses are kept as "m<address>" entries, so a
# register spilled to the stack (the API table pointer, mostly) comes back on its reload.
SP_BASE = 0x7F000000
SP_SPAN = 0x10000


def stack_addr(v):
    return v is not None and SP_BASE - SP_SPAN <= v <= SP_BASE


def is_token(v):
    """a stand-in value (API table, its entries, the followed stack), not a real address"""
    return v is not None and (API_BASE <= v < API_FN + API_SPAN or stack_addr(v))


def _slot(state, op):
    m = MEM.match(op)
    if not m or m.group(3):
        return None
    base = state.get(reg(m.group(1)))
    off = imm(m.group(2)) if m.group(2) else 0
    if not stack_addr(base) or off is None:
        return None
    return f"m{base + off:x}"


def _stack_effects(state, ins, s):
    """sp and the stack slots after ins, for a state that follows sp (SP_BASE)"""
    b, ops = ins.base, ins.ops
    sp = state.get("sp")
    if b == "push" and sp is not None:
        lst = reglist(ops[-1])
        for i, r in enumerate(lst):
            k = f"m{sp - 4 * len(lst) + 4 * i:x}"
            if state.get(r) is not None:
                s[k] = state[r]
            else:
                s.pop(k, None)
        s["sp"] = sp - 4 * len(lst)
    elif b == "pop" and sp is not None:
        lst = reglist(ops[-1])
        for i, r in enumerate(lst):
            v = state.get(f"m{sp + 4 * i:x}")
            if r in REGS and r not in ("sp", "pc"):
                if v is not None:
                    s[r] = v
                else:
                    s.pop(r, None)
        s["sp"] = sp + 4 * len(lst)
    elif b in ("str", "strb", "strh") and len(ops) == 2:
        k = _slot(state, ops[1])
        if k is not None:
            a = int(k[1:], 16)
            v = state.get(reg(ops[0]))
            if b == "str" and v is not None and a % 4 == 0:
                s[k] = v
            else:
                s.pop(f"m{a & ~3:x}", None)
                s.pop(f"m{(a + 3) & ~3:x}", None) if a % 4 else None
                s.pop(k, None)
        # A store the state can't place is taken to miss the followed slots: those hold the
        # registers the compiler saved (the API table pointer); code that writes over its own
        # saved registers is broken in ways no stack count covers.


def api_entry(v):
    """the API table offset a register value calls, or None"""
    return v - API_FN if v is not None and API_FN <= v < API_FN + API_SPAN else None


def step(state, ins, elf, prog=None):
    """state (reg -> value) after ins; state before is not changed"""
    frag = fragment(prog, ins)
    if frag is not None:
        _, after = run_fragment(state, frag, elf, None)
        for r in CALL_CLOBBER:
            after.pop(r, None)
        return after
    s = dict(state)
    b, ops = ins.base, ins.ops
    known = None
    if ins.cond and ins.base not in ("b", "bl", "bx"):
        # conditional (inside an IT block): the write may or may not happen
        for d in dests(ins):
            s.pop(d, None)
        return s
    try:
        if b == "ldr" and len(ops) == 2 and ops[1].startswith("[pc"):
            a = ins.literal_addr()
            known = elf.word(a) if a is not None else None
        elif b in ("mov", "movw") and len(ops) == 2:
            known = operand_value(state, ops[1])
            if b == "movw" and known is not None:
                known &= 0xFFFF
        elif b == "mvn" and len(ops) == 2:
            v = operand_value(state, ops[1])
            known = None if v is None else (~v) & MASK
        elif b == "movt" and len(ops) == 2:
            lo, hi = state.get(reg(ops[0])), imm(ops[1])
            known = None if lo is None or hi is None else ((lo & 0xFFFF) | (hi << 16)) & MASK
        elif b == "adr" and ops:
            known = TARGET.search(ins.comment or "") and int(TARGET.search(ins.comment).group(1), 16)
            known = known or None
        elif b in ("add", "sub", "orr", "and", "bic", "eor", "lsl", "lsr", "rsb", "orn") and len(ops) in (2, 3):
            if len(ops) == 2:
                x, y = state.get(reg(ops[0])), ops[1]
            else:
                x, y = operand_value(state, ops[1]), ops[2]
            if b == "add" and reg(y) == "pc":
                yv = ins.addr + 4
            elif len(ops) == 3 and reg(ops[1]) == "pc" and b in ("add", "sub"):
                x, yv = (ins.addr + 4) & ~3, operand_value(state, y)
            else:
                yv = operand_value(state, y) if "lsl" not in y and "lsr" not in y else None
            if x is not None and yv is not None:
                known = {
                    "add": lambda p, q: p + q,
                    "sub": lambda p, q: p - q,
                    "rsb": lambda p, q: q - p,
                    "orr": lambda p, q: p | q,
                    "orn": lambda p, q: p | (~q & MASK),
                    "and": lambda p, q: p & q,
                    "bic": lambda p, q: p & ~q,
                    "eor": lambda p, q: p ^ q,
                    "lsl": lambda p, q: p << (q & 31),
                    "lsr": lambda p, q: p >> (q & 31),
                }[b](x, yv) & MASK
        elif b == "ldr" and len(ops) == 2 and MEM.match(ops[1]) and not ops[1].endswith("!"):
            m = MEM.match(ops[1])
            base = state.get(reg(m.group(1)))
            off = imm(m.group(2)) if m.group(2) else 0
            if base is not None and off is not None and API_BASE <= base < API_BASE + API_SPAN:
                known = API_FN + (base - API_BASE) + off
            elif _slot(state, ops[1]) is not None:
                known = state.get(_slot(state, ops[1]))
        elif b in ("uxtb", "uxth") and len(ops) == 2:
            v = state.get(reg(ops[1]))
            known = None if v is None else v & (0xFF if b == "uxtb" else 0xFFFF)
    except (TypeError, KeyError, AttributeError):
        known = None
    ds = dests(ins)
    wb = writeback(ins) if b not in ("push", "pop") else None
    for d in ds:
        s.pop(d, None)
    if wb:
        s.pop(wb, None)
    if b in ("bl", "blx"):
        for r in CALL_CLOBBER:
            s.pop(r, None)
    if known is not None and ds:
        s[ds[0]] = known
    if "sp" in state:
        _stack_effects(state, ins, s)
    return s


def far_branch(ins, f):
    """a bl to an address inside its own function: ARMv6-M code's long jump (clang's tBfar), a
    branch that doesn't come back, not a call"""
    if ins.base != "bl" or ins.cond:
        return False
    t = ins.target()
    return t is not None and f.start < t < f.end


def ends_flow(ins):
    """no fall-through: an unconditional branch or a return"""
    if ins.cond:
        return False
    if ins.base in ("b", "bx"):
        return True
    if ins.base in ("pop", "ldm", "ldmia", "ldmfd") and ins.ops and "pc" in reglist(ins.ops[-1]):
        return True
    if ins.base in ("ldr", "mov") and ins.ops and reg(ins.ops[0]) == "pc":
        return True
    return False


def meet(a, b):
    return {k: v for k, v in a.items() if b.get(k) == v}


def successors(f):
    """({instruction index: [successor indexes]}, leader indexes) for f's instructions"""
    insns = f.insns
    index = {ins.addr: i for i, ins in enumerate(insns)}
    leaders = {0}
    succ = {}
    for i, ins in enumerate(insns):
        nxt = i + 1 if i + 1 < len(insns) else None
        outs = []
        if far_branch(ins, f):
            t = ins.target()
            if t in index:
                outs.append(index[t])
                leaders.add(index[t])
            if nxt is not None:
                leaders.add(nxt)
        elif ins.base in ("b", "cbz", "cbnz"):
            t = ins.target()
            if t in index:
                outs.append(index[t])
                leaders.add(index[t])
            if (ins.cond or ins.base != "b") and nxt is not None:
                outs.append(nxt)
            if nxt is not None:
                leaders.add(nxt)
        elif ins.base in ("tbb", "tbh"):
            outs = list(range(i + 1, len(insns)))
            leaders.update(outs)
        elif ends_flow(ins):
            if nxt is not None:
                leaders.add(nxt)
        elif nxt is not None:
            outs.append(nxt)
        succ[i] = outs
    return succ, leaders


def walk(f, elf, prog=None):
    """[(insn, state before it)] through f: what every path into each instruction agrees on,
    worked out over the function's branches until it settles (a jump table's block may be entered
    from its tbb/tbh with whatever that had)"""
    insns = f.insns
    if not insns:
        return []
    succ, leaders = successors(f)
    starts = sorted(leaders)
    block_of = {}
    blocks = []
    for k, st in enumerate(starts):
        end = starts[k + 1] if k + 1 < len(starts) else len(insns)
        blocks.append((st, end))
        for j in range(st, end):
            block_of[j] = k
    entry = [None] * len(blocks)
    entry[0] = dict(getattr(f, "entry_state", {}))
    work = [0]
    while work:
        k = work.pop()
        st, end = blocks[k]
        state = entry[k]
        for j in range(st, end):
            after = step(state, insns[j], elf, prog)
            if j == end - 1 or succ[j] != [j + 1]:
                for t in succ[j]:
                    if t >= len(insns):
                        continue
                    tb = block_of[t]
                    if blocks[tb][0] != t:
                        continue
                    new = dict(after) if entry[tb] is None else meet(entry[tb], after)
                    if entry[tb] is None or new != entry[tb]:
                        entry[tb] = new
                        work.append(tb)
            state = after
    out = []
    for k, (st, end) in enumerate(blocks):
        state = entry[k] if entry[k] is not None else {}
        pending = {}
        for j in range(st, end):
            ins = insns[j]
            if ins.cond and ins.base not in ("b", "bl", "bx"):
                # inside an IT block: an instruction sees what the earlier ones of its own
                # condition did (movne r0, #k; strne r0, [r1] stores k)
                ex = dict(state)
                ex.update(pending.get(ins.cond, {}))
                out.append((ins, ex))
                cond, ins.cond = ins.cond, None
                try:
                    after = step(ex, ins, elf, prog)
                finally:
                    ins.cond = cond
                mine = pending.setdefault(cond, {})
                for d in dests(ins):
                    if d in after:
                        mine[d] = after[d]
                    else:
                        mine.pop(d, None)
                for c in pending:
                    if c != cond:
                        for d in dests(ins):
                            pending[c].pop(d, None)
            else:
                pending = {}
                out.append((ins, state))
            state = step(state, ins, elf, prog)
    return out
