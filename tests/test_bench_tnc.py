"""tools/bench_tnc.py: a BLE-KISS radio as the KISS modem on TCP that Ragtime wants, against
stand-ins for the radio (no Bluetooth, no bleak) and for Ragtime's side of the two ports."""
import asyncio
import json
import os
import re
import sys
import threading

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import bench_tnc as bt  # noqa: E402


def test_its_own_selftest_passes(capsys):
    assert bt.selftest() == 0
    assert capsys.readouterr().out.rstrip().endswith("PASS")


def test_the_radios_state_frame_is_the_modules(tmp_path):
    """the six bytes the Mini's Bluetooth serial module writes (mod/bt/bt_serial.c: KISS command
    6, 'M', keyed, free, last packet, overs, how the last over ended) are what the modem's side
    reads: the same order in both files"""
    src = open(os.path.join(ROOT, "radios", "uv5rmini", "mod", "bt", "bt_serial.c")).read()
    body = src[src.index("static void link_status(void)"):]
    body = body[:body.index("\n}\n")]
    order = [body.index(k) for k in ("'M'", "m[1] = (u8)(X.st > LT_CLEAR)", "m[2] = ", "m[3] = (u8)link_seq",
                                     "m[4] = (u8)n_link_tx", "m[5] = (u8)-last_r", "kiss_out(6, m, 6)")]
    assert order == sorted(order)
    assert "#define TXQ_N %du" % (bt.LIST + 1) in src
    link = open(os.path.join(ROOT, "radios", "uv5rmini", "mod", "link.h")).read()
    assert "#define LINK_MANY_PKTS %d\n" % bt.OVER_PKTS in link
    assert "#define ML_MAX %d\n" % bt.FRAME_MAX in open(os.path.join(ROOT, "c", "k6", "mod", "minilink.h")).read()

    said, heard, ptt = [], [], []

    class H:
        def heard(self, b):
            heard.append(b)

        def ptt(self, on):
            ptt.append(on)

    r = bt.BleRadio(None, said.append)
    r.host = H()
    de = bt.bb.Deframer()
    r._note(de, bt.frame(6, bytes([ord("M"), 0, 16, 9, 2, 0])))        # its answer when asked: idle, packet 9 was its last
    assert r.modern and not ptt and r.taken == 0
    r.given = 7                                                        # seven frames written to it
    r._note(de, bt.frame(6, bytes([ord("M"), 1, 16, 10, 2, 0])))       # keyed, the first taken
    assert ptt == [True] and r.taken == 1
    r._note(de, bt.frame(6, bytes([ord("M"), 0, 16, 14, 3, 0])))       # the over ended with five out: two still wait
    assert ptt == [True] and r.taken == 5 and r.stats["overs"] == 1
    r._note(de, bt.frame(0, b"\x01\x11hello")[:4])                     # a frame heard, cut across two notifications
    r._note(de, bt.frame(0, b"\x01\x11hello")[4:])
    r._note(de, bt.frame(6, bytes([ord("M"), 1, 16, 15, 3, 0])))
    r._note(de, bt.frame(6, bytes([ord("M"), 0, 16, 16, 4, 0])))       # the second over ended: all seven out
    assert ptt == [True, False] and r.taken == 7 and heard == [b"\x01\x11hello"]
    assert not any("hello" in s for s in said)


def test_serve_and_plain_as_a_job_runs_them(tmp_path, capsys):
    """the two commands as a bench job starts them: `serve` on a stand-in radio in one thread,
    `plain` against its ports; the result's file says what was sent and nothing of a frame's bytes"""
    ports = {}

    def serve():
        o = bt.options(["serve", "--kiss-port", "0", "--cmd-port", "0", "--seconds", "20", "--leave-after", "0.3"])
        mini = bt.StandInMini()
        ports["res"] = asyncio.run(bt.serve_run(
            o, lambda s: None, backend=mini,
            ready=lambda hosts, radios: ports.update(k=hosts[0].kiss_port, c=hosts[0].cmd_port, mini=mini)))

    t = threading.Thread(target=serve)
    t.start()
    while "k" not in ports:
        assert t.is_alive()
    out = tmp_path / "plain.json"
    assert bt.main(["plain", str(out), "--kiss-port", str(ports["k"]), "--cmd-port", str(ports["c"]),
                    "--send", "30,255", "--every", "0", "--seconds", "20"]) == 0
    t.join(10)
    assert not t.is_alive()
    res = json.loads(out.read_text())
    assert res["pass"] and [s["pieces"] for s in res["sent"]] == [1, 7] and [s["says"] for s in res["sent"]] == ["AG7EW 01", "AG7EW 02"]
    assert [r["line"] for r in res["reports"]] == ["PTT ON", "PTT OFF"]
    assert dict(map(tuple, res["opening"]))["BCAST"] == "WRONG"
    m = ports["res"]["modems"][0]
    assert m["to_radio"] == 8 and m["radio"]["written"] == 8 and m["radio"]["overs"] == 2 and m["left_waiting"] == 0
    assert ports["mini"].over_pkts == [5, 3] and ports["mini"].forgot >= 2
    # a stopping modem ends its link as a central does: notifications off, then a disconnect of its own
    assert ports["mini"].ends == ["notifications off", "disconnect"]
    assert "PASS: 2 frame(s) sent" in capsys.readouterr().out


