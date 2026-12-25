"""the bench runner's UV-21 Pro steps (kdh.probe, kdh.dump, kdh.flash, kdh.console, kdh.identify:
tools/uv21_kdh.py), the UV-32's rule that it says who it is before a flash, and the inbox's refusal
of the flash."""
import importlib.util
import os
import sys

import pytest

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
sys.path.insert(0, os.path.dirname(__file__))
import test_bench_runner as tb  # noqa: E402
from test_bench_runner import work  # noqa: E402,F401  (the runner's fixture: BLOWFANG_WORK, K6_CABLE, UV21_CABLE)
spec = importlib.util.spec_from_file_location("uv21_kdh", os.path.join(TOOLS, "uv21_kdh.py"))
kdh = importlib.util.module_from_spec(spec)
spec.loader.exec_module(kdh)
br = tb.br
APP = b"\x00\x40\x00\x20\x01\x11\x00\x08" + bytes(800)       # sp, reset: an app vector table


def test_runner_lists_match_the_tool():
    assert br.KDH_APP_MAX == kdh.APP_MAX
    assert br.KDH_RADIOS == {r: v["app_max"] for r, v in kdh.RADIOS.items()}
    assert set(br.KDH_RADIOS) <= set(br.CABLE_ENV) and "uv32" in br.ASSIGN_RADIOS
    assert set(br.KDH_IDENTIFY) == {r for r, v in kdh.RADIOS.items() if v["identify"]}
    assert br.KDH_CONSOLE_SAFE.encode() == kdh.CONSOLE_SAFE
    assert tuple(int(b) for b in br.KDH_BAUDS) == kdh.BAUDS


def test_console_args(work):
    for step in ({"do": "kdh.console"}, {"do": "kdh.console", "args": ["--send", "ir", "--seconds", "30"]},
                 {"do": "kdh.console", "args": ["--send=?p", "--listen-s", "3"]},
                 {"do": "kdh.console", "args": ["--send", "?", "--baud", "57600"]}):
        assert tb.problems(tb.job("k", step)) == "", step
    for step in ({"do": "kdh.console", "args": ["--send", "O"]},       # power off
                 {"do": "kdh.console", "args": ["--send", "iR"]},      # reset
                 {"do": "kdh.console", "args": ["--seconds", "9999"]},
                 {"do": "kdh.console", "args": ["--baud", "9600"]},
                 {"do": "kdh.console", "args": ["--port", "/dev/ttyUSB0"]},
                 {"do": "kdh.console", "background": True}):
        assert tb.problems(tb.job("k", step)), step
    argv, _, bg = br.command(tb.job("c"), {"do": "kdh.console", "args": ["--send", "i"]}, str(work / "rd"))
    assert argv[2:5] == ["console", "--port", "/dev/uv21cable"] and argv[-2:] == ["--send", "i"] and not bg


def test_probe_and_dump_args(work):
    for step in ({"do": "kdh.probe"}, {"do": "kdh.probe", "args": ["--listen-s", "2"]},
                 {"do": "kdh.probe", "args": ["--wait-boot-s", "180"]},
                 {"do": "kdh.probe", "args": ["--wait-boot-s", "200", "--boot-baud", "57600"]},
                 {"do": "kdh.dump", "args": ["--passes", "3", "--timeout-s=2400"]}):
        assert tb.problems(tb.job("k", step)) == "", step
    for step in ({"do": "kdh.probe", "args": ["--port", "/dev/ttyUSB0"]},
                 {"do": "kdh.probe", "args": ["--image", "x.bin"]},
                 {"do": "kdh.probe", "args": ["--boot-baud", "230400"]},
                 {"do": "kdh.dump", "args": ["--private", "/tmp"]},
                 {"do": "kdh.dump", "args": ["--passes", "9"]},
                 {"do": "kdh.probe", "args": ["--wait-boot-s", "999"]},
                 {"do": "kdh.dump", "args": ["--timeout-s", "9999"]},
                 {"do": "kdh.dump", "args": ["--passes"]},
                 {"do": "kdh.dump", "background": True}):
        assert tb.problems(tb.job("k", step)), step


