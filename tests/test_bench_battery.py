"""tools/bench_battery.py: the battery readings each radio's lines carry, the states and the trend,
the flash rule, and the bench runner's checks around a job (no serial port)."""
import importlib.util
import json
import os
import sys
import time

import pytest

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
bb = sys.modules.get("bench_battery")
if bb is None:
    spec = importlib.util.spec_from_file_location("bench_battery", os.path.join(TOOLS, "bench_battery.py"))
    bb = importlib.util.module_from_spec(spec)
    sys.modules["bench_battery"] = bb
    spec.loader.exec_module(bb)


@pytest.fixture(autouse=True)
def work(tmp_path, monkeypatch):
    monkeypatch.setenv("BLOWFANG_WORK", str(tmp_path))
    (tmp_path / "state").mkdir()
    return tmp_path


K6_CFG = ("K6 CFG why=tick chip=4819 freq=440850000 phy=F frames=XL baud=1800 rates=F12,F18,D24 "
          "stream=0 reg58=3f01 rssi=-121 batt=7820 build=d1fb76f0")

UV380_TUNE = ("tune lvl=16000 fs=48000 emph=0 trim=6100 mark=0 space=0 zero=1 pwr=0 gain=6 freq=441850 "
              "batt=7790")


def test_each_radio_reads_its_own_field():
    assert bb.parse("k6", K6_CFG) == {"mv": 7820}
    assert bb.parse("k6", "PKT seq=1 batt=7000") is None             # only the CFG report counts
    assert bb.parse("k6", "K6 BATT mv=8120 bars=4 in=EX") == {"mv": 8120, "bars": 4}   # EXPLORE's line
    assert bb.parse("k6", "K6 BATT mv=0 bars=0 in=EX") is None
    assert bb.parse("k6", "K6 EX try 440850000 off=0") is None
    assert bb.parse("uv21", "alive surf s=000a stk=0974 bat_adc=2570 bars=4") == {"adc": 2570, "bars": 4, "est_mv": 7699}
    assert bb.parse("uv21", "alive sotto s=0014 bat_adc=2537 bars=4") == {"adc": 2537, "bars": 4, "est_mv": 7600}
    assert bb.parse("uv21", "alive surf") is None
    assert bb.parse("rt950", "surf bat 7.6 V rssi -120") == {"mv": 7600}
    assert bb.parse("uv380", "tune lvl=3 pwr=0 freq=441850") is None                # an older image
    assert bb.parse("uv380", UV380_TUNE) == {"mv": 7790}
    assert bb.parse("uv380", "2026-11-30T23:40:00Z UV-380 " + UV380_TUNE) == {"mv": 7790}   # a job's log
    assert bb.parse("uv380", "K6 CFG batt=7820") is None


MINI_ID = ("BFSY 7 rf=4829 r30=BFF1 spi=41BB07FF hz=440850000 lv=085 sq=0 mon=0 tune=1 tkf=0 bus=0A bop=245 "
           "ms=5082102 wd=1C mod=2 key=FF ptt=0 lcdfault=0 bat=731 mv=7949 cal=1 nor=C46015 pam=B4")


