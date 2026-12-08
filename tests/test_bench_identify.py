"""Identify before flash (Jeff, 2026-12-07): tools/bench_identify.py's reading of each radio's
answer, and the bench runner's rule that a step writing a radio runs only after the same job heard
that radio answer on the same port (no serial port, no radios: stand-in lines and commands)."""
import json
import os
import sys
import types

import pytest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "tools"))
sys.path.insert(0, os.path.dirname(__file__))
import bench_identify as ri  # noqa: E402
import test_bench_runner as tb  # noqa: E402
from test_bench_runner import work  # noqa: E402,F401  (BLOWFANG_WORK, K6_CABLE, UV21_CABLE)

br = tb.br


class Clock:
    """a clock that moves 0.2 s for every line read, as serial_lines' read timeout does"""

    def __init__(self):
        self.t = 0.0

    def __call__(self):
        return self.t


def feed(clock, script):
    """script: [(at_seconds, line)]: lines come at those times, None in between"""
    script = list(script)
    while True:
        clock.t += 0.2
        if script and script[0][0] <= clock.t:
            yield script.pop(0)[1]
        else:
            yield None


def run(radio, script, seconds=15.0):
    c, asks = Clock(), []
    got = ri.decide(radio, feed(c, script), seconds, clock=c, ask=lambda: asks.append(round(c.t, 1)))
    return got, asks


def test_the_uv21_answers_um_and_is_asked_only_after_listening():
    (ok, how, ev), asks = run("uv21", [(3.0, "um abi=2 room=3000 stk=0974")])
    assert ok and how == "its own answer" and ev.startswith("um abi=2")
    assert asks and asks[0] >= ri.LISTEN_FIRST_S


def test_a_k6_heard_first_is_never_written_to():
    (ok, how, ev), asks = run("uv21", [(1.0, "K6 BATT 7.9 V")])
    assert not ok and how == "another radio answered" and ev.startswith("K6 ")
    assert asks == []


def test_silence_is_no_answer_and_the_ask_repeats():
    (ok, how, _), asks = run("uv21", [], seconds=15.0)
    assert not ok and how == "no answer"
    assert len(asks) == 3 and asks[1] - asks[0] >= ri.ASK_EVERY_S


def test_lines_that_are_not_its_answer_do_not_count():
    (ok, how, _), _ = run("uv21", [(1.0, "sel 441.2000 -71 -127"), (2.0, "garbage")])
    assert not ok and how == "2 lines, none of them its answer"


@pytest.mark.parametrize("radio,line,ok", [
    ("uv21", "blowfang uv21 port c1 build=abc", True),
    ("uv21", "blowfang uv32 bringup 1 build x: ? help", False),
    ("uv21", "um abi=3 room=3000 radio=uv32", False),
    ("k6", "K6 BATT 7.9 V", True),
    ("k6", "alive surf 440.850", False),
    ("rt950", "diag 440.8500 -98 chip 0 -131 -60 412", True),
    ("rt950", "um abi=2 room=3000", False),
])
def test_each_radio_by_its_own_words(radio, line, ok):
    (got, how, _), _ = run(radio, [(2.5, line)])
    assert got is ok and (ok or how == "another radio answered")


def args(radio, tmp_path, **kw):
    return types.SimpleNamespace(**dict(dict(radio=radio, port="/dev/x", out=str(tmp_path), seconds=1.0,
                                             recovery=None, wait_boot_s=5.0, checkout=None), **kw))


def lines_of(*text):
    def serial_lines(dev, writable):
        def gen():
            yield from text
            while True:
                yield None
        return gen(), (lambda b: None) if writable else None
    return serial_lines