def test_flash_needs_a_pinned_staged_image(work):
    p, h = tb.stage(work, "dumper.bin", APP)
    ok = {"do": "kdh.flash", "image": p, "sha256": h, "commit": "8985332"}
    assert tb.problems(tb.job("k", ok)) == ""
    assert tb.problems(tb.job("k", dict(ok, args=["--listen-after-s", "60"]))) == ""
    for bad in (dict(ok, sha256="00" * 32), {k: v for k, v in ok.items() if k != "sha256"},
                dict(ok, args=["--region2"]), dict(ok, image="/etc/passwd"), dict(ok, background=True),
                dict(ok, args=["--listen-after-s", "999"]), dict(ok, args=["--port", "/dev/ttyUSB0"])):
        assert tb.problems(tb.job("k", bad)), bad
    big, hb = tb.stage(work, "big.bin", APP + bytes(0xF000))
    assert "app area" in tb.problems(tb.job("k", dict(ok, image=big, sha256=hb)))


def test_command_lines_keep_the_dump_private(work):
    rd = str(work / "rd")
    j = tb.job("uv21-dump-1")
    argv, _, bg = br.command(j, {"do": "kdh.dump", "args": ["--passes", "2"]}, rd)
    assert argv[1].endswith("uv21_kdh.py") and argv[2:6] == ["dump", "--port", "/dev/uv21cable", "--out"]
    assert argv[argv.index("--private") + 1] == os.path.join(str(work), "private", "uv21", "uv21-dump-1")
    assert argv[-2:] == ["--passes", "2"] and not bg
    p, h = tb.stage(work, "dumper.bin", APP)
    argv, _, _ = br.command(j, {"do": "kdh.flash", "image": p, "sha256": h}, rd)
    assert argv[2:4] == ["flash", "--port"]
    assert argv[-6:] == ["--image", os.path.realpath(p), "--sha256", h, "--key-file", br.key_path()]   # keyed
    argv, _, _ = br.command(j, {"do": "kdh.flash", "image": p, "sha256": h, "args": ["--listen-after-s=30"]}, rd)
    assert argv[-1] == "--listen-after-s=30"
    for do in ("kdh.probe", "kdh.dump", "kdh.flash", "kdh.console"):
        assert br.uses_cable({"do": do})