def test_the_mini_is_asked_at_its_own_speed_and_reads_volts_on_the_stock_scale(work):
    assert bb.ASK["uv5rmini"] == b"BFID\r\n" and bb.BAUDS["uv5rmini"] == 9600
    assert bb.parse("uv5rmini", MINI_ID) == {"adc": 731, "n8": 182, "mv": 7949}
    assert bb.parse("uv5rmini", "19:03:00.085: " + MINI_ID) == {"adc": 731, "n8": 182, "mv": 7949}   # a job's log
    assert [bb.mini_mv(n) for n in (772, 580, 581)] == [8395, 6307, 6318]     # as the image's BATT_MV
    assert bb.parse("uv5rmini", "BFSY 7 rx hz=440850000 lv=085 no=45 gl=60 sq=0 ms=11931 bat=731") is None
    assert bb.parse("uv5rmini", "link tx D q=01 r=0 bat=731/729") is None         # a module's line is not it
    assert bb.parse("uv5rmini", MINI_ID.replace("bat=731", "bat=0")) is None      # the converter did not answer
    r, st, why = bb.read_radio("uv5rmini", "/dev/mini", lines=lines("junk", MINI_ID))
    assert (r, st) == ({"adc": 731, "n8": 182, "mv": 7949}, "OK") and why.startswith("7949 mV") and "amplifier" not in why
    assert bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID.replace("bat=731", "bat=630")))[1] == "WARN"
    r, st, why = bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID.replace("bat=731", "bat=590")))
    assert st == "LOW" and "no flash" in why and "amplifier off only" not in why      # 6416 mV: over the gate's mark
    r, st, why = bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID.replace("bat=731", "bat=580")))
    assert st == "LOW" and r["mv"] == 6307 and "under 6310 mV its image keys with the amplifier off only" in why
    # image 6's report has no bat=: said so, and the read ends at that line
    six = MINI_ID.replace("BFSY 7", "BFSY 6").split(" bat=")[0]
    r, st, why = bb.read_radio("uv5rmini", "/dev/mini", lines=lines(six, MINI_ID))
    assert (r, st) == (None, "UNKNOWN") and "before image 7" in why
    r, st, why = bb.read_radio("uv5rmini", "/dev/mini", lines=iter([None] * 3), seconds=0)
    assert st == "UNKNOWN" and "no answer to BFID" in why
    (work / "state").mkdir(exist_ok=True)
    (work / "state" / "battery-limits.json").write_text('{"uv5rmini": {"low_n8": 185}}')
    assert bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID))[1] == "LOW"
    row = (work / "state" / "battery" / "uv5rmini.csv").read_text().splitlines()[0].split(",")
    assert row[1] == "7949" and row[2] == "OK" and row[-2:] == ["731", ""]        # the mV and the counts


def test_a_mini_flash_is_refused_on_a_low_battery_and_goes_when_unknown(work):
    br = runner()

    class Ctx:
        said = []

        def say(self, s):
            self.said.append(s)
    assert br.step_battery_radio({"do": "mini.flash"}) == "uv5rmini" and "mini.flash" in br.FLASH_STEPS
    assert br.job_radios({"steps": [{"do": "mini.system", "ask": "id"}]}) == ["uv5rmini"]
    bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID.split(" bat=")[0]))
    br.battery_flash_ok(Ctx(), {"do": "mini.flash"})                 # an older image: a note, not a stop
    assert "UNKNOWN" in Ctx.said[-1]
    bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID.replace("bat=731", "bat=590")))
    with pytest.raises(br.Refused, match="low battery"):
        br.battery_flash_ok(Ctx(), {"do": "mini.flash"})
    bb.read_radio("uv5rmini", "/dev/mini", lines=lines(MINI_ID))
    br.battery_flash_ok(Ctx(), {"do": "mini.flash"})


def test_the_uv380_is_asked_and_an_older_image_says_so():
    assert bb.ASK["uv380"] == b"tune\r\n"
    assert bb.read_radio("uv380", "/dev/uv380", lines=lines("heard x", UV380_TUNE))[:2] == ({"mv": 7790}, "OK")
    r, st, why = bb.read_radio("uv380", "/dev/uv380", lines=lines("tune lvl=16000 pwr=0 freq=441850", UV380_TUNE))
    assert (r, st) == (None, "UNKNOWN") and "before 2026-11-30" in why
    assert bb.read_radio("uv380", None, why_none="no port")[1] == "MISSING"   # it answered above


def lines(*ls):
    for ln in ls:
        yield ln


def test_a_report_without_the_field_ends_the_read_at_once():
    t = iter(range(100))
    clock = lambda: next(t)                                   # noqa: E731
    assert bb.read_lines(lines("boot", "alive surf", "alive surf bat_adc=2570"), "uv21", 50, clock) == (None, 2)
    assert bb.read_lines(lines(None, "x", K6_CFG), "k6", 50, clock) == ({"mv": 7820}, 2)
    assert bb.read_lines(iter([None] * 10), "rt950", 3, clock) == (None, 0)


