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
    monkeypatch.setattr(br, "jeff_ok_table", lambda job: jo)
    assert jo.channel(145_750_000)["gain_max"] == -30.0
    assert jo.channel(145_760_000) is None
    monkeypatch.setattr(pl, "JEFF_OK", None)
    assert pl.check_tx(145_750_000, 0, -50) == 145_750_000
    assert pl.check_tx(145_750_000, -5_000, -30) == 145_755_000
    for hz, off, gain in [(145_750_000, 0, -20), (145_765_000, 0, -50), (145_800_000, 0, -50)]:
        with pytest.raises(SystemExit):
            pl.check_tx(hz, off, gain)
    with pytest.raises(SystemExit):
        pl.check_tx(145_750_000, 0, -50, 400_000)                 # the LO and image outside the span
    wav = str(work / "t.wav")
    st = {"do": "pluto", "args": ["send", wav, "--gain", "-40", "--hz", "145750000"]}
    assert br.check_job(job("anyone", st, freq_mhz="bench")) == []
    assert [p for p in br.check_job(job("anyone", st, freq_mhz=440.850)) if "whole bench" in p]
    st220 = dict(st, args=["send", wav, "--gain", "-40", "--hz", "223440000"])
    assert br.check_job(job("anyone", st220, freq_mhz="bench")) == []
    assert jo.channel(223_440_000)["gain_max"] == -30.0
    assert pl.check_tx(223_440_000, 0, -40) == 223_440_000
    with pytest.raises(SystemExit):
        pl.check_tx(223_440_000, 0, -20)
    near = dict(st, args=["send", wav, "--gain", "-40", "--hz", "145760000"])
    assert [p for p in br.check_job(job("anyone", near, freq_mhz="bench")) if "Hz is outside" in p]
    assert "--jeff-ok" not in br.command(job("anyone", st, freq_mhz="bench"), st, br.run_dir("anyone"))[0]