def test_the_uv32_takes_the_same_steps_on_its_own_cable(work, monkeypatch):
    """ "radio": "uv32" on a kdh.* step: the UV-32's cable, its 120 KB app area, its own private
    folder, and the dumper's two flags; without "radio" every step is the UV-21's, as before"""
    monkeypatch.setenv("UV32_CABLE", "/dev/uv32cable")
    rd = str(work / "rd")
    j = tb.job("uv32-dump-1")
    for step in ({"do": "kdh.probe", "radio": "uv32", "args": ["--wait-boot-s", "200"]},
                 {"do": "kdh.dump", "radio": "uv32", "args": ["--passes", "2", "--extras", "--reset"]},
                 {"do": "kdh.dump", "radio": "uv32", "args": ["--reset", "--timeout-s=900"]},
                 {"do": "kdh.console", "radio": "uv32"}, {"do": "kdh.dump", "radio": "uv21"}):
        assert tb.problems(tb.job("k", step)) == "", step
    for step in ({"do": "kdh.probe", "radio": "k6"}, {"do": "kdh.dump", "radio": "uv5rmini"},
                 {"do": "kdh.dump", "radio": "uv32", "args": ["--extras=1"]},
                 {"do": "kdh.probe", "radio": "uv32", "args": ["--reset"]},      # the dumper's, not the bootloader's
                 {"do": "kdh.dump", "radio": "uv32", "args": ["--erase"]}):
        assert tb.problems(tb.job("k", step)), step
    argv, _, _ = br.command(j, {"do": "kdh.probe", "radio": "uv32"}, rd)
    assert argv[2:5] == ["probe", "--port", "/dev/uv32cable"] and "--radio" not in argv
    argv, _, bg = br.command(j, {"do": "kdh.dump", "radio": "uv32", "args": ["--extras", "--reset"]}, rd)
    assert argv[2:4] == ["dump", "--port"] and argv[4] == "/dev/uv32cable" and not bg
    assert argv[argv.index("--private") + 1] == os.path.join(str(work), "private", "uv32", "uv32-dump-1")
    assert argv[-4:] == ["--radio", "uv32", "--extras", "--reset"]
    big, hb = tb.stage(work, "port.bin", APP + bytes(0xF000))          # past the UV-21's 60 KB
    who = {"do": "kdh.identify", "radio": "uv32"}                      # the radio says who it is first
    ok = {"do": "kdh.flash", "radio": "uv32", "image": big, "sha256": hb, "commit": "8985332",
          "battery": "Jeff: full, on the charger"}
    assert tb.problems(tb.job("k", who, ok)) == ""
    assert "app area" in tb.problems(tb.job("k", {k: v for k, v in ok.items() if k not in ("radio", "battery")}))
    huge, hh = tb.stage(work, "huge.bin", APP + bytes(0x1E000))
    assert "app area" in tb.problems(tb.job("k", who, dict(ok, image=huge, sha256=hh)))
    argv, _, _ = br.command(j, ok, rd)
    assert argv[2:5] == ["flash", "--port", "/dev/uv32cable"]
    assert argv[argv.index("--radio") + 1] == "uv32" and argv[-2:] == ["--key-file", br.key_path()]
    argv, _, _ = br.command(j, {"do": "kdh.dump"}, rd)                 # no "radio": the UV-21, no new option
    assert argv[4] == "/dev/uv21cable" and "--radio" not in argv
    assert argv[argv.index("--private") + 1] == os.path.join(str(work), "private", "uv21", "uv32-dump-1")
    for do in br.KDH_STEPS:
        assert br.uses_cable({"do": do, "radio": "uv32"}) and br.step_radio({"do": do, "radio": "uv32"}) == "uv32"
        assert br.step_radio({"do": do}) == "uv21"
    # a stock UV-32 says nothing on its cable: its port is named by the job, like the Mini's
    assert br.identify_args(["--assign", "uv32=pci-0000:00:14.0-usb-0:2.1:1.0-port0", "--save"])[1] == \
        {"uv32": "pci-0000:00:14.0-usb-0:2.1:1.0-port0"}
    assert tb.problems(tb.job("r", {"do": "kplug.read", "radio": "uv32",
                                    "args": ["--ident", "color", "--model", "UV-32", "--extra", "0x8040:0x10000"]},
                              freq_mhz="bench")) == ""
    monkeypatch.delenv("UV32_CABLE")
    try:
        br.radio_cable("uv32")
        assert False, "no map: never the machine's one PL2303"
    except br.Refused as e:
        assert "--assign uv32" in str(e)


def test_inbox_takes_a_flash_only_from_ci():
    spec = importlib.util.spec_from_file_location("bench_inbox", os.path.join(TOOLS, "bench_inbox.py"))
    bi = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bi)
    # (2026-12-25: the inbox takes a UV-21 flash only as a CI build of the base, tests/test_bench_inbox.py)
    plain = {"id": "a", "who": "t", "freq_mhz": "bench", "minutes": 5,
             "steps": [{"do": "kdh.flash", "image": "job:base.bin", "sha256": "0" * 64}]}
    assert any("the CI artifact's zip" in p for p in bi.remote_rules(plain, "a"))
    assert "kdh.dump" not in bi.REMOTE_NO_STEPS and "kdh.probe" not in bi.REMOTE_NO_STEPS


def test_uv21_module_setting_matches_the_tool():
    """the runner copies modem/uv21mod.py's -D form (it runs from $BLOWFANG_WORK/bin, alone)"""
    sys.path.insert(0, os.path.join(TOOLS, ".."))
    from modem import uv21mod
    assert br.UV21_MOD_DEFINE.pattern == uv21mod.DEFINE.pattern