def test_states():
    lim = dict(bb.LIMITS)
    assert bb.classify("k6", {"mv": 7800}, 1, [], lim)[0] == "OK"
    assert bb.classify("k6", {"mv": 7100}, 1, [], lim)[0] == "WARN"
    assert bb.classify("k6", {"mv": 6900}, 1, [], lim)[0] == "LOW"
    assert bb.classify("k6", {"mv": 8400}, 1, [], lim)[0] == "CHARGER"
    assert bb.classify("k6", None, 3, [], lim)[0] == "UNKNOWN"             # never OK without a number
    assert bb.classify("uv21", None, 0, [], lim)[0] == "SILENT"
    assert bb.classify("uv380", None, 0, [], lim)[0] == "UNKNOWN"
    assert [bb.classify("uv21", {"adc": 2000, "bars": b}, 1, [], lim)[0] for b in (0, 1, 2, 4)] == \
        ["LOW", "WARN", "OK", "OK"]                            # the UV-21 by its own bars, not volts
    why = bb.classify("uv21", {"adc": 2570, "bars": 4, "est_mv": 7699}, 1, [], lim)[1]
    assert "about 7.70 V" in why and "default calibration" in why and "by the bars" in why


def test_the_uv21_estimate_takes_the_radios_own_calibration(work):
    (work / "state" / "battery-limits.json").write_text(json.dumps({"uv21": {"cal_raw": 2600}}))
    assert bb.parse("uv21", "alive surf bat_adc=2600 bars=3")["est_mv"] == 7600
    assert "its own calibration" in bb.classify("uv21", {"adc": 2600, "bars": 3, "est_mv": 7600}, 1, [])[1]


def test_a_k6_in_explore_says_so_and_its_battery_line_reads():
    r, st, why = bb.read_radio("k6", "/dev/k6", lines=lines("K6 EX try 440850000 off=0", "K6 EX auto 1 listens=2"))
    assert (r, st) == (None, "UNKNOWN") and "in EXPLORE" in why
    r, st, why = bb.read_radio("k6", "/dev/k6", lines=lines("K6 EX try 1 off=0", "K6 BATT mv=7810 bars=3 in=EX"))
    assert (r, st) == ({"mv": 7810, "bars": 3}, "OK") and bb.last("k6")["mv"] == 7810


def test_a_uv380_that_answered_and_left_usb_is_missing(work):
    assert bb.read_radio("uv380", None)[1:] == ("UNKNOWN", "no cable known for it")   # never seen
    bb.read_radio("uv380", "/dev/uv380", lines=lines("tune lvl=16000 pwr=0 freq=441850"))
    seen = bb.last("uv380")["seen"]
    r, st, why = bb.read_radio("uv380", None, why_none="no 0483:5740 port")
    assert st == "MISSING" and seen in why and "flat" in why and bb.last("uv380")["seen"] == seen
    assert bb.flash_ok("uv380")[0]                               # a recovery flash still goes


def test_missing_finds_the_last_answer_in_the_csv_from_before_seen(work):
    d = work / "state" / "battery"
    d.mkdir()
    (d / "uv380.csv").write_text("2026-12-01T02:42:08Z,,UNKNOWN,no batt= on its tune line,,\n"
                                 "2026-12-01T03:55:48Z,,UNKNOWN,no cable known for it,,\n")
    st, why = bb.read_radio("uv380", None, why_none="the UV-380: 0 ports")[1:]
    assert st == "MISSING" and "2026-12-01T02:42:08Z" in why


def test_a_falling_trend_warns_before_the_level_does():
    now = time.time()
    past = [(now - 50 * 60, 7800), (now - 30 * 60, 7600), (now - 10 * 60, 7400)]   # -10 mV/min
    st, why = bb.classify("k6", {"mv": 7300}, 1, past, dict(bb.LIMITS))
    assert st == "WARN" and "falling" in why                    # above 7200, but at 7000 in ~30 min
    st2, _ = bb.classify("k6", {"mv": 7400}, 1, [(now - 50 * 60, 7420), (now - 25 * 60, 7410)], dict(bb.LIMITS))
    assert st2 == "OK"


