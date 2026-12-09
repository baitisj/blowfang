#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Looks in linked pi32v2 code (the Mini's CPU) for the things the pinned compiler
(pi32v2-llvm 23.1.6-2, -Os) was caught doing on 2026-12-09, the first two proven wrong on
the radio (docs: radios/uv5rmini/README.md "Compiler faults"):

  carry  a 64-bit sum's carry lost. The low words are added, then something that changes the
         flags (seen: a 64-bit pair shift, "r7_r6 >>= 15") runs before the add-with-carry of
         the high words, so the sum is off by a multiple of 2^32:
             r2 = r0 + r2 | r7_r6 >>= 15 | r4 = [sp+12] | r0 = r1 + r4 + c
  spill  a 64-bit pair kept on the stack and only half of it brought back. The low register
         is reloaded, then both are stored again, the high one still holding something else:
             r8 = [sp+80] | [sp+80] = r8 | [sp+84] = r9 | r9 = [sp+84]
  twice  the same pair stored twice in a few instructions with neither register written
         between: seen only next to `spill`, and never in sound code.
  unset  a 64-bit pair stored to the stack whose high register nothing in the function has
         written yet: a 32-bit value widened without its zero, the high half being whatever
         the caller left in that register (and read back later as if it were 0):
             r10 = [r1+0] | [sp+72] = r10 | [sp+76] = r11        (r11 never written before)