def test_plain_fails_when_no_modem_is_there(tmp_path, capsys):
    out = tmp_path / "plain.json"
    assert bt.main(["plain", str(out), "--kiss-port", "1", "--cmd-port", "1", "--send", "30", "--seconds", "5",
                    "--connect-s", "0"]) == 1
    assert not json.loads(out.read_text())["pass"]
    assert "FAIL" in capsys.readouterr().out


def test_the_bench_job_is_one_the_runner_takes(tmp_path, monkeypatch):
    """`job`: the whole test as one bench runner job, as the runner's own checks see it"""
    wk = tmp_path / "work"
    monkeypatch.setenv("BLOWFANG_WORK", str(wk))
    monkeypatch.setenv("BLOWFANG_REPO", ROOT)
    import bench_runner as br
    out = wk / "runs" / "mini-tnc-test"
    out.mkdir(parents=True)
    (out / "batt.m5u").write_bytes(b"batt")
    (out / "blelink.m5u").write_bytes(b"ble" * 16000)
    assert bt.main(["job", str(out), "--id", "mini-tnc-test", "--batt", str(out / "batt.m5u"), "--ble",
                    str(out / "blelink.m5u")]) == 0
    j = json.loads((out / "JOB.json").read_text())
    assert br.check_job(j) == []
    dos = [s["do"] + ("/" + s["ask"] if "ask" in s else "") for s in j["steps"]]
    assert dos == ["mini.system/id", "mini.system/mod", "mod.run", "wait", "tnc.serve", "tnc.plain", "mini.system/mod",
                   "wait", "wait", "wait", "mini.system/mod", "mini.system/id"]
    assert j["freq_mhz"] == 440.85 and not any(s.get("continue_on_error") for s in j["steps"])
    k6, serve, plain, mod = j["steps"][2], j["steps"][4], j["steps"][5], j["steps"][6]
    assert k6["args"] == ["minilink", "ML_SECONDS=540", "ML_QUIET_S=90", "ML_ECHO_ON=0"]       # the K6 only listens
    assert serve["background"] and plain["background"] and "background" not in mod
    assert serve["args"][:5] == ["serve", "--kiss-port", "8120", "--cmd-port", "8320"]
    assert "--start-pattern" in serve["args"] and "--leave-after" in serve["args"]
    # the Mini's module outlives the session: a scan, the two overs of eight packets, and time over
    run_s, session = bt.job_times([30, 255])
    assert run_s == 94 and mod["seconds"] == run_s + 30 and bt.job_ble_args(run_s)[4:6] == ["-D", "BLE_SECONDS=94"]
    assert plain["args"][plain["args"].index("--seconds") + 1] == str(session)
    # the job passes only with the stand-in's own pass and every piece's bytes in the K6's log
    assert j["steps"][7] == {"do": "wait", "pattern": '"pass": true', "file": "plain.json", "seconds": 30}
    pat = re.compile(j["steps"][8]["pattern"])
    pieces = bt.job_pieces([30, 255])
    assert len(pieces) == 8 and max(map(len, pieces)) == 40
    log = "".join(f"K6 MOD say ml rx D q={i:02x} n={len(x):02x} r=-94 w=1\nK6 MOD say ml d {x[:20].hex()}\n"
                  f"K6 MOD say ml d {x[20:].hex()}\n" for i, x in enumerate(reversed(pieces)))
    assert pat.search(log)
    assert not pat.search(log.replace(pieces[3][:20].hex(), "00" * 20))        # one piece never heard: no pass
    j["freq_mhz"] = "bench"
    assert any("claims that channel" in p for p in br.check_job(j))


