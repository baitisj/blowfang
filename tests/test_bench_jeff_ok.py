"""tools/bench_jeff_ok.py: one job's OK'd transmission outside 70 cm, through the runner's job checks
and pluto_bench's own gate; every other job and frequency still refused."""
import datetime
import os
import sys

import pytest

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
import bench_jeff_ok as jo  # noqa: E402
import pluto_bench as pl  # noqa: E402
from test_bench_runner import br, job, work  # noqa: E402,F401  (work: the runner's test fixture)

DAY = datetime.date(2026, 12, 10)
ENTRY = {"hz": 146_520_000, "until": "2026-12-16", "gain_max": -30.0, "why": "test"}


@pytest.fixture
def table(monkeypatch):
    monkeypatch.setattr(jo, "OK", {"t-2m": dict(ENTRY)})
    monkeypatch.setattr(br, "jeff_ok_table", lambda job: jo)       # the runner loads its own copy

    class Day(datetime.date):
        @classmethod
        def today(cls):
            return DAY
    monkeypatch.setattr(jo.datetime, "date", Day)


def test_entry_by_job_and_day(table):
    assert jo.entry("t-2m")["hz"] == 146_520_000
    assert jo.entry("t-2m", today=datetime.date(2026, 12, 17)) is None     # past its day
    assert jo.entry("other") is None
    assert jo.entry(None) is None


def test_allows_only_its_frequency_and_power(table):
    assert jo.allows("t-2m", 146_520_000, -50)
    assert jo.allows("t-2m", 146_520_000, -30)
    assert not jo.allows("t-2m", 146_520_000, -20)
    assert not jo.allows("t-2m", 146_540_000)
    assert jo.allows("t-2m", 146_540_000, span_hz=jo.SPAN_HZ)
    assert not jo.allows("t-2m", 147_520_000, span_hz=jo.SPAN_HZ)
    assert not jo.allows("other", 146_520_000)


def test_pluto_gate(table, monkeypatch):
    monkeypatch.setattr(pl, "JEFF_OK", None)
    with pytest.raises(SystemExit):
        pl.check_tx(146_520_000, 0, -50)
    monkeypatch.setattr(pl, "JEFF_OK", "t-2m")
    assert pl.check_tx(146_520_000, 0, -50) == 146_520_000
    for hz, gain in [(146_520_000, -20), (146_700_000, -50), (52_525_000, -50), (121_500_000, -50)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, 0, gain)
    monkeypatch.setattr(pl, "JEFF_OK", "other")
    with pytest.raises(SystemExit):
        pl.check_tx(146_520_000, 0, -50)


def test_runner_lets_only_that_job_send(table, work):  # noqa: F811
    wav = str(work / "t.wav")
    st = {"do": "pluto", "args": ["steps", wav, "--gains", "-50,-30", "--hz", "146520000"]}
    assert br.check_job(job("t-2m", st, freq_mhz="bench")) == []
    assert [p for p in br.check_job(job("t-2m", st, freq_mhz=440.850)) if "whole bench" in p]
    assert [p for p in br.check_job(job("other", st, freq_mhz="bench")) if "Hz is outside" in p]
    off = dict(st, args=st["args"][:-1] + ["146600000"])
    assert [p for p in br.check_job(job("t-2m", off, freq_mhz="bench")) if "Hz is outside" in p]
    sneak = dict(st, args=st["args"] + ["--jeff-ok", "t-2m"])
    assert [p for p in br.check_job(job("other", sneak, freq_mhz="bench")) if "--jeff-ok" in p]


def test_runner_finds_the_table(work):  # noqa: F811
    m = br.jeff_ok_table(job("x"))
    assert m is not None and "mini-fm2m-a" in m.OK


def test_runner_passes_the_job(table, work):  # noqa: F811
    st = {"do": "pluto", "args": ["steps", "/tmp/t.wav", "--gains", "-50", "--hz", "146520000"]}
    argv = br.command(job("t-2m", st, freq_mhz="bench"), st, br.run_dir("t-2m"))[0]
    assert argv[argv.index("--jeff-ok") + 1] == "t-2m"
    st2 = dict(st, args=["steps", "/tmp/t.wav", "--gains", "-50", "--hz", "440850000"])
    assert "--jeff-ok" not in br.command(job("other", st2, freq_mhz="bench"), st2, br.run_dir("other"))[0]