def test_uv21_module_args(work):
    for step in ({"do": "uv21.mod", "args": ["hello"]},
                 {"do": "uv21.mod", "args": ["regsweep", "SW_REG=0x1F", "SW_VALS=0x1657,0xC65A",
                                              "SW_HZ=439500000", "SW_N=32"]}):
        assert tb.problems(tb.job("m", step)) == "", step
    for step in ({"do": "uv21.mod"},
                 {"do": "uv21.mod", "args": ["../mod/hello"]},
                 {"do": "uv21.mod", "args": ["hello.c"]},
                 {"do": "uv21.mod", "args": ["nosuchmodule"]},
                 {"do": "uv21.mod", "args": ["regsweep", "-include/etc/passwd"]},
                 {"do": "uv21.mod", "args": ["regsweep", "SW_REG=0x1F -O0"]},
                 {"do": "uv21.mod", "args": ["regsweep", "sw_reg=1"]},
                 {"do": "uv21.mod", "args": ["regsweep", "SW_REG=/dev/ttyUSB0"]},
                 {"do": "uv21.mod", "args": ["regsweep"] + [f"A{i}=1" for i in range(17)]},
                 {"do": "uv21.mod", "args": ["hello"], "background": True}):
        assert tb.problems(tb.job("m", step)), step
    rd = str(work / "rd")
    argv, cwd, bg = br.command(tb.job("m"), {"do": "uv21.mod", "args": ["regsweep", "SW_REG=0x1F", "SW_N=8"]}, rd)
    assert argv[1:5] == ["-m", "modem.uv21mod", "run", "/dev/uv21cable"]
    assert argv[5] == os.path.join(os.path.realpath(tb.REPO), "radios", "uv21", "mod", "regsweep.c")
    assert argv[6:10] == ["-D", "SW_REG=0x1F", "-D", "SW_N=8"]
    assert argv[10:12] == ["--key-file", br.key_path()]                  # signed modules
    assert argv[12:14] == ["--log", os.path.join(rd, "uv21mod.log")] and not bg
    assert cwd == os.path.realpath(tb.REPO) and br.uses_cable({"do": "uv21.mod"})



def test_a_receive_only_uv21_module_may_listen_in_the_background(work):
    """[S12] sottorx listens while a Pluto send comes, as uv380.rx does; nothing else may"""
    step = {"do": "uv21.mod", "args": ["sottorx", "SR_S=90"], "background": True}
    assert tb.problems(tb.job("m", step)) == ""
    argv, _, bg = br.command(tb.job("m"), step, str(work / "rd"))
    assert bg and argv[5].endswith(os.path.join("radios", "uv21", "mod", "sottorx.c"))
    assert tb.problems(tb.job("m", {"do": "uv21.mod", "args": ["regsweep"], "background": True}))



def test_the_ports_sotto_receiver_step(work):
    """[S12] uv21.sotto: the port image's own receiver (`um s`), HZ and SECONDS only, may listen in
    the background, holds the UV-21's cable"""
    step = {"do": "uv21.sotto", "args": ["440850000", "60"], "background": True}
    assert tb.problems(tb.job("m", step)) == ""
    argv, _, bg = br.command(tb.job("m"), step, str(work / "rd"))
    assert bg and argv[1:5] == ["-m", "modem.uv21mod", "sotto", "/dev/uv21cable"]
    assert argv[5:9] == ["--hz", "440850000", "--seconds", "60"] and br.uses_cable(step)
    assert tb.problems(tb.job("m", {"do": "uv21.sotto", "args": ["440850000", "0"]})) == ""   # armed
    for bad in (["440850000"], ["4408e5", "60"], ["900000000", "60"], ["440850000", "601"],
                ["440850000", "60", "--log"]):
        assert tb.problems(tb.job("m", {"do": "uv21.sotto", "args": bad})), bad


def test_the_ports_tts_step(work):
    """uv21.tts: Sotto-Micro in the image says HZ (`um t`), speaker only; not in the background;
    holds the UV-21's cable. The tool reads the "tt" lines and fails without the voice's part A."""
    step = {"do": "uv21.tts", "args": ["440850000"]}
    assert tb.problems(tb.job("m", step)) == ""
    argv, _, bg = br.command(tb.job("m"), step, str(work / "rd"))
    assert not bg and argv[1:5] == ["-m", "modem.uv21mod", "tts", "/dev/uv21cable"]
    assert argv[5:7] == ["--hz", "440850000"] and br.uses_cable(step)
    for bad in ([], ["4408e5"], ["1000000000"], ["440850000", "60"]):
        assert tb.problems(tb.job("m", {"do": "uv21.tts", "args": bad})), bad
    assert tb.problems(tb.job("m", dict(step, background=True)))

    from modem import uv21mod

    class Port:
        def __init__(self, text):
            self.rx, self.tx = text.encode(), b""
            self.in_waiting = len(self.rx)

        def write(self, b):
            self.tx += b

        def read(self, n):
            b, self.rx = self.rx[:n], self.rx[n:]
            self.in_waiting = len(self.rx)
            return b
    p = Port("um ok t\ntt begin hz=1a46d650 n=0031\ntt start frames=155 ids=49\n"
             "tt end played=155 late=0\ntt pcm=5f03e8ad n=24800\ntt ret r=0000009b stk=0430\n")
    out = uv21mod.tts(p, 440_850_000, log=lambda t: None, timeout=2)
    assert p.tx == b"um t 1a46d650\n" and out[-1].startswith("tt ret") and len(out) == 5
    with pytest.raises(uv21mod.Failed, match="ttsspi"):
        uv21mod.tts(Port("um ok t\ntt begin hz=1a46d650 n=0031\ntt start frames=-5 ids=49\n"),
                    440_850_000, log=lambda t: None, timeout=2)