def test_the_two_way_job_with_the_pluto_is_one_the_runner_takes(tmp_path, monkeypatch, capsys):
    """`job --far pluto`: the Mini and the Pluto's modem, a stand-in on each, frames both ways"""
    wk = tmp_path / "work"
    monkeypatch.setenv("BLOWFANG_WORK", str(wk))
    monkeypatch.setenv("BLOWFANG_REPO", ROOT)
    import bench_runner as br
    out = wk / "runs" / "mini-tnc2-test"
    out.mkdir(parents=True)
    (out / "batt.m5u").write_bytes(b"batt")
    (out / "blelink.m5u").write_bytes(b"ble" * 16000)
    assert bt.main(["job", str(out), "--far", "pluto", "--id", "mini-tnc2-test", "--batt", str(out / "batt.m5u"), "--ble",
                    str(out / "blelink.m5u")]) == 0
    assert "the Pluto answers with [30, 255] bytes, the Mini's power step 104" in capsys.readouterr().out
    j = json.loads((out / "JOB.json").read_text())
    assert br.check_job(j) == []
    dos = [s["do"] + ("/" + s["ask"] if "ask" in s else "") for s in j["steps"]]
    assert dos == ["mini.system/id", "mini.system/mod", "pluto", "tnc.plain", "tnc.serve", "tnc.plain", "mini.system/mod",
                   "wait", "wait", "mini.system/mod", "mini.system/id"]
    assert j["freq_mhz"] == 440.85 and not any(s.get("continue_on_error") for s in j["steps"])
    pluto, far, serve, near, mod = j["steps"][2:7]
    assert all(s["background"] for s in (pluto, far, serve, near)) and "background" not in mod
    assert pluto["args"][:7] == ["tnc", "--kiss-port", "8130", "--cmd-port", "8330", "--gain", "-30"]
    assert serve["args"][:5] == ["serve", "--kiss-port", "8120", "--cmd-port", "8320"]
    val = lambda s, k: s["args"][s["args"].index(k) + 1]
    # the far end answers only once it has heard both of the Mini's frames, with frames numbered apart
    assert (val(far, "--kiss-port"), val(far, "--after-heard"), val(far, "--expect"), val(far, "--first")) == ("8130", "2", "2", "51")
    assert (val(near, "--kiss-port"), val(near, "--expect"), val(near, "--send")) == ("8120", "2", "30,255")
    assert "--after-heard" not in near["args"]
    run_s, session = bt.job_far_times([30, 255], [30, 255])
    assert run_s == 94 + 20 + 24 and mod["seconds"] == run_s + 30
    assert bt.job_ble_args(run_s, bt.JOB_FAR_PA)[4:8] == ["-D", f"BLE_SECONDS={run_s}", "-D", "BLE_LINK_PA=104"]
    assert "BLE_LINK_PA" not in " ".join(bt.job_ble_args(94))                   # the one-way job: amplifier off
    # the Pluto's modem outlives both programs' sessions
    assert float(val(pluto, "--minutes")) * 60 >= session + 60 and val(far, "--seconds") == val(near, "--seconds") == str(session)
    assert [s for s in j["steps"] if s["do"] == "wait"] == [
        {"do": "wait", "pattern": '"pass": true', "file": "plain-far.json", "seconds": 30},
        {"do": "wait", "pattern": '"pass": true', "file": "plain.json", "seconds": 30}]
    with __import__("pytest").raises(SystemExit):
        bt.options(["job", "--far", "pluto", "--pa", "200"])