def test_standing_channel_any_job(monkeypatch, work):  # noqa: F811
    """Jeff 2026-12-17: the standing channels at the project rule's -3 dB, the carrier within
    CHANNEL_SPAN_HZ (6 kHz) of the channel's centre"""
    monkeypatch.setattr(br, "jeff_ok_table", lambda job: jo)
    assert jo.channel(145_750_000)["gain_max"] == -3.0
    assert jo.channel(145_760_000) is None
    assert jo.channel(145_756_000, jo.CHANNEL_SPAN_HZ)["hz"] == 145_750_000
    assert jo.channel(145_756_001, jo.CHANNEL_SPAN_HZ) is None
    assert jo.channel_gain_cap(145_751_000, -30.0) == -3.0
    assert jo.channel_gain_cap(440_850_000, -30.0) == -30.0
    monkeypatch.setattr(pl, "JEFF_OK", None)
    assert pl.check_tx(145_750_000, 0, -50) == 145_750_000
    assert pl.check_tx(145_750_000, 0, -3) == 145_750_000
    assert pl.check_tx(145_750_000, -5_000, -30) == 145_755_000
    assert pl.check_tx(145_751_000, 0, -10) == 145_751_000           # an offset carrier, loud
    for hz, off, gain in [(145_750_000, 0, -2), (145_757_000, 0, -50), (145_765_000, 0, -50),
                          (145_800_000, 0, -50)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, off, gain)
    with pytest.raises(SystemExit):
        pl.check_tx(145_750_000, 0, -50, 400_000)                 # the LO and image outside the span
    with pytest.raises(SystemExit):
        pl.check_tx(440_850_000, 0, -20)                          # 70 cm keeps the tools' -30
    wav = str(work / "t.wav")
    st = {"do": "pluto", "args": ["send", wav, "--gain", "-40", "--hz", "145750000"]}
    assert br.check_job(job("anyone", st, freq_mhz="bench")) == []
    assert [p for p in br.check_job(job("anyone", st, freq_mhz=440.850)) if "whole bench" in p]
    loud = dict(st, args=["send", wav, "--gain", "-3", "--hz", "145750500"])
    assert br.check_job(job("anyone", loud, freq_mhz="bench")) == []
    louder = dict(st, args=["send", wav, "--gain", "-2", "--hz", "145750000"])
    assert [p for p in br.check_job(job("anyone", louder, freq_mhz="bench")) if "above -3" in p]
    st220 = dict(st, args=["send", wav, "--gain", "-40", "--hz", "223440000"])
    assert br.check_job(job("anyone", st220, freq_mhz="bench")) == []
    assert jo.channel(223_440_000)["gain_max"] == -3.0
    assert pl.check_tx(223_440_000, 0, -10) == 223_440_000
    with pytest.raises(SystemExit):
        pl.check_tx(223_440_000, 0, -2)
    near = dict(st, args=["send", wav, "--gain", "-40", "--hz", "145760000"])
    assert [p for p in br.check_job(job("anyone", near, freq_mhz="bench")) if "Hz is outside" in p]
    off70 = dict(st, args=["send", wav, "--gain", "-20", "--hz", "440850000"])
    assert [p for p in br.check_job(job("anyone", off70)) if "above -30" in p]
    assert "--jeff-ok" not in br.command(job("anyone", st, freq_mhz="bench"), st, br.run_dir("anyone"))[0]


HF = {"hz": 1_874_000, "rig": "ic7100", "mode": "PKTUSB", "until": "2026-12-16", "why": "test"}


@pytest.fixture
def hf_table(table, monkeypatch):
    monkeypatch.setattr(jo, "OK", {"t-2m": dict(ENTRY), "t-hf": dict(HF)})


def test_rig_entries_stay_with_their_rig(hf_table):
    assert jo.entry("t-hf") is None                                   # not the Pluto's
    assert jo.entry("t-hf", rig="ic7100")["mode"] == "PKTUSB"
    assert jo.entry("t-2m", rig="ic7100") is None
    assert jo.allows("t-hf", 1_874_000, rig="ic7100")
    assert not jo.allows("t-hf", 1_874_000)
    assert not jo.allows("t-hf", 1_875_000, rig="ic7100")
    assert not jo.allows("t-hf", 145_750_000, rig="ic7100")           # standing channels: the Pluto's
    for hz in (1_874_000, 52_000_000):
        with pytest.raises(SystemExit):
            pl.check_tx(hz, 0, -50)