def test_limits_per_radio(work):
    (work / "state" / "battery-limits.json").write_text(json.dumps({"uv21": {"low_mv": 3300, "warn_mv": 3500,
                                                                             "charger_mv": 4150}}))
    assert bb.limits("uv21")["low_mv"] == 3300 and bb.limits("k6")["low_mv"] == 7000


def test_record_history_and_the_flash_rule(work):
    assert bb.flash_ok("k6")[0]                                  # nothing read yet: a note, not a stop
    mv, st, why = bb.read_radio("k6", "/dev/k6", lines=lines(K6_CFG))
    assert (mv, st) == ({"mv": 7820}, "OK") and bb.last("k6")["mv"] == 7820
    assert bb.history("k6")[-1][1] == 7820
    assert bb.flash_ok("k6")[0]
    bb.read_radio("k6", "/dev/k6", lines=lines(K6_CFG.replace("7820", "6800")))
    ok, why = bb.flash_ok("k6")
    assert not ok and "LOW" in why
    assert bb.flash_ok("k6", now=time.time() + bb.STALE_S + 60)[0]   # stale: says nothing
    assert bb.read_radio("uv21", "/dev/uv21", busy=lambda d: True)[1] == "UNKNOWN"
    assert bb.read_radio("uv21", None)[1] == "UNKNOWN"
    assert (work / "state" / "battery" / "k6.csv").read_text().count("\n") == 2
    bb.read_radio("uv21", "/dev/uv21", lines=lines("alive surf s=000a stk=0974 bat_adc=2570 bars=4"))
    assert bb.last("uv21")["adc"] == 2570 and bb.last("uv21")["state"] == "OK" and bb.history("uv21") == []


def runner():
    br = sys.modules.get("bench_runner")
    if br is None:
        spec = importlib.util.spec_from_file_location("bench_runner", os.path.join(TOOLS, "bench_runner.py"))
        br = importlib.util.module_from_spec(spec)
        sys.modules["bench_runner"] = br
        spec.loader.exec_module(br)
    return br


def test_the_runner_reads_the_radios_a_job_touches(monkeypatch):
    br = runner()
    assert br.bb is bb
    job = {"steps": [{"do": "k6.upload"}, {"do": "pluto"}, {"do": "logger", "radio": "uv21"},
                     {"do": "kdh.flash"}, {"do": "wait"}, {"do": "uv380.cmd"}]}
    assert br.job_radios(job) == ["k6", "uv21", "uv380"]
    assert br.job_radios({"steps": [{"do": "logger"}]}) == ["k6"]
    seen = []
    monkeypatch.setattr(br, "battery_read", lambda r: seen.append(r) or ({"mv": 7800}, "OK", "7800 mV"))
    said = []
    out = br.battery_check(["k6", "uv21"], "before j1", say=said.append)
    assert seen == ["k6", "uv21"] and out["k6"][1] == "OK" and said[0].startswith("battery k6 OK (before j1)")

    def boom(r):
        raise OSError("gone")
    monkeypatch.setattr(br, "battery_read", boom)
    assert br.battery_check(["k6"], "idle")["k6"][1] == "UNKNOWN"      # never stops the runner


def test_no_flash_on_a_low_battery():
    br = runner()

    class Ctx:
        said = []

        def say(self, s):
            self.said.append(s)
    bb.read_radio("k6", "/dev/k6", lines=lines(K6_CFG.replace("7820", "6800")))
    with pytest.raises(br.Refused, match="low battery"):
        br.battery_flash_ok(Ctx(), {"do": "k6.install"})
    br.battery_flash_ok(Ctx(), {"do": "k6.upload"})                  # not a flash: no rule
    bb.read_radio("uv21", "/dev/uv21", lines=lines("boot", "alive surf"))
    br.battery_flash_ok(Ctx(), {"do": "kdh.flash"})                  # UNKNOWN: a note, not a stop
    assert "UNKNOWN" in Ctx.said[-1]
    bb.read_radio("uv21", "/dev/uv21", lines=iter([None] * 3), seconds=0)
    br.battery_flash_ok(Ctx(), {"do": "kdh.flash"})                  # SILENT: maybe in its bootloader,
    assert "SILENT" in Ctx.said[-1]                                    # where a recovery flash must go