def test_inbox_takes_a_uv21_module_from_a_branch():
    spec = importlib.util.spec_from_file_location("bench_inbox", os.path.join(TOOLS, "bench_inbox.py"))
    bi = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bi)
    assert "uv21.mod" in bi.SOURCES_STEPS and "uv21.mod" not in bi.REMOTE_NO_STEPS
    assert bi.module_rel(br, {"do": "uv21.mod", "args": ["regsweep"]}) == ("radios", "uv21", "mod", "regsweep.c")
    assert bi.module_rel(br, {"do": "uv21.mod", "args": ["../x"]}) is None


# ---- mod.run: one step for a RAM module on any radio, over its own cable (Jeff 11-30) ----

def test_mod_run_on_every_radio(work, monkeypatch):
    monkeypatch.setenv("UV380_DEV", "/dev/uv380")
    rd = str(work / "rd")
    repo = os.path.realpath(tb.REPO)
    for radio, name, tail in (("k6", "hello", ("c", "k6", "mod", "hello.c")),
                              ("uv21", "regsweep", ("radios", "uv21", "mod", "regsweep.c")),
                              ("uv380", "c6fmtap", ("firmware", "uv380-openrtx", "mod", "c6fmtap.c"))):
        step = {"do": "mod.run", "radio": radio, "args": [name]}
        assert tb.problems(tb.job("m", step)) == "", step
        argv, cwd, bg = br.command(tb.job("m"), step, rd)
        assert os.path.join(repo, *tail) in argv and cwd == repo and not bg
        assert br.step_battery_radio(step) == radio
    k6 = br.command(tb.job("m"), {"do": "mod.run", "radio": "k6", "args": ["hello", "X=1"], "seconds": 30}, rd)[0]
    assert k6[2:7] == ["--port", "/dev/k6cable", "--key-file", br.key_path(), "run"]
    assert k6[8:] == ["-D", "X=1", "--log", os.path.join(rd, "k6mod.log"), "--seconds", "30"]
    uv21 = br.command(tb.job("m"), {"do": "mod.run", "radio": "uv21", "args": ["regsweep", "SW_N=8"]}, rd)[0]
    assert uv21[1:5] == ["-m", "modem.uv21mod", "run", "/dev/uv21cable"] and uv21[6:8] == ["-D", "SW_N=8"]
    # the K-plug radios hold their cable; the UV-380 is on USB
    assert br.uses_cable({"do": "mod.run", "radio": "k6"}) and br.uses_cable({"do": "mod.run", "radio": "uv21"})
    assert not br.uses_cable({"do": "mod.run", "radio": "uv380"})
    assert br.step_cable({"do": "mod.run", "radio": "k6"}) == "/dev/k6cable"