def test_recovery_stands_in_only_when_nothing_named_a_radio(tmp_path, monkeypatch):
    boot = []
    monkeypatch.setattr(ri, "kdh_bootloader", lambda dev, s, log: boot.append(dev) or (True, "KDH bootloader ACK"))
    monkeypatch.setattr(ri, "serial_lines", lines_of())
    assert ri.identify(args("uv21", tmp_path), log=lambda m: None) == 2              # no recovery asked
    assert ri.identify(args("uv21", tmp_path, recovery="the C image failed"), log=lambda m: None) == 0
    rec = json.load(open(tmp_path / "identify-uv21.json"))
    assert rec["ok"] and "recovery: the C image failed" in rec["how"] and boot == ["/dev/x"]
    monkeypatch.setattr(ri, "serial_lines", lines_of("K6 BATT 7.9 V"))
    assert ri.identify(args("uv21", tmp_path, recovery="why"), log=lambda m: None) == 2
    assert boot == ["/dev/x"]                                # never after another radio answered


def test_the_k6_is_heard_read_only(tmp_path, monkeypatch):
    seen = []

    def serial_lines(dev, writable):
        seen.append(writable)
        return lines_of("K6 BATT 7.9 V")(dev, writable)
    monkeypatch.setattr(ri, "serial_lines", serial_lines)
    assert ri.identify(args("k6", tmp_path), log=lambda m: None) == 0 and seen == [False]
    with pytest.raises(SystemExit):
        ri.main(["k6", "--port", "/dev/x", "--out", str(tmp_path), "--recovery", "why"])


def test_the_uv380_needs_its_bootinfo_lines(tmp_path, monkeypatch):
    out = {"text": "", "rc": 0}
    monkeypatch.setattr(ri.subprocess, "run", lambda *a, **k: types.SimpleNamespace(
        returncode=out["rc"], stdout=out["text"], stderr=""))
    monkeypatch.setattr(ri, "usb_present", lambda vid, pid: False)
    out["text"] = "mod say chip idcode=10076413 flash=1024 KB vtor=0800c000 rcc_csr=0e000000\nbootinfo ready=yes\n"
    assert ri.identify(args("uv380", tmp_path), log=lambda m: None) == 0
    assert json.load(open(tmp_path / "identify-uv380.json"))["evidence"].startswith("chip idcode=")
    out["text"] = "mod info: loader v3\n"                    # a USB serial that is not the probe image
    assert ri.identify(args("uv380", tmp_path), log=lambda m: None) == 2
    monkeypatch.setattr(ri, "usb_present", lambda vid, pid: (vid, pid) == ri.DFU_ID)
    assert ri.identify(args("uv380", tmp_path, recovery="DFU after a failed flash"), log=lambda m: None) == 0


def test_the_rt950_by_surf2_or_the_cps_handshake(tmp_path, monkeypatch):
    monkeypatch.setattr(ri, "serial_lines", lines_of("bat 7.9 V", "diag 440.8500 -98 chip 1 -131 -60 412"))
    assert ri.identify(args("rt950", tmp_path), log=lambda m: None) == 0
    assert json.load(open(tmp_path / "identify-rt950.json"))["how"] == "SURF2's diag line"
    monkeypatch.setattr(ri, "serial_lines", lines_of())
    cps = {"out": '{"identity": "x", "model": "RT-950"}'}
    monkeypatch.setattr(ri.subprocess, "run", lambda *a, **k: types.SimpleNamespace(
        returncode=0, stdout=cps["out"], stderr=""))
    assert ri.identify(args("rt950", tmp_path), log=lambda m: None) == 0
    cps["out"] = '{"identity": "x", "model": "UV-17"}'
    assert ri.identify(args("rt950", tmp_path), log=lambda m: None) == 2


# ---- the runner's rule ----

def flash(work):
    p, h = tb.stage(work, "app.bin", b"\x00\x40\x00\x20\x01\x11\x00\x08" + bytes(800))
    return {"do": "kdh.flash", "image": p, "sha256": h, "commit": "8985332"}


