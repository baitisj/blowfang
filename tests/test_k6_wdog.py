"""The permanent watchdog's supervisor (c/common/wdog.h, docs/watchdog.md; Jeff 2026-12-17: "I prefer
the permanent watchdog included in base firmware for all radios", and his rule for it: "at some
point the base API will be called every 13 sec and if that doesn't happen it's either a design
fault in a greedy module or a failure"). The shared C supervisor on a PC against a scripted radio
(c/common/wdog_host.c): it feeds only while the running context keeps checking in."""
import os
import shutil
import subprocess

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
COMMON = os.path.join(ROOT, "c", "common")
FEED = 0
LATE_BASE = 1
LATE_MOD = 2
LATE_BUSY = 3
STEP = 1000                      # ms a script character


@pytest.fixture(scope="module")
def run(tmp_path_factory):
    cc = shutil.which("cc") or shutil.which("gcc") or shutil.which("clang")
    if not cc:
        pytest.skip("needs a C compiler")
    exe = str(tmp_path_factory.mktemp("wdog") / "wdog_host")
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
        os.path.join(COMMON, "wdog_host.c"),
        os.path.join(COMMON, "wdog.c"),
        "-o",
        exe,
    ], check=True)

    def go(script, base_ms=0, mod_ms=0, busy_ms=0):
        argv = [
            exe,
            str(base_ms),
            str(mod_ms),
            str(busy_ms),
            str(STEP),
            script,
        ]
        out = subprocess.run(argv, check=True, capture_output=True, text=True).stdout.split("\n")
        ev = [tuple(int(x) for x in ln.split()) for ln in out if ln and not ln.startswith("end")]
        end = [tuple(int(x) for x in ln.split()[1:]) for ln in out if ln.startswith("end")][0]
        return ev, end
    return go


def test_feeds_while_the_base_checks_in(run):
    ev, end = run("s" * 100)
    assert ev == [(1000, FEED)]
    assert end == (0, 0)


def test_base_quiet_past_its_window_is_late_and_stays_late(run):
    # 13 quiet seconds are still inside the 13 s window; the 14th is late
    ev, end = run("s" + "." * 13 + "." + "s" * 5)
    assert ev == [(1000, FEED), (15000, LATE_BASE)]
    assert end == (LATE_BASE, 14000)


def test_a_module_that_only_reads_the_clock_is_late(run):
    # the module runs and calls nothing but ms() (no check-in): late after Jeff's 13 s
    ev, end = run("sM" + "." * 20)
    assert ev[-1] == (15000, LATE_MOD)
    assert end[0] == LATE_MOD


def test_a_module_calling_the_base_api_keeps_the_radio_alive(run):
    ev, end = run("M" + "........s" * 20 + "B" + "s" * 5)
    assert ev == [(1000, FEED)]
    assert end == (0, 0)


def test_module_window_is_its_own(run):
    # base window 30 s, module window 5 s: the module is late after 6 quiet seconds
    ev, end = run("M" + "." * 10, base_ms=30000, mod_ms=5000)
    assert ev[-1] == (6000, LATE_MOD)
    assert end == (LATE_MOD, 6000)


def test_busy_feeds_without_check_ins_until_its_time(run):
    # a 60 s playback: no check-ins inside it, fed all the way, and the base's window starts
    # again when it ends
    ev, end = run("su" + "." * 58 + "U" + "." * 10 + "s" * 3, busy_ms=60000)
    assert ev == [(1000, FEED)]
    assert end == (0, 0)


def test_busy_past_its_time_is_late(run):
    ev, end = run("u" + "." * 15, busy_ms=10000)
    assert ev[-1] == (11000, LATE_BUSY)
    assert end[0] == LATE_BUSY


def test_nested_busy_restores_the_outer_one(run):
    # outer 20 s, inner 5 s inside it: after the inner ends the outer's deadline holds again
    ev, end = run("uuU" + "." * 25, busy_ms=20000)
    assert ev[-1][1] == LATE_BUSY
    assert end[0] == LATE_BUSY
    # the inner one didn't stretch the outer: late shortly after 20 s from the outer's start
    assert ev[-1][0] <= 22000


def test_who_change_counts_as_a_check_in(run):
    # 12 quiet seconds, a module starts (a check-in), 12 more quiet: still fed
    ev, end = run("." * 12 + "M" + "." * 12)
    assert ev == [(1000, FEED)]
    assert end == (0, 0)