def test_runner_ic7100_under_the_ok(hf_table, work):  # noqa: F811
    wav = str(work / "t.wav")
    open(wav, "wb").close()
    tune = {"do": "ic7100.tune", "hz": 1_874_000, "mode": "PKTUSB"}
    send = {"do": "ic7100", "args": ["send", wav, "--freq", "1874000", "--force-id"]}
    back = {"do": "ic7100.tune", "hz": 440_850_000}
    assert br.check_job(job("t-hf", tune, send, back, freq_mhz="bench")) == []
    assert [p for p in br.check_job(job("other", tune, send, freq_mhz="bench")) if "Hz is outside" in p]
    usb70 = dict(tune, hz=440_850_000)
    assert [p for p in br.check_job(job("t-hf", usb70, freq_mhz="bench")) if "mode PKTFM" in p]
    am = dict(tune, mode="AM")
    assert [p for p in br.check_job(job("t-hf", am, freq_mhz="bench")) if "mode PKTFM" in p]
    sneak = dict(send, args=send["args"] + ["--jeff-ok", "t-hf"])
    assert [p for p in br.check_job(job("t-hf", sneak, freq_mhz="bench")) if "--jeff-ok" in p]
    pluto = {"do": "pluto", "args": ["send", wav, "--gain", "-40", "--hz", "1874000"]}
    assert [p for p in br.check_job(job("t-hf", pluto, freq_mhz="bench")) if "Hz is outside" in p]
    argv = br.command(job("t-hf", send, freq_mhz="bench"), send, br.run_dir("t-hf"))[0]
    assert argv[argv.index("send") + 1:argv.index("send") + 3] == ["--jeff-ok", "t-hf"]
    argv = br.command(job("other", send, freq_mhz="bench"), send, br.run_dir("other"))[0]
    assert "--jeff-ok" not in argv


def test_k6_bench_send_gate(hf_table, monkeypatch):
    import k6_bench as kb
    monkeypatch.setitem(sys.modules, "bench_jeff_ok", jo)

    def rig(mode):
        return lambda *a: mode if a == ("m",) else ""
    assert kb.jeff_ok_send("t-hf", 1_874_000, rig("PKTUSB\n0"))
    assert not kb.jeff_ok_send("t-hf", 1_875_000, rig("PKTUSB\n0"))
    assert not kb.jeff_ok_send(None, 1_874_000, rig("PKTUSB\n0"))
    assert not kb.jeff_ok_send("t-2m", 146_520_000, rig("PKTFM\n0"))     # a Pluto entry: not the IC-7100's
    with pytest.raises(SystemExit):
        kb.jeff_ok_send("t-hf", 1_874_000, rig("AM\n0"))


def test_13cm_marker_entry(monkeypatch):
    """the real table: the 13 cm marker on 2405.000 MHz only, gain -30 or lower, until 12-19"""
    day = datetime.date(2026, 12, 12)
    assert jo.entry("mini-bt2405-a", today=day)["hz"] == 2_405_000_000
    assert jo.entry("mini-bt2405-a", today=datetime.date(2026, 12, 20)) is None
    assert jo.allows("mini-bt2405-a", 2_405_000_000, -30, today=day)
    assert not jo.allows("mini-bt2405-a", 2_405_000_000, -20, today=day)
    assert not jo.allows("mini-bt2405-a", 2_450_000_000, -40, today=day, span_hz=jo.SPAN_HZ)
    assert jo.entry("mini-bt2405-a", today=day, rig="ic7100") is None
    assert jo.allows("mini-bt2405-l", 2_405_000_000, -30, today=day)   # Jeff 2026-12-12 15:52Z: six more runs
    assert jo.entry("mini-bt2405-m", today=day) is None

    class Day(datetime.date):
        @classmethod
        def today(cls):
            return day
    monkeypatch.setattr(jo.datetime, "date", Day)
    monkeypatch.setattr(pl, "JEFF_OK", "mini-bt2405-b")
    assert pl.check_tx(2_405_000_000, 0, -30) == 2_405_000_000
    for hz, gain in [(2_405_000_000, -20), (2_420_000_000, -40), (2_450_000_000, -40)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, 0, gain)


def test_13cm_packets_entry():
    """packets on 2405 only under the packets OK (Jeff 2026-12-12 16:39Z), not the CW marker's"""
    day = datetime.date(2026, 12, 12)
    assert jo.OK["mini-btpkt-a"]["packets"] is True
    assert not jo.OK["mini-bt2405-h"].get("packets")
    assert jo.allows("mini-btpkt-f", 2_405_000_000, -30, today=day)
    assert not jo.allows("mini-btpkt-a", 2_405_000_000, -20, today=day)
    assert jo.entry("mini-btpkt-a", today=datetime.date(2026, 12, 20)) is None
    assert jo.entry("mini-btpkt-g", today=day) is None