def test_check_job_wants_the_radio_identified_before_each_flash(work):
    f = flash(work)
    ident = {"do": "radio.identify", "radio": "uv21"}
    assert br.check_job(tb.job("i", ident, f, identify=False)) == []
    assert "must identify it" in tb.problems(tb.job("i", f, identify=False))
    assert "must identify it" in tb.problems(tb.job("i", f, ident, identify=False))          # after is too late
    assert "must identify it" in tb.problems(tb.job("i", ident, f, f, identify=False))       # used up
    assert br.check_job(tb.job("i", ident, f, ident, f, identify=False)) == []
    assert "must identify it" in tb.problems(tb.job("i", ident, dict(f, radio="uv32"), identify=False))
    assert br.check_job(tb.job("i", {"do": "kdh.dump", "radio": "uv32"}, identify=False)) == []   # reads only
    for bad in (dict(ident, radio="uv5rmini"), dict(ident, args=["x"]), dict(ident, background=True),
                dict(ident, seconds=500), dict(ident, radio="k6", recovery="why"), dict(ident, recovery=""),
                dict(ident, wait_boot_s=60), dict(ident, cable="1a86:7523")):
        assert tb.problems(tb.job("i", bad, identify=False)), bad
    assert br.check_job(tb.job("i", dict(ident, recovery="no image", wait_boot_s=60), identify=False)) == []
    # the Mini: its own identifications; the restart into the update core needs one too
    assert "must identify it" in tb.problems(tb.job("i", {"do": "mini.system", "ask": "update"}, freq_mhz="bench",
                                                    identify=False))
    assert br.check_job(tb.job("i", {"do": "mini.system", "ask": "id"}, {"do": "mini.system", "ask": "update"},
                               freq_mhz="bench", identify=False)) == []


def identify_writes(rec):
    """a stand-in for bench_identify.py: run_proc writes its record into the run folder"""
    calls = []

    def run_proc(ctx, argv, cwd, timeout, env):
        calls.append(argv)
        if argv[1].endswith("bench_identify.py"):
            r = argv[2]
            json.dump(dict(dict(radio=r, ok=True, how="its own answer", evidence="um abi=2 room=3000",
                                port=argv[argv.index("--port") + 1]), **rec),
                      open(os.path.join(ctx.rd, f"identify-{r}.json"), "w"))
            return (0 if rec.get("ok", True) else 2), None
        return 0, None
    return run_proc, calls


def test_run_time_gate(work, monkeypatch):
    f = flash(work)
    ident = {"do": "radio.identify", "radio": "uv21"}
    monkeypatch.setattr(br, "battery_flash_ok", lambda ctx, step: None)
    run_proc, calls = identify_writes({})
    monkeypatch.setattr(br, "run_proc", run_proc)
    res = br.run_job(tb.job("i", ident, f, identify=False), str(work / "rd"), tb.Rig())
    assert res["status"] == "done", res
    assert calls[0][2:5] == ["uv21", "--port", "/dev/uv21cable"] and calls[1][2] == "flash"
    log = open(work / "rd" / "runner.log").read()
    assert "identified the uv21" in log and "used up by this flash" in log
    assert [r["radio"] for r in json.load(open(work / "rd" / "identity.json"))] == ["uv21"]
    # a second flash in the same job is refused at run time too (check_job would refuse it first)
    res = br.run_job(tb.job("i", ident, f, f, identify=False), str(work / "rd2"), tb.Rig())
    assert res["status"] == "failed" and "not identified in this job" in res["reason"] and len(calls) == 4
    # the radio said no: the flash never starts
    run_proc, calls = identify_writes({"ok": False, "how": "no answer"})
    monkeypatch.setattr(br, "run_proc", run_proc)
    res = br.run_job(tb.job("i", ident, f, identify=False), str(work / "rd3"), tb.Rig())
    assert res["status"] == "failed" and "radio.identify" in res["reason"] and len(calls) == 1
    res = br.run_job(tb.job("i", dict(ident, continue_on_error=True), f, identify=False), str(work / "rd4"), tb.Rig())
    assert "not identified" in res["reason"] and len(calls) == 2
    # heard on another port than the flash's
    run_proc, calls = identify_writes({"port": "/dev/elsewhere"})
    monkeypatch.setattr(br, "run_proc", run_proc)
    monkeypatch.setattr(br, "command", lambda job, step, rd: (
        [sys.executable, os.path.join(br.HERE, "bench_identify.py"), "uv21", "--port", "/dev/elsewhere"], rd, False)
        if step["do"] == "radio.identify" else ([sys.executable, "uv21_kdh.py", "flash"], rd, False))
    res = br.run_job(tb.job("i", ident, f, identify=False), str(work / "rd5"), tb.Rig())
    assert "answered on /dev/elsewhere" in res["reason"] and len(calls) == 1