def test_mod_air_builds_the_uv21_wav_and_never_sends(work):
    """mod.air (Jeff 11-30: over the air only for speaker and mic tests): the signed module as
    D/2400 audio in the run folder; a pluto send step sends it with its own checks"""
    rd = str(work / "rd")
    step = {"do": "mod.air", "radio": "uv21", "args": ["hello"]}
    assert tb.problems(tb.job("m", step)) == ""
    send = {"do": "pluto", "args": ["send", os.path.join(rd, br.MOD_AIR_WAV), "--gain", "-60"]}
    assert tb.problems(tb.job("m", step, send, freq_mhz=440.850)) == ""
    argv, cwd, bg = br.command(tb.job("m"), {"do": "mod.air", "radio": "uv21", "args": ["regsweep", "SW_N=8"]}, rd)
    assert argv[1:4] == ["-m", "modem.uv21mod", "air"] and argv[5:7] == ["-D", "SW_N=8"]
    assert argv[7:] == ["--key-file", br.key_path(), "-o", os.path.join(rd, "mod-air.wav")] and not bg
    assert not br.uses_cable(step)
    for bad in ({"do": "mod.air", "radio": "k6", "args": ["hello"]},                 # k6.upload
                {"do": "mod.air", "radio": "uv380", "args": ["hello"]},
                {"do": "mod.air", "radio": "uv21", "args": ["hello"], "seconds": 30},
                {"do": "mod.air", "radio": "uv21", "args": ["hello"], "background": True},
                {"do": "mod.air", "radio": "uv21", "args": ["nosuchmodule"]}):
        assert tb.problems(tb.job("m", bad)), bad


def test_mod_run_refusals(work):
    for step in ({"do": "mod.run", "args": ["hello"]},                                  # no radio
                 {"do": "mod.run", "radio": "rt950", "args": ["hello"]},                # no loader yet
                 {"do": "mod.run", "radio": "ic7100", "args": ["hello"]},
                 {"do": "mod.run", "radio": "k6", "args": ["../mod/hello"]},
                 {"do": "mod.run", "radio": "k6", "args": ["nosuchmodule"]},
                 {"do": "mod.run", "radio": "k6", "args": ["hello", "X=1 -O0"]},
                 {"do": "mod.run", "radio": "k6", "args": ["hello"], "seconds": 0},
                 {"do": "mod.run", "radio": "k6", "args": ["hello"], "seconds": 9999},
                 {"do": "mod.run", "radio": "uv380", "args": ["c6dmrtx"]},             # keys the UV-380
                 {"do": "mod.run", "radio": "uv380", "args": ["c6fmtap", "X=1"]},      # no -D there
                 {"do": "mod.run", "radio": "uv21", "args": ["hello"], "background": True}):
        assert tb.problems(tb.job("m", step)), step


def test_mod_run_in_the_background(work, monkeypatch):
    monkeypatch.setenv("UV380_DEV", "/dev/uv380")
    """a module that listens while a Pluto send comes: any K6 or UV-380 one (their transmit gates
    hold), the UV-21's receive-only ones"""
    for step in ({"do": "mod.run", "radio": "k6", "args": ["hello"], "background": True},
                 {"do": "mod.run", "radio": "uv380", "args": ["c6m17rx"], "background": True},
                 {"do": "mod.run", "radio": "uv21", "args": ["sottorx"], "background": True}):
        assert tb.problems(tb.job("m", step)) == "", step
        assert br.command(tb.job("m"), step, str(work / "rd"))[2]


def test_inbox_takes_mod_run_from_a_branch():
    spec = importlib.util.spec_from_file_location("bench_inbox", os.path.join(TOOLS, "bench_inbox.py"))
    bi = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bi)
    assert "mod.run" in bi.SOURCES_STEPS and "mod.run" not in bi.REMOTE_NO_STEPS
    assert bi.module_rel(br, {"do": "mod.run", "radio": "k6", "args": ["hello"]}) == ("c", "k6", "mod", "hello.c")
    assert bi.module_rel(br, {"do": "mod.run", "radio": "rt950", "args": ["hello"]}) is None
    assert bi.module_rel(br, {"do": "mod.run", "radio": "k6", "args": ["../x"]}) is None