def test_a_reading_takes_the_serial_lock_and_leaves_a_held_one_alone(monkeypatch, work):
    import fcntl
    br = runner()
    monkeypatch.setenv("K6_CABLE", "/dev/k6cable")
    got = []
    monkeypatch.setattr(bb, "read_radio", lambda radio, port, busy=lambda d: False, **k:
                        got.append((radio, port, busy(port))) or (None, "UNKNOWN", "x"))
    monkeypatch.setattr(br, "port_users", lambda dev: [])
    br.battery_read("k6")
    assert got[-1] == ("k6", "/dev/k6cable", False)
    assert not os.path.exists(br.kb.path("serial_owner"))          # let go after
    os.makedirs(os.path.dirname(br.kb.path("serial_lock")), exist_ok=True)
    lk = open(br.kb.path("serial_lock"), "a")
    fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)                    # a serial-hold logger
    br.battery_read("k6")
    assert got[-1][2] is True and "serial-hold" in got[-1][1]
    lk.close()


def test_the_selftest_samples_the_installed_runners_worktree(work, monkeypatch):
    br = runner()
    monkeypatch.setenv("BLOWFANG_REPO", str(work / "stale"))
    assert br.selftest_checkout() == str(work / "stale")             # nothing installed: ~/blowfang
    c = "7e8648a1" + "0" * 32
    (work / "bin").mkdir()
    (work / "bin" / ".installed.json").write_text(json.dumps({"commit": c}))
    assert br.selftest_checkout() == str(work / "stale")             # its worktree isn't there
    wt = work / "worktrees" / ("inbox-" + c[:12])
    wt.mkdir(parents=True)
    assert br.selftest_checkout() == str(wt)


def test_log_tail_reads_only_what_came_since_the_last_look(work):
    log = work / "k6.log"
    log.write_text("boot\n" + K6_CFG + "\n")
    tail = bb.LogTail()
    assert bb.read_logs("k6", tail, [str(log)])[0] == {"mv": 7820}
    r, st, why = bb.read_logs("k6", tail, [str(log)])               # nothing new: UNKNOWN, not 7820 again
    assert r is None and st == "UNKNOWN"
    with open(log, "a") as f:
        f.write(K6_CFG.replace("7820", "7790") + "\nPKT seq=3\n")
    r, st, why = bb.read_logs("k6", tail, [str(log), str(work / "missing.log")])
    assert r == {"mv": 7790} and "job's logs" in why


def test_the_watch_reads_free_radios_by_cable_and_held_ones_by_their_logs(work, monkeypatch):
    br = runner()
    rd = work / "run"
    rd.mkdir()
    (rd / "uv21mod.log").write_text("um run\nalive sotto s=0014 bat_adc=2570 bars=4\n")
    (rd / "k6.log").write_text(K6_CFG + "\n")                       # the job doesn't hold the K6
    free = []
    monkeypatch.setattr(br, "battery_read_free", lambda r: free.append(r) or ({"mv": 7700}, "OK", "7700 mV"))
    job = {"id": "spk1", "steps": [{"do": "uv21.sotto", "args": ["440850000", "5000"]}, {"do": "wait"}]}
    w = br.BatteryWatch(job, str(rd), every=3600)
    out = w.look()
    assert free == ["k6", "rt950", "uv380", "uv5rmini"]             # never the UV-21's own cable
    assert out["uv21"][0] == {"adc": 2570, "bars": 4, "est_mv": 7699} and out["uv21"][1] == "OK"
    assert w.look()["uv21"][1] == "UNKNOWN"                          # no new alive line since
    w.start()
    w.stop()
    assert not w.is_alive()