def test_an_old_identification_is_refused(work, monkeypatch):
    ctx = br.Ctx(tb.job("i"), str(work / "rd"), rig=lambda *a: "0")
    br.identified(ctx, "uv21", "its own answer", "um abi=2", "/dev/uv21cable")
    br.identify_gate(ctx, {"do": "kdh.flash"})
    ctx.ids["uv21"]["at"] -= br.RADIO_ID_MAX_AGE_S + 1
    with pytest.raises(br.Refused, match="identify it again"):
        br.identify_gate(ctx, {"do": "kdh.flash"})
    with pytest.raises(br.Refused, match="not identified"):
        br.identify_gate(ctx, {"do": "k6.flash"})
    br.identify_gate(ctx, {"do": "kdh.probe"})               # reads only: no gate


def test_the_minis_identifications(work, monkeypatch):
    monkeypatch.setattr(br, "radio_cable", lambda radio: "/dev/ttyUSB7")
    ctx = br.Ctx(tb.job("m", freq_mhz="bench"), str(work / "rd"), rig=lambda *a: "0")
    monkeypatch.setattr(br, "mini_run", tb.FakeMini(diag=1))
    assert br.mini_step(ctx, {"do": "mini.diag"}, {}, 60) == (0, None)
    assert "rf_chip 0x4829" in ctx.ids["uv5rmini"]["evidence"]
    ctx.ids.clear()
    # an answer that does not say what it is: something answered, but no identification
    monkeypatch.setattr(br, "mini_run", lambda *a: (0, None, '{"build": 39}'))
    assert br.mini_step(ctx, {"do": "mini.diag"}, {}, 60)[0] == 1 and not ctx.ids
    monkeypatch.setattr(br, "mini_run", lambda *a: (0, None, "not json"))
    assert br.mini_step(ctx, {"do": "mini.diag"}, {}, 60)[0] == 1 and not ctx.ids
    monkeypatch.setattr(br, "mini_run", tb.FakeMini(system=True))
    assert br.mini_step(ctx, {"do": "mini.system", "ask": "id"}, {}, 60) == (0, None)
    assert ctx.ids["uv5rmini"]["evidence"].startswith("BFSY 0 rf=4829")
    ctx.ids.clear()
    br.identify_after(ctx, {"do": "kplug.read", "radio": "uv5rmini"}, 1)
    assert not ctx.ids
    json.dump({"ident": "color", "F": {"hex": "00", "ascii": "UV5RMINI"}}, open(work / "rd" / "ident.json", "w"))
    br.identify_after(ctx, {"do": "kplug.read", "radio": "uv5rmini"}, 0)
    assert ctx.ids["uv5rmini"]["evidence"] == "ident color, F UV5RMINI"
    br.identify_after(ctx, {"do": "kplug.read", "radio": "uv21"}, 0)      # another cable: not the Mini
    assert list(ctx.ids) == ["uv5rmini"]


