# fwcheck: static checks of built firmware

`python3 tools/fw_check.py <target>` reads a built image's machine code (llvm-objdump's
disassembly plus the ELF's symbols and constants) and checks two things without running it:

- **Stack.** The deepest stack the image can reach, interrupts on top, against the room its link
  script leaves. For a radio that runs RAM modules, the room a module gets, and then every module
  built from source against that room.
- **Writes.** What the code can store and where: no store to the MCU's flash controller or option
  bytes, no flash unlock key anywhere in the image, the SPI flash's data register written only
  with read commands, the RF chip's write path only behind the receive-only gate, and per-radio
  rules like these (`targets.py`).

A check fails if it saw too little (too few functions, stores or modules), so a build that
changes shape can't pass by hiding its code.

```
python3 tools/fw_check.py --list                 the targets
python3 tools/fw_check.py uv21-base uv21-mods    the UV-21 base, then its modules against it
python3 tools/fw_check.py k6-mods --only writes  one check
python3 tools/fw_check.py --selftest             the checkers on hand-written code
```

It needs `llvm-objdump` and `llvm-cxxfilt` (Rust names), and `clang` and `ld.lld` for module
targets (the K6's modules want the Arm Toolchain for Embedded clang first on `PATH`, as in CI:
`tools/k6_cc/bin`).

## Targets

| target | input | gate |
| --- | --- | --- |
| `uv21-base` | `radios/uv21/build/base.elf` | stack and writes |
| `uv32-base` | `radios/uv32/build/base.elf` | stack and writes |
| `uv21-mods` | `radios/uv21/mod/*.c` against `uv21-base` | stack and writes |
| `uv380-ortx-mods` | `firmware/uv380-openrtx/mod/*.c`, 3 KB each (ortx_mod.h) | stack and writes; `dfuboot.c` may unlock flash and erase sector 3, nothing else |
| `k6-base` | every `firmware/k6-aura/out/aura-*.elf` | the room a module gets (the image's own total isn't checked, see below) |
| `k6-mods` | `c/k6/mod/*.c` against `k6-base` | writes; stack reported only |

## How the stack is counted

Each function's frame comes from its prologue (push, sub sp, a constant loaded into a register
and added to sp). Its calls are the bl/blx/b.w that leave it, each at the depth where it sits. A
call through a register is followed when the register's value is known (a literal, a pc-relative
address, a table entry the code computes); otherwise it may go to any function whose address the
image keeps somewhere other than a direct call. The settings can name the targets instead, with a
reason (`indirect`), bound a recursion (`recursion`) or stop at a function (`stop`).

A module gets the base's API table in r0. The checker follows that value through registers,
stack spills and calls, so a call through entry n of the table costs that API function's depth
in the base. A call whose entry it can't place costs the deepest API function.

Assumptions, all stated where they're used: a store the checker can't place doesn't land on a
register the compiler saved on the stack; the machine outliner's fragments run with their
caller's registers; a bl inside its own function is an ARMv6-M long jump, not a call.

## Known gaps

- The K6's EXPLORE screens run code pages loaded from the SPI flash into RAM, and a module can
  hand the base a screen-tap hook. Neither is in the image, so the K6 base's own worst case isn't
  checked and its API depths can run high; `k6-mods` reports depths without failing on them.
- OpenRTX's API functions are built in OpenRTX's container, not measured: the UV-380 modules get
  ortx_mod.h's 5 KB less 2 KB kept for those calls.
- The UV-5R Mini (JieLi pi32v2, not ARM) isn't covered.

Written fresh for BLOWFANG (MIT). The idea of checking firmware from its own disassembly comes from
FerriteFW's build checks, which are PolyForm Noncommercial: none of their code is used here.
