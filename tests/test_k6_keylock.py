"""The global keypad lock (c/common/keylock.h, docs/keylock.md; Jeff 2026-12-15: "a global unlock
by holding the asterisk button for three seconds"): the shared state machine on a PC against a
scripted keypad (c/common/keylock_host.c). The K6 calls it from its keypad scan and its module key
checks (radios/k6/fw/src/app/keylock.rs); the other radios' adapters come with their next base
image (docs/keylock.md)."""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMMON = os.path.join(ROOT, "c", "common")
LOCKED = 1
DROP = 2
FLIP = 4
AUTO = 8
STEP = 100                       # ms a script character


@pytest.fixture(scope="module")
def run(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("needs a C compiler")
    exe = str(tmp_path_factory.mktemp("keylock") / "keylock_host")
    subprocess.run([
        cc,
        "-std=c99",
        "-O1",
        "-Wall",
        "-Wextra",
        "-Wconversion",
        "-Wno-sign-conversion",
        "-Werror",
        "-I" + COMMON,
        os.path.join(COMMON, "keylock_host.c"),
        os.path.join(COMMON, "keylock.c"),
        "-o",
        exe,
    ], check=True)

    def go(script, hold_ms=0, auto_ms=None):
        argv = [
            exe,
            str(hold_ms),
            str(STEP),
            script,
        ]
        if auto_ms is not None:
            argv.append(str(auto_ms))
        out = subprocess.run(argv, check=True, capture_output=True, text=True).stdout.split("\n")
        ev = [tuple(int(x) for x in ln.split()) for ln in out if ln and not ln.startswith("end")]
        end = [int(ln.split()[1]) for ln in out if ln.startswith("end")][0]
        return ev, end
    return go


def test_three_second_hold_locks_and_drops_until_released(run):
    # 29 steps of * (2.9 s) do nothing; the 31st (3.0 s after the first) locks
    ev, end = run("." + "*" * 31 + "...")
    assert ev[0] == (0, 0)
    assert ev[1] == (3100, LOCKED | DROP | FLIP)
    assert ev[2] == (3200, LOCKED | DROP)
    assert end == 1


def test_shorter_hold_does_nothing(run):
    ev, end = run("*" * 30 + "." + "*" * 30 + ".")
    assert ev == [(0, 0)]
    assert end == 0


def test_hold_again_unlocks_and_eats_its_release(run):
    lock = "*" * 31 + ".."
    ev, end = run(lock + "k" + "." + "*" * 31 + "*" * 5 + "..k")
    # locked: a key press is dropped; the second hold flips back; the keys of the gesture stay
    # dropped until everything is up, then a key passes again
    flips = [e for e in ev if e[1] & FLIP]
    assert len(flips) == 2
    assert flips[1][1] == DROP | FLIP          # unlocked, still dropping the held *
    assert ev[-2][1] == DROP                   # * still down after the flip
    assert ev[-1][1] == 0                      # all up: keys pass
    assert end == 0


def test_chord_never_locks(run):
    ev, end = run("c" * 50 + "." + "*" * 10 + "c" * 30 + ".")
    assert ev == [(0, 0)]
    assert end == 0


def test_other_key_in_the_middle_restarts_the_count(run):
    ev, end = run("*" * 20 + "k" + "*" * 20 + ".")
    assert end == 0
    ev, end = run("*" * 20 + "k" + "*" * 31 + ".")
    assert end == 1


def test_locked_keys_are_dropped_and_short_star_keeps_it_locked(run):
    ev, end = run("*" * 31 + "." + "k.k.*.*" + "*" * 5 + ".")
    assert all(b & DROP for t, b in ev[1:])
    assert end == 1


def test_per_model_hold_time(run):
    ev, end = run("*" * 16 + ".", hold_ms=1500)
    assert ev[1] == (1500, LOCKED | DROP | FLIP)
    assert end == 1
    # 0 and out-of-range take the shared default (3 s)
    ev, end = run("*" * 30 + ".", hold_ms=0)
    assert end == 0
    ev, end = run("*" * 30 + ".", hold_ms=100000)
    assert end == 0


def test_k6_links_the_lock():
    # the K6's library carries it and the image's adapter matches keylock_t field for field
    build = open(os.path.join(ROOT, "tools", "k6_build.sh")).read()
    assert '"$ROOT/c/common/keylock.c"' in build and "$OUT/keylock.o" in build
    rs = open(os.path.join(ROOT, "radios", "k6", "fw", "src", "app", "keylock.rs")).read()
    h = open(os.path.join(COMMON, "keylock.h")).read()
    fields = (
        ("uint32_t t0;", "t0: u32,"),
        ("uint16_t hold_ms;", "hold_ms: u16,"),
        ("uint8_t locked;", "locked: u8,"),
        ("uint8_t timing;", "timing: u8,"),
        ("uint8_t eat;", "eat: u8,"),
    )
    for c_field, rs_field in fields:
        assert c_field in h and rs_field in rs
    assert "const HOLD_MS: u32 = 3000;" in rs


# The auto-lock (Jeff 2026-12-18: "automatically lock the keypad again ten seconds later";
# 2026-12-19: on/off and seconds are a setting, and holding * always toggles, whatever it is)

def test_auto_lock_locks_after_its_time_with_no_key(run):
    # 10 s auto-lock: keys keep it open; 100 steps (10 s) after the last key it locks
    ev, end = run("k" + "." * 50 + "k" + "." * 101, auto_ms=10000)
    flips = [e for e in ev if e[1] & FLIP]
    assert flips == [(100 * (51 + 100), LOCKED | DROP | FLIP | AUTO)]
    assert end == 1


def test_hold_unlocks_and_the_auto_lock_locks_again(run):
    lock = "*" * 31 + ".."
    ev, end = run(lock + "*" * 31 + "." * 101, auto_ms=10000)
    flips = [e for e in ev if e[1] & FLIP]
    assert [f[1] & ~DROP for f in flips] == [LOCKED | FLIP, FLIP, LOCKED | FLIP | AUTO]
    # 10 s after the * of the unlock went up
    assert flips[2][0] == 100 * (33 + 30 + 100)
    assert end == 1


def test_auto_lock_off_the_hold_still_toggles(run):
    # auto-lock off (0): the hold locks and unlocks just the same, and nothing locks by itself
    lock = "*" * 31 + ".."
    ev, end = run(lock + "*" * 31 + "." * 200, auto_ms=0)
    flips = [e for e in ev if e[1] & FLIP]
    assert len(flips) == 2
    assert not any(f[1] & AUTO for f in flips)
    assert end == 0
    ev, end = run("." * 200, auto_ms=0)
    assert ev == [(0, 0)] and end == 0


def test_auto_lock_on_the_hold_still_toggles(run):
    # with the auto-lock on, the hold still locks before the time is up, and unlocks
    ev, end = run("*" * 31 + "..", auto_ms=10000)
    assert [e for e in ev if e[1] & FLIP] == [(3000, LOCKED | DROP | FLIP)]
    assert end == 1