def test_kdh_identify_counts_and_a_uv32_recovery_is_left_to_its_tool(work, monkeypatch):
    monkeypatch.setenv("UV32_CABLE", "/dev/uv32cable")
    ctx = br.Ctx(tb.job("i"), str(work / "rd"), rig=lambda *a: "0")
    fl = {"do": "kdh.flash", "radio": "uv32"}
    json.dump({"radio": "uv32", "ok": False, "how": "nothing answered", "port": "/dev/uv32cable"},
              open(work / "rd" / "identity-uv32.json", "w"))
    br.identify_after(ctx, {"do": "kdh.identify", "radio": "uv32"}, 0)
    assert not ctx.ids
    json.dump({"radio": "uv32", "ok": True, "how": "image", "said": "blowfang uv32 dumper 2",
               "port": "/dev/uv32cable"}, open(work / "rd" / "identity-uv32.json", "w"))
    br.identify_after(ctx, {"do": "kdh.identify", "radio": "uv32"}, 0)
    assert ctx.ids["uv32"]["evidence"] == "blowfang uv32 dumper 2"
    br.identify_gate(ctx, fl)
    br.identify_after(ctx, fl, 0)                            # the flash uses it up
    with pytest.raises(br.Refused, match="not identified"):
        br.identify_gate(ctx, fl)
    br.identify_gate(ctx, dict(fl, recovery="stuck in its bootloader"))   # uv21_kdh.py checks the hub port
    assert br.check_job(tb.job("i", dict(fl, recovery="stuck", battery="full", image=flash(work)["image"],
                                         sha256=flash(work)["sha256"], commit="8985332"), identify=False)) == []
    # the UV-21's kdh.flash has no such tool check: a recovery there is a radio.identify with recovery
    assert "must identify it" in tb.problems(tb.job("i", dict(flash(work), recovery="x"), identify=False))


def test_a_mini_in_our_update_core(work, monkeypatch):
    """the core answers only pings: a passed flash of this job, or a recovery said in words"""
    flash_ = {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw",
              "sha256": br.MINI_N39_SHA256, "battery": "full"}
    pong = {"do": "mini.identify", "wait_s": 60, "timeout": 120}
    J = lambda *s: tb.job("m", *s, freq_mhz="bench", identify=False)    # noqa: E731
    assert "must identify it" in tb.problems(J(pong, flash_))
    assert br.check_job(J(dict(pong, recovery="left in the core by an interrupted flash"), flash_)) == []
    assert br.check_job(J({"do": "mini.diag"}, flash_, flash_)) == []          # the first flash's result
    for bad in ("", 3, "x" * 201):
        assert "recovery" in tb.problems(J(dict(pong, recovery=bad), flash_)), bad
    assert "recovery only on mini.identify" in tb.problems(J({"do": "mini.diag"}, dict(flash_, recovery="x")))
    monkeypatch.setattr(br, "radio_cable", lambda radio: "/dev/ttyUSB7")
    ctx = br.Ctx(J(), str(work / "rd"), rig=lambda *a: "0")
    br.identify_after(ctx, flash_, 1)                          # a failed flash identifies nothing
    assert not ctx.ids
    br.identify_after(ctx, flash_, 0)
    assert ctx.ids["uv5rmini"]["evidence"] == "RESULT 0x00 in loader"
    ctx.ids.clear()
    monkeypatch.setattr(br, "mini_update_mode", lambda *a: None)
    assert br.mini_step(ctx, pong, {}, 120) == (0, None) and not ctx.ids
    assert br.mini_step(ctx, dict(pong, recovery="stuck in the core"), {}, 120) == (0, None)
    assert "recovery: stuck in the core" in ctx.ids["uv5rmini"]["how"]


def test_the_window_is_checked_before_an_armed_wait(work, monkeypatch):
    """identify_gate runs before the step, so a keys-held wait of 40 min doesn't age it out"""
    order = []
    monkeypatch.setattr(br, "identify_gate", lambda ctx, step: order.append(("gate", step["do"])))
    monkeypatch.setattr(br, "battery_flash_ok", lambda ctx, step: None)
    monkeypatch.setattr(br, "mini_step", lambda ctx, step, env, t: order.append(("run", step["do"])) or (0, None))
    br.run_job(tb.job("m", {"do": "mini.diag"}, freq_mhz="bench", identify=False), str(work / "rd"), tb.Rig())
    assert order == [("gate", "mini.diag"), ("run", "mini.diag")]
