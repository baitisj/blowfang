"""the bench runner's UV-21 Pro steps (kdh.probe, kdh.dump, kdh.flash, kdh.console:
tools/uv21_kdh.py) and the inbox's refusal of the flash."""
import importlib.util
import os
import sys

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
    assert argv[2:4] == ["flash", "--port"] and argv[-4:] == ["--image", os.path.realpath(p), "--sha256", h]
    argv, _, _ = br.command(j, {"do": "kdh.flash", "image": p, "sha256": h, "args": ["--listen-after-s=30"]}, rd)
    assert argv[-1] == "--listen-after-s=30"
    for do in ("kdh.probe", "kdh.dump", "kdh.flash", "kdh.console"):
        assert br.uses_cable({"do": do})


def test_inbox_refuses_the_flash():
    spec = importlib.util.spec_from_file_location("bench_inbox", os.path.join(TOOLS, "bench_inbox.py"))
    bi = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bi)
    assert "kdh.flash" in bi.REMOTE_NO_STEPS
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
    assert argv[10:12] == ["--log", os.path.join(rd, "uv21mod.log")] and not bg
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


def test_inbox_takes_a_uv21_module_from_a_branch():
    spec = importlib.util.spec_from_file_location("bench_inbox", os.path.join(TOOLS, "bench_inbox.py"))
    bi = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(bi)
    assert "uv21.mod" in bi.SOURCES_STEPS and "uv21.mod" not in bi.REMOTE_NO_STEPS
    assert bi.module_rel(br, {"do": "uv21.mod", "args": ["regsweep"]}) == ("radios", "uv21", "mod", "regsweep.c")
    assert bi.module_rel(br, {"do": "uv21.mod", "args": ["../x"]}) is None