def test_an_rt950_flash_needs_a_fresh_reading(work, monkeypatch):
    """2026-12-02: an upload started at 5.7 V on a radio powered straight into its bootloader
    (no reading at all); the RT-950's rule wants a fresh one with volts in it"""
    br = runner()

    class Ctx:
        said = []

        def say(self, s):
            self.said.append(s)
    step = {"do": "rt950.flash"}
    ok, why = bb.flash_ok("rt950", strict=True)
    assert not ok and "power it on" in why
    with pytest.raises(br.Refused, match="low battery"):
        br.battery_flash_ok(Ctx(), step)
    br.battery_flash_ok(Ctx(), dict(step, recovery="stock restore: SURF won't boot"))   # the old rule
    bb.read_radio("rt950", "/dev/rt950", lines=lines("bat 5.7 V LOW"))
    with pytest.raises(br.Refused, match="5700 mV"):
        br.battery_flash_ok(Ctx(), step)
    bb.read_radio("rt950", "/dev/rt950", lines=lines("bat 8.1 V"))
    br.battery_flash_ok(Ctx(), step)
    assert "8100 mV" in Ctx.said[-1]
    bb.read_radio("rt950", "/dev/rt950", busy=lambda d: True)       # an UNKNOWN after it: the volts still count
    br.battery_flash_ok(Ctx(), step)
    assert not bb.flash_ok("rt950", now=time.time() + bb.STALE_S + 60, strict=True)[0]    # stale
    assert bb.flash_ok("k6")[0]                                     # the other radios keep the old rule


def test_the_rt950_reading_finds_the_radtel_cable(monkeypatch):
    br = runner()
    monkeypatch.delenv("RT950_CABLE", raising=False)
    monkeypatch.setattr(br, "rt950_cable", lambda ids: ids == "1a86:7523" and "/dev/ttyUSB3")
    assert br.battery_port("rt950") == "/dev/ttyUSB3"

    def refused(ids):
        raise br.Refused("2 ports")
    monkeypatch.setattr(br, "rt950_cable", refused)
    assert br.battery_port("rt950") is None


def test_the_runner_says_why_the_uv380_has_no_port(monkeypatch):
    br = runner()

    def none():
        raise br.Refused("the UV-380: 0 ports with USB ids 0483:5740")
    monkeypatch.setattr(br, "uv380_port", none)
    monkeypatch.setattr(br, "usb_present", lambda v, p: False)
    assert br.battery_read("uv380")[1:] == ("UNKNOWN", "the UV-380: 0 ports with USB ids 0483:5740")
    monkeypatch.setattr(br, "usb_present", lambda v, p: (v, p) == ("0483", "df11"))
    assert "DFU bootloader" in br.battery_read_free("uv380")[2]


def test_the_minis_port_opens_with_dtr_and_rts_low(monkeypatch):
    # pyserial raises DTR and RTS when it opens a port; the Mini's own tools hold them low, and a
    # battery read that raised them ended the idle screensaver module in a watchdog restart
    import types
    seen = []

    class Port:
        def __init__(self, port=None, baudrate=9600, timeout=None):
            self.port, self.baudrate, self.timeout = port, baudrate, timeout
            self.dtr = self.rts = True
            self.is_open = port is not None
            if self.is_open:
                seen.append(("open", self.dtr, self.rts))

        def open(self):
            self.is_open = True
            seen.append(("open", self.dtr, self.rts))

        def write(self, b):
            pass

        def read(self, n):
            return b"BFSY 8 rf=4829 mod=2 bat=741 mv=8058\r\n"

        def close(self):
            pass

    monkeypatch.setitem(sys.modules, "serial", types.SimpleNamespace(Serial=Port))
    assert "uv5rmini" in bb.LINES_LOW
    g = bb.serial_lines("/dev/null", b"BFID\r\n", 9600, low=True)
    assert next(g).startswith("BFSY")
    g.close()
    assert seen == [("open", False, False)]
    g = bb.serial_lines("/dev/null", None, 9600)
    next(g)
    g.close()
    assert seen[-1] == ("open", True, True)