def test_no_uv32_flash_before_the_radio_says_who_it_is(work, monkeypatch):
    """Jeff 12-07: the target radio is confirmed by what it says on its cable before any flash. A
    UV-32 kdh.flash needs a kdh.identify for the UV-32 before it in the same job, and the tool gets
    that step's result file; "recovery" is the one way round, for a radio stuck in its bootloader"""
    monkeypatch.setenv("UV32_CABLE", "/dev/uv32cable")
    J = lambda *a, **k: tb.job(*a, identify=False, **k)           # noqa: E731  (the steps as written)
    rd = str(work / "rd")
    img, h = tb.stage(work, "dumper.bin", APP)
    who = {"do": "kdh.identify", "radio": "uv32"}
    fl = {"do": "kdh.flash", "radio": "uv32", "image": img, "sha256": h, "commit": "8985332",
          "battery": "Jeff: full, on the charger"}
    assert tb.problems(J("k", who, {"do": "kdh.probe", "radio": "uv32"}, fl)) == ""
    for steps in ((fl,), (fl, who),                                      # none, or only after
                  ({"do": "kdh.identify"}, fl),                          # the UV-21's cable says nothing here
                  ({"do": "kdh.probe", "radio": "uv32"}, fl)):           # the bootloader names no model
        assert "needs a kdh.identify step for the uv32" in tb.problems(J("k", *steps)), steps
    # each flash is checked, and uses its identification up: the dumper answers T, so identify it again
    dump = {"do": "kdh.dump", "radio": "uv32"}
    assert "uses each identification up" in tb.problems(J("k", who, fl, dump, fl))
    assert tb.problems(J("k", who, fl, dump, who, fl)) == ""
    for bad in (None, "", "  ", 7, "x" * 201):
        assert "battery" in tb.problems(J("k", who, dict(fl, battery=bad))), bad
    assert "battery" in tb.problems(J("k", who, {k: v for k, v in fl.items() if k != "battery"}))
    # recovery: a reason in a line, and only where the rule holds
    rec = dict(fl, recovery="left in its bootloader by a failed dumper flash at 03:10Z")
    assert tb.problems(J("k", rec)) == ""
    for bad in ("", "   ", True, "x" * 201):
        assert "recovery" in tb.problems(J("k", dict(fl, recovery=bad))), bad
    assert "recovery only" in tb.problems(J("k", {"do": "kdh.flash", "image": img, "sha256": h,
                                                       "commit": "8985332", "recovery": "why"}))
    # the commands: identify writes this run's result and the kept state; the flash is handed one of them
    state = os.path.join(str(work), "state", "identity.json")
    j = J("uv32-dumper-1", who, fl)
    argv, _, bg = br.command(j, dict(who, args=["--listen-s", "3"]), rd)
    assert argv[2:] == ["identify", "--port", "/dev/uv32cable", "--out", rd, "--radio", "uv32",
                        "--state", state, "--listen-s", "3"] and not bg
    argv, _, _ = br.command(j, fl, rd)
    assert argv[argv.index("--identity") + 1] == os.path.join(rd, "identity-uv32.json")
    assert "--recovery" not in argv and "--state" not in argv
    argv, _, _ = br.command(j, rec, rd)
    assert argv[argv.index("--recovery") + 1] == rec["recovery"] and argv[argv.index("--state") + 1] == state
    assert "--identity" not in argv
    # the UV-21's flash is as it was: no identity option
    argv, _, _ = br.command(j, {"do": "kdh.flash", "image": img, "sha256": h}, rd)
    assert not {"--identity", "--recovery", "--state"} & set(argv)
    # identify's own options only, never in the background, and it holds the cable
    assert tb.problems(J("k", dict(who, args=["--listen-s=2"]))) == ""
    for bad in (dict(who, args=["--state", "/tmp/x"]), dict(who, args=["--port", "/dev/ttyUSB0"]),
                dict(who, args=["--listen-s", "99"]), dict(who, background=True), dict(who, radio="k6")):
        assert tb.problems(J("k", bad)), bad
    assert br.uses_cable(who) and br.step_radio(who) == "uv32"


def test_the_uv32_flash_carries_its_battery_in_the_job(work, monkeypatch):
    """the monitor reads no UV-32 battery, and must not answer with the UV-21's: the flash goes on
    the word in the job, said in the run's log"""
    assert br.step_battery_radio({"do": "kdh.flash", "radio": "uv32"}) is None
    assert br.step_battery_radio({"do": "kdh.flash"}) == "uv21"
    assert br.step_battery_radio({"do": "kdh.flash", "radio": "uv21"}) == "uv21"
    said = []

    class Ctx:
        def say(self, text):
            said.append(text)
    monkeypatch.setattr(br.bb, "flash_ok", lambda *a, **k: (_ for _ in ()).throw(AssertionError("no reading to ask for")))
    br.battery_flash_ok(Ctx(), {"do": "kdh.flash", "radio": "uv32", "battery": "Jeff: full, on the charger"})
    assert said == ["battery, as the job says: Jeff: full, on the charger"]