Neither shows on a PC build of the same C, so a bit-exact PC twin does not prove a module's
64-bit arithmetic: this look at the code the radio will run does (and a hash from the radio).

    python3 pi32_lint.py a.elf [b.elf ...]      (needs PI32V2_BIN's llvm-objdump)
    python3 pi32_lint.py --listing a.lst        (the text of `llvm-objdump -d --no-show-raw-insn`)
    python3 pi32_lint.py --selftest             no compiler

It reads the disassembly as text, one function at a time, with no model of the CPU beyond
which instructions leave the flags alone (loads, stores, moves, constants). So it knows the
shapes above and no others: an add that has nothing to do with the sum, standing between the
low add and the add-with-carry, would pass as the carry's maker. `mini_mod.py build` runs it
on every module it links, and the core's and the system image's Makefiles on their ELFs.
"""
import argparse
import os
import re
import subprocess
import sys

FUNC = re.compile(r"^([0-9a-f]+) <([^>]+)>:\s*$")
INSN = re.compile(r"^\s*([0-9a-f]+):\s+(.*?)\s*$")
TARGET = re.compile(r"<([^>+]+)(?:\+0x([0-9a-f]+))?>\s*$")
REG = r"r\d+"
PAIR = r"r\d+_r\d+"
CARRY_IN = re.compile(r"[+-] !?c$")                       # r0 = r1 + r4 + c / r7 = r9 - r13 - !c
PAIR_SHIFT = re.compile(rf"^{PAIR} (?:<<|>>|>>>)= ")
# what makes a carry: rD = a + b, rD = a - b, rD += b, rD -= b (b a register or a number)
ADD = re.compile(rf"^{REG} (?:= \S+ [+-] \S+(?: [+-] !?c)?|[+-]= \S+)$")
# what leaves the flags alone: loads, stores, moves and constants
LOAD = re.compile(rf"^{REG} = [bh]?\[[^\]]+\](?: \([su]\))?$")
STORE = re.compile(rf"^[bh]?\[[^\]]+\] = {REG}$")
MOVE = re.compile(rf"^(?:{REG}|{PAIR}) = (?:{REG}|{PAIR}|-?\d+|0x[0-9a-f]+)$")
SP_LOAD = re.compile(rf"^({REG}) = \[sp(?:\+(\d+))?\]$")
SP_STORE = re.compile(rf"^\[sp(?:\+(\d+))?\] = ({REG})$")
DEST = re.compile(rf"^({REG}|{PAIR}|\{{[^}}]+\}}) (?:=|[-+*&|^]=|<<=|>>=|>>>=) ")
SPILL_BACK = 12            # how far back the low half's reload is looked for
TWICE_BACK = 6             # how far back the same pair's earlier store is looked for


def parse(listing):
    """the text of llvm-objdump -d --no-show-raw-insn -> [(function, start, [(address, text)])]"""
    funcs = []
    for line in listing.splitlines():
        m = FUNC.match(line)
        if m:
            funcs.append((m.group(2), int(m.group(1), 16), []))
            continue
        m = INSN.match(line)
        if m and funcs:
            text = re.sub(r"\s+#.*$", "", m.group(2))     # the disassembler's own trailing mark
            if text:
                funcs[-1][2].append((int(m.group(1), 16), text))
    return funcs


def targets(funcs):
    """every address a branch in the listing names (<function+0xNN>)"""
    start = {name: addr for name, addr, _ in funcs}
    out = set()
    for _, _, insns in funcs:
        for _, text in insns:
            m = TARGET.search(text)
            if m and m.group(1) in start and ("goto" in text or "call" in text):
                out.add(start[m.group(1)] + int(m.group(2) or "0", 16))
    return out


def writes(text):
    """the registers an instruction writes: {"r9"}, {"r7", "r6"} for a pair, all 16 for a call"""
    if text.startswith("call") or "= [sp++]" in text:
        return {f"r{k}" for k in range(16)}
    m = DEST.match(text)
    if not m:
        return set()
    d = m.group(1)
    if d.startswith("{"):
        return {f"r{k}" for k in range(16)}
    return set(d.split("_"))


def quiet(text):
    """True for an instruction that leaves the flags as they are"""
    return bool(LOAD.match(text) or STORE.match(text) or MOVE.match(text))


def lint(listing):
    """-> [(kind, function, address, [the instructions, as "address: text"])]"""
    funcs = parse(listing)
    labels = targets(funcs)
    found = []
    for name, _, insns in funcs:
        show = lambda a, b: [f"{x:x}: {t}" for x, t in insns[a:b + 1]]  # noqa: E731
        for k, (addr, text) in enumerate(insns):
            if CARRY_IN.search(text):
                # back to the add that made this carry; nothing between may touch the flags,
                # and no branch may come in between (the carry would be another path's)
                j = k - 1
                while j >= 0 and not ADD.match(insns[j][1]):
                    if not quiet(insns[j][1]) or insns[j][0] in labels:
                        break
                    j -= 1
                if j < 0 or not ADD.match(insns[j][1]) or any(insns[i][0] in labels for i in range(j + 1, k + 1)):
                    first = j                      # shown from the add before, when one is near
                    while first > max(j - 6, 0) and not ADD.match(insns[first][1]):
                        first -= 1
                    found.append(("carry", name, addr, show(max(first, 0), k)))
            m = SP_STORE.match(text)
            hi = SP_STORE.match(insns[k + 1][1]) if m and k + 1 < len(insns) else None
            if not (m and hi):
                continue
            slot, lo_reg, hi_reg = int(m.group(1) or 0), m.group(2), hi.group(2)
            if int(hi.group(1) or 0) != slot + 4 or int(hi_reg[1:]) != int(lo_reg[1:]) + 1:
                continue
            # the pair (hi_reg:lo_reg) is stored at [sp+slot]
            for j in range(k - 1, max(k - 1 - SPILL_BACK, -1), -1):
                a, t = insns[j]
                w = writes(t)
                if SP_LOAD.match(t) and SP_LOAD.match(t).group(1) == lo_reg \
                        and int(SP_LOAD.match(t).group(2) or 0) == slot:
                    # the low half came back from this very slot and the high register was
                    # not written since: the high half stored now is not this pair's
                    found.append(("spill", name, addr, show(j, k + 1)))
                    break
                if hi_reg in w or lo_reg in w or insns[j + 1][0] in labels:
                    break
            for j in range(k - 2, max(k - 2 - TWICE_BACK, -1), -1):
                if insns[j][1] == text and insns[j + 1][1] == insns[k + 1][1]:
                    # a half read back from its own slot between the two is the same value
                    own = {f"{lo_reg} = [sp+{slot}]", f"{lo_reg} = [sp]", f"{hi_reg} = [sp+{slot + 4}]"}
                    between = set().union(set(), *[writes(t) for _, t in insns[j + 2:k] if t not in own])
                    if not ({lo_reg, hi_reg} & between) and not any(insns[i][0] in labels for i in range(j + 2, k + 1)):
                        found.append(("twice", name, addr, show(j, k + 1)))
                    break
    # unset: by whole functions (a local label, ".L...", does not start one)
    whole = []
    for name, _, insns in funcs:
        if name.startswith(".L") and whole:
            whole[-1][1].extend(insns)
        else:
            whole.append((name, list(insns)))
    for name, insns in whole:
        written = set()
        for k, (addr, text) in enumerate(insns):
            m = SP_STORE.match(text)
            hi = SP_STORE.match(insns[k + 1][1]) if m and k + 1 < len(insns) else None
            if m and hi and int(hi.group(1) or 0) == int(m.group(1) or 0) + 4:
                lo_reg, hi_reg = m.group(2), hi.group(2)
                # r4 and up: r0-r3 come in with the arguments, and a register saved for the
                # caller goes out by the push at the function's start, not by a store like this
                if int(hi_reg[1:]) == int(lo_reg[1:]) + 1 >= 5 and lo_reg in written and hi_reg not in written:
                    found.append(("unset", name, addr, [f"{x:x}: {t}" for x, t in insns[max(k - 1, 0):k + 2]]))
            written |= writes(text)
    found.sort(key=lambda f: f[2])
    return found


def disassemble(elf):
    b = os.environ.get("PI32V2_BIN") or os.path.expanduser("~/tc/pi32v2-llvm-23.1.6-2-linux-x64/bin")
    tool = os.path.join(b, "llvm-objdump")
    if not os.path.exists(tool):
        raise SystemExit(f"no llvm-objdump in {b}: set PI32V2_BIN")
    r = subprocess.run([tool, "-d", "--no-show-raw-insn", elf], capture_output=True, text=True)
    if r.returncode:
        raise SystemExit(f"llvm-objdump failed on {elf}:\n{r.stderr}")
    return r.stdout


def report(found):
    return "\n".join(f"  {kind} in {name} at {addr:#x}: " + " | ".join(lines) for kind, name, addr, lines in found)


# --selftest: listings as the pinned compiler wrote them (2026-12-09)
T_CARRY = """
00010000 <hfit_err_u>:
   10074:      		r1_r0 = r0 * r0 (s)  #
   10078:      		r2 = [sp+24]
   1007a:      		r2 = r0 + r2
   1007c:      		r7_r6 >>= 15  #
   10080:      		r4 = [sp+12]
   10082:      		r0 = r1 + r4 + c
   10086:      		r1 = h[r9+-4] (s)
   1008a:      		r1 = r1 - r6
   1008c:      		r5_r4 = r1 * r1 (s)
   10090:      		r1 = r2 + r4
   10092:      		r0 = r0 + r5 + c
   10096:      		r15_r14 >>= 15
"""
T_SOUND = """
00013b00 <synth>:
   13bc6:      		r9_r8 <<= 15
   13bca:      		r6 = r8 + r4
   13bce:      		r7 = r9 + r5 + c
   13bd2:      		r10 += r0
   13bd4:      		[sp+8] = r10
   13bd6:      		r3 = 0
   13bd8:      		r11 = r5 + r15 + c
   13bdc:      		r0 = r0 - r6
   13bde:      		r1 = r1 - r7 - !c
   13be2:      		r12 = [sp+64]
   13be4:      		r13 = [sp+68]
   13be6:      		[sp+64] = r12
   13be8:      		[sp+68] = r13
   13bea:      		[sp+4] = r0
   13bec:      		r0 = [sp+4]
"""
T_SPILL = """
000125b0 <harm_fit>:
   12664:      		r9 = 0  #
   127be:      		r7 = h[r10+0] (s)
   127c0:      		r8 = [sp+80]
   127c2:      		[sp+80] = r8
   127c4:      		[sp+84] = r9
   127c6:      		r9 = [sp+84]
   127c8:      		[sp+80] = r8
   127ca:      		[sp+84] = r9
   127cc:      		r3 = r9 * r7
"""
T_UNSET = """
00010dea <decide_from>:
   10dea:      		[--sp] = {rets, r15-r4}
   10dec:      		sp += -3948
   10df0:      		r9 = r1
   10e8c:      		r10 = [r1+0]
   10e90:      		r0 = 20128
   10e94:      		[sp+32] = r8
   10e96:      		r13 = r8 + r0
   10e9a:      		[sp+72] = r10
   10e9c:      		[sp+76] = r11
   10e9e:      		[sp+20] = r9
   10f40:      		r11 = 0
   10f42:      		r10 = r6
   10f44:      		[sp+64] = r10
   10f46:      		[sp+68] = r11
"""
T_BRANCH = """
00010000 <f>:
   10000:      		r2 = r0 + r2
   10002:      		ifs (r3 < r2) goto 4 <f+0x6>
   10006:      		r0 = r1 + r4 + c
   1000a:      		r6 = r8 + r4
   1000c:      		r4 = [sp+12]
   1000e:      		r7 = r9 + r5 + c
   10012:      		goto -8 <f+0xc>
"""


def selftest():
    kinds = lambda text: [(k, a) for k, _, a, _ in lint(text)]  # noqa: E731
    assert kinds(T_CARRY) == [("carry", 0x10082)], kinds(T_CARRY)
    assert kinds(T_SOUND) == [], kinds(T_SOUND)
    assert kinds(T_SPILL) == [("spill", 0x127c2), ("twice", 0x127c8)], kinds(T_SPILL)
    # a compare between the add and its carry, and a branch that lands between them
    assert kinds(T_BRANCH) == [("carry", 0x10006), ("carry", 0x1000e)], kinds(T_BRANCH)
    # the high register is stored before anything wrote it; once it is written, the store is sound
    assert kinds(T_UNSET) == [("unset", 0x10e9a)], kinds(T_UNSET)
    assert writes("r7_r6 >>= 15") == {"r7", "r6"} and writes("[sp+4] = r0") == set()
    print("pi32_lint selftest ok")


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("files", nargs="*")
    ap.add_argument("--listing", action="store_true", help="the files are disassembly text, not ELFs")
    ap.add_argument("--selftest", action="store_true")
    a = ap.parse_args()
    if a.selftest:
        return selftest()
    if not a.files:
        ap.error("an ELF (or --listing and a listing), or --selftest")
    bad = 0
    for f in a.files:
        found = lint(open(f).read() if a.listing else disassemble(f))
        print(f"{f}: {len(found)} found" if found else f"{f}: clean")
        if found:
            print(report(found))
            bad += 1
    if bad:
        raise SystemExit(f"{bad} of {len(a.files)} with code the radio would run wrongly (see above)")


if __name__ == "__main__":
    main()