def test_13cm_packets_higher_gain_entry(monkeypatch):
    """Jeff 2026-12-12 19:22Z: packets at -10 or lower, only for these ids, never past the ceiling"""
    day = datetime.date(2026, 12, 12)
    assert jo.OK["mini-btpkthi-a"]["packets"] is True
    assert jo.allows("mini-btpkthi-a", 2_405_000_000, -10, today=day)
    assert not jo.allows("mini-btpkthi-a", 2_405_000_000, -5, today=day)
    assert jo.gain_cap("mini-btpkthi-a", -30.0, today=day) == -10.0
    assert jo.gain_cap("mini-btpkt-a", -30.0, today=day) == -30.0          # the -30 packet OK keeps -30
    assert jo.gain_cap("mini-bt2405-h", -30.0, today=day) == -30.0
    assert jo.gain_cap(None, -30.0, today=day) == -30.0
    assert jo.gain_cap("mini-btpkthi-a", -30.0, today=datetime.date(2026, 12, 20)) == -30.0
    monkeypatch.setitem(jo.OK, "t-loud", dict(jo.BT13PKT_HI, gain_max=0.0))
    assert jo.gain_cap("t-loud", -30.0, today=day) == jo.GAIN_CEILING      # no full_power: -10 still
    monkeypatch.setitem(jo.OK, "t-full", dict(jo.BT13PKT_HI, gain_max=0.0, full_power=True))
    assert jo.gain_cap("t-full", -30.0, today=day) == jo.FULL_POWER_CEILING

    class Day(datetime.date):
        @classmethod
        def today(cls):
            return day
    monkeypatch.setattr(jo.datetime, "date", Day)
    monkeypatch.setattr(pl, "JEFF_OK", "mini-btpkthi-a")
    assert pl.check_tx(2_405_000_000, 0, -10) == 2_405_000_000
    for hz, gain in [(2_405_000_000, -5), (2_420_000_000, -20)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, 0, gain)
    monkeypatch.setattr(pl, "JEFF_OK", "mini-btpkt-a")
    with pytest.raises(SystemExit):
        pl.check_tx(2_405_000_000, 0, -20)


def test_runner_gain_cap_follows_the_job_ok(work):  # noqa: F811
    """the runner lets mini-btpkthi-* send at -10 on 2405, no other job above -30"""
    def gain_problems(jid, g):
        st = {"do": "pluto", "args": ["adv", "--hz", "2405000000", "--seconds", "60", "--gain", g]}
        return [p for p in br.check_job(job(jid, st, freq_mhz="bench")) if "gain" in p]
    if br.jeff_ok_table(job("mini-btpkthi-a")).entry("mini-btpkthi-a") is None:
        pytest.skip("past the OK's day")
    assert gain_problems("mini-btpkthi-a", "-10") == []
    assert gain_problems("mini-btpkthi-a", "-5")
    assert gain_problems("mini-btpkt-a", "-20")
    assert gain_problems("mini-btpkt-a", "-30") == []


def test_2402_packets_entry():
    """Jeff 2026-12-12 21:14Z: packets on 2402.000 MHz at -30 or lower, these ids only"""
    day = datetime.date(2026, 12, 12)
    assert jo.OK["mini-btpkt37-a"]["packets"] is True
    assert jo.allows("mini-btpkt37-a", 2_402_000_000, -30, today=day)
    assert not jo.allows("mini-btpkt37-a", 2_402_000_000, -20, today=day)
    assert not jo.allows("mini-btpkt37-a", 2_405_000_000, -30, today=day)
    assert not jo.allows("mini-btpkt-a", 2_402_000_000, -30, today=day)
    assert jo.gain_cap("mini-btpkt37-a", -30.0, today=day) == -30.0