def test_the_rate_trial_jobs_are_ones_the_runner_takes(tmp_path, monkeypatch, capsys):
    """`rate tx` and `rate rx`: the Mini's link module at another rate against the Pluto's modem"""
    wk = tmp_path / "work"
    monkeypatch.setenv("BLOWFANG_WORK", str(wk))
    monkeypatch.setenv("BLOWFANG_REPO", ROOT)
    import bench_runner as br
    out = wk / "runs" / "mini-rate-test"
    out.mkdir(parents=True)
    (out / "batt.m5u").write_bytes(b"batt")
    (out / "linkrx.m5u").write_bytes(b"link" * 1100)
    built = ["--batt", str(out / "batt.m5u"), "--mod", str(out / "linkrx.m5u")]
    assert bt.main(["rate", "tx", str(out), "--baud", "4800", "--id", "mini-rate-test-tx", *built]) == 0
    assert "the Mini's deviation sweep at 4800 baud" in capsys.readouterr().out
    j = json.loads((out / "JOB.json").read_text())
    assert br.check_job(j) == []
    assert [s["do"] + ("/" + s["ask"] if "ask" in s else "") for s in j["steps"]] == [
        "mini.system/id", "mini.system/mod", "pluto", "mini.system/mod", "mini.system/mod", "mini.system/id"]
    tnc = j["steps"][2]["args"]
    assert tnc[0] == "tnc" and tnc[tnc.index("--baud") + 1] == "4800" and j["steps"][2]["background"] is True
    assert float(tnc[tnc.index("--minutes") + 1]) * 60 >= bt.RATE_UPLOAD_S + bt.RATE_TX_S
    assert bt.main(["rate", "rx", str(out), "--baud", "4800", "--dev", "5000", "--id", "mini-rate-test-rx", *built]) == 0
    assert "+-5000 Hz; the Mini through its receiver's 10 settings, 22 s each" in capsys.readouterr().out
    j = json.loads((out / "JOB.json").read_text())
    assert br.check_job(j) == []
    assert [s["do"] for s in j["steps"]] == ["mini.system", "mini.system", "pluto", "mini.system", "mini.system",
                                             "mini.system"]
    tnc = j["steps"][2]["args"]
    assert tnc[tnc.index("--dev") + 1] == "5000"
    # enough overs of its own to keep the Pluto sending through the upload and all ten settings
    overs = int(tnc[tnc.index("--beacon") + 1])
    assert overs == bt.rate_rx_overs(4800) and 275 < overs * (0.45 + 2.22 + bt.RATE_ID_S) < 320
    assert overs * 5 <= 240 and bt.rate_rx_overs(1200) * 5 <= 240
    # the gears: the Pluto follows the rate and answers; the module changes it from over to over
    assert bt.main(["rate", "gears", str(out), "--id", "mini-rate-test-gears", *built]) == 0
    assert "each at the next of the link's four rates" in capsys.readouterr().out
    j = json.loads((out / "JOB.json").read_text())
    assert br.check_job(j) == []
    tnc = j["steps"][2]["args"]
    assert tnc[tnc.index("--baud") + 1] == "auto" and "--echo" in tnc and "--beacon" not in tnc
    assert float(tnc[tnc.index("--minutes") + 1]) * 60 >= bt.RATE_UPLOAD_S + bt.RATE_GEARS_S
    assert j["steps"][3]["seconds"] == bt.RATE_GEARS_S + 30
    g = bt.rate_mod_args("gears", 2400)
    assert g[:2] == ["--level", "4"] and all(f"LINK_{k}" in g for k in ("GEARS=1", "GEAR_PING=1", "PING=8", "LATE=300"))
    for bad in (["rate", "gears", str(out), "--baud", "4800"], ["rate", "gears", str(out), "--late", "300"],
                ["rate", "tx", str(out)]):
        with pytest.raises(SystemExit):
            bt.main(bad)
    # the builds: the link's own rate is CI's sweep build as it is; another rate says so; the rate register's word
    assert "LINK_BAUD" not in " ".join(bt.rate_mod_args("tx", 2400))
    assert "LINK_BAUD=4800" in bt.rate_mod_args("tx", 4800) and "LINK_DEV_SWEEP=1" in bt.rate_mod_args("tx", 4800)
    assert bt.rate_mod_args("rx", 6347, 0xFFFF)[2:6] == ["-D", "LINK_BAUD=6347", "-D", "LINK_REG72=0xFFFF"]
    assert "LINK_TRY_RX=1" in bt.rate_mod_args("rx", 4800) and "LINK_SECONDS=235" in bt.rate_mod_args("rx", 4800)
    assert "LINK_LATE" not in " ".join(bt.rate_mod_args("rx", 4800))
    assert "LINK_LATE=300" in bt.rate_mod_args("rx", 4800, late=300)
    with pytest.raises(SystemExit):                 # (the sweep has nothing to hold back)
        bt.main(["rate", "tx", str(out), "--baud", "4800", "--late", "300"])
    for bad in (["--baud", "9600"], ["--baud", "4800", "--dev", "9000"], ["--baud", "4800", "--batt", "x"]):
        with pytest.raises(SystemExit):
            bt.main(["rate", "rx", str(out), *bad])