def test_2402_packets_hi_entry():
    """Jeff 2026-12-13 00:55Z: packets on 2402.000 MHz at -10 or lower, to 12-19, these ids only"""
    day = datetime.date(2026, 12, 13)
    e = jo.OK["mini-btpkt37hi-a"]
    assert e["packets"] is True and e["hz"] == 2_402_000_000
    assert jo.allows("mini-btpkt37hi-a", 2_402_000_000, -10, today=day)
    assert jo.gain_cap("mini-btpkt37hi-a", -30.0, today=day) == -10.0
    assert not jo.allows("mini-btpkt37hi-a", 2_405_000_000, -10, today=day)
    assert jo.gain_cap("mini-btpkt37-a", -30.0, today=day) == -30.0        # the -30 ids stay at -30
    assert jo.entry("mini-btpkt37hi-f", today=datetime.date(2026, 12, 19)) is not None
    assert jo.entry("mini-btpkt37hi-f", today=datetime.date(2026, 12, 20)) is None


def test_bt13_level_hunt_runs():
    """Jeff 2026-12-13 16:32Z: 20 more packet runs at -10 or lower, ten on 2402 and ten on 2405, to 12-19"""
    day = datetime.date(2026, 12, 13)
    for c in "abcdefghij":
        assert jo.allows(f"mini-btlvl-{c}", 2_402_000_000, -10, today=day)
        assert not jo.allows(f"mini-btlvl-{c}", 2_405_000_000, -10, today=day)
        assert jo.allows(f"mini-btlvl5-{c}", 2_405_000_000, -10, today=day)
        assert not jo.allows(f"mini-btlvl5-{c}", 2_402_000_000, -10, today=day)
        assert jo.OK[f"mini-btlvl-{c}"]["packets"] is True
    assert jo.gain_cap("mini-btlvl-a", -30.0, today=day) == -10.0
    assert not jo.allows("mini-btlvl-a", 2_402_000_000, -9, today=day)
    assert "mini-btlvl-k" not in jo.OK
    assert jo.entry("mini-btlvl5-j", today=datetime.date(2026, 12, 19)) is not None
    assert jo.entry("mini-btlvl5-j", today=datetime.date(2026, 12, 20)) is None


def test_bt13_cw_marker_2402():
    """Jeff 2026-12-13 17:49Z: a CW marker on 2402.000 MHz at -10 or lower, to 12-19, these ids only"""
    day = datetime.date(2026, 12, 13)
    for c in "abcdefghij":
        assert jo.allows(f"mini-btcw-{c}", 2_402_000_000, -10, today=day)
        assert not jo.allows(f"mini-btcw-{c}", 2_405_000_000, -10, today=day)
        assert not jo.OK[f"mini-btcw-{c}"].get("packets")
    assert not jo.allows("mini-btcw-a", 2_402_000_000, -9, today=day)
    assert "mini-btcw-k" not in jo.OK
    assert jo.entry("mini-btcw-j", today=datetime.date(2026, 12, 19)) is not None
    assert jo.entry("mini-btcw-j", today=datetime.date(2026, 12, 20)) is None


def test_standing_13cm_band():
    """Jeff 2026-12-13 17:51Z: any job id "mini-13cm-*" may use the Pluto in 2400-2450 MHz, packets
    included, to 2027-01-31; up to full power (0 dB) since Jeff 2026-12-14 08:48Z"""
    day = datetime.date(2026, 12, 13)
    for hz in (2_400_000_000, 2_402_000_000, 2_425_000_000, 2_450_000_000):
        assert jo.allows("mini-13cm-scope-a", hz, -10, today=day)
    assert not jo.allows("mini-13cm-scope-a", 2_399_999_000, -10, today=day)
    assert not jo.allows("mini-13cm-scope-a", 2_450_001_000, -10, today=day)
    assert jo.allows("mini-13cm-x", 2_450_300_000, span_hz=jo.SPAN_HZ, today=day)  # an LO or image near the edge
    assert jo.allows("mini-13cm-scope-a", 2_405_000_000, 0, today=day)          # full power
    assert not jo.allows("mini-13cm-scope-a", 2_405_000_000, 0.25, today=day)
    assert jo.gain_cap("mini-13cm-scope-a", -30.0, today=day) == 0.0
    assert jo.entry("mini-13cm-scope-a", today=day)["packets"] is True
    assert jo.entry("mini-13cm-", today=day) is None                # the prefix alone is no id
    assert jo.entry("mini-13c-a", today=day) is None
    assert not jo.allows("mini-13cm-a", 2_480_000_000, -10, today=day)          # BLE ch 39: outside
    assert jo.entry("mini-13cm-a", today=datetime.date(2027, 1, 31)) is not None
    assert jo.entry("mini-13cm-a", today=datetime.date(2027, 2, 1)) is None
    assert jo.entry("mini-13cm-a", rig="ic7100", today=day) is None
