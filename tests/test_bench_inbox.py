"""tools/bench_inbox.py: the inbox rules, a job pushed by a thread, picked up, run and answered in
the branch, and the runner's self-update, against a local bare repository standing in for
GitHub (no network, no radios)."""
import importlib.util
import json
import os
import subprocess
import sys

import pytest

TOOLS = os.path.join(os.path.dirname(__file__), "..", "tools")
sys.path.insert(0, TOOLS)
br = sys.modules.get("bench_runner")             # one copy for both test files: the inbox binds to it
if br is None:
    spec = importlib.util.spec_from_file_location("bench_runner", os.path.join(TOOLS, "bench_runner.py"))
    br = importlib.util.module_from_spec(spec)
    sys.modules["bench_runner"] = br
    spec.loader.exec_module(br)
bi = br.bi
REPO = os.path.realpath(os.path.join(os.path.dirname(__file__), ".."))
KEY = b"0123456789abcdef"


def git(*a, cwd=None):
    return subprocess.run(["git"] + list(a), cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


@pytest.fixture(scope="module")
def origin_tpl(tmp_path_factory):
    """a bare 'GitHub' with this checkout's HEAD as main and an empty inbox branch"""
    d = tmp_path_factory.mktemp("origin")
    o = str(d / "origin.git")
    git("init", "--bare", "-q", o)
    m = str(d / "main")                       # main: this checkout's tools, modem and UV-380 modules
    git("init", "-q", m)
    arch = subprocess.run(["git", "-C", REPO, "archive", "HEAD", "tools", "modem", "firmware/uv380-openrtx/mod"],
                          check=True, capture_output=True).stdout
    subprocess.run(["tar", "-x", "-C", m], input=arch, check=True)
    git("add", "-A", cwd=m)
    git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "main", cwd=m)
    git("push", "-q", o, "HEAD:refs/heads/main", cwd=m)
    seed = str(d / "seed")
    git("init", "-q", seed)
    git("checkout", "-q", "--orphan", bi.BRANCH, cwd=seed)
    open(os.path.join(seed, "README.md"), "w").write("inbox\n")
    git("add", "README.md", cwd=seed)
    git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-qm", "inbox", cwd=seed)
    git("push", "-q", o, f"HEAD:refs/heads/{bi.BRANCH}", cwd=seed)
    return o


@pytest.fixture
def env(tmp_path, monkeypatch, origin_tpl):
    o = str(tmp_path / "origin.git")
    git("clone", "-q", "--bare", "--mirror", origin_tpl, o)
    w = tmp_path / "work"
    (w / "state").mkdir(parents=True)
    monkeypatch.setenv("BLOWFANG_WORK", str(w))
    monkeypatch.setenv("BLOWFANG_REPO", REPO)
    (w / "k").write_text(KEY.hex() + "\n")
    monkeypatch.setenv("BLOWFANG_KEY", str(w / "k"))
    monkeypatch.setenv("K6_CABLE", "/dev/k6cable")
    monkeypatch.setenv("BENCH_INBOX_URL", o)
    monkeypatch.setenv("HOME", str(tmp_path / "home"))          # install --unit stays in here
    for k, v in (("GIT_AUTHOR_NAME", "t"), ("GIT_AUTHOR_EMAIL", "t@t"), ("GIT_COMMITTER_NAME", "t"),
                 ("GIT_COMMITTER_EMAIL", "t@t")):
        monkeypatch.setenv(k, v)
    client = str(tmp_path / "client")
    git("clone", "-q", o, client)
    br.STOPPING.clear()
    return {"origin": o, "work": w, "client": client, "tmp": tmp_path}


def submit(env, monkeypatch, job, files=()):
    d = env["tmp"] / ("j-" + job["id"])
    d.mkdir()
    for n, data in files:
        (d / n).write_bytes(data)
    (d / "job.json").write_text(json.dumps(job))
    monkeypatch.chdir(env["client"])
    return bi.main(["submit", str(d / "job.json")])


def result(env, jid):
    git("fetch", "-q", "origin", f"+refs/heads/{bi.BRANCH}:refs/remotes/origin/{bi.BRANCH}", cwd=env["client"])
    r = subprocess.run(["git", "show", f"origin/{bi.BRANCH}:results/{jid}/result.json"], cwd=env["client"],
                       capture_output=True, text=True)
    return json.loads(r.stdout) if r.returncode == 0 else None


def J(jid, *steps, **kw):
    return dict(dict(id=jid, who="t1", freq_mhz=440.850, minutes=10), steps=list(steps), **kw)


# ---- the rules ----

def test_remote_rules():
    ok = J("a", {"do": "pluto", "args": ["send", "job:x.wav", "--gain", "-60"]})
    assert bi.remote_rules(ok, "a") == []
    assert "folder's name" in " ".join(bi.remote_rules(ok, "b"))
    for step, why in (({"do": "k6.flash", "image": "job:k.bin"}, "local submit"),
                      ({"do": "uv380.flash", "image": "job:u.bin"}, "local submit"),
                      ({"do": "k6.upload", "module": "job:m.c"}, "built module"),
                      ({"do": "k6.upload", "module": "job:m.bin"}, "sha256"),
                      ({"do": "pluto", "args": ["send", "/home/baitisj/blowfang-work/x.wav"]}, "hamlet paths"),
                      ({"do": "pluto", "args": ["send", "--out=~/x"]}, "hamlet paths"),
                      ({"do": "pluto", "args": ["send", "job:../x.wav"]}, "plain relative"),
                      ({"do": "script", "args": []}, "'do' must be")):
        assert why in " ".join(bi.remote_rules(J("a", step), "a")), step
    for k, v in (("checkout", "/x"), ("sources", "/x"), ("inbox", {}), ("take_serial", True)):
        assert "runner sets it" in " ".join(bi.remote_rules(dict(ok, **{k: v}), "a"))
    assert "only for the module steps" in " ".join(bi.remote_rules(dict(ok, sources_commit="abcdef1"), "a"))
    res = J("a", {"do": "k6.resident", "set": "on", "start": False, "args": ["pigrx", "PIG_STAY=1"],
                  "name": "PigAlarm receiver"}, freq_mhz="bench", sources_commit="abcdef1")
    assert "only for the module steps" not in " ".join(bi.remote_rules(res, "a"))
    assert "7-40" in " ".join(bi.remote_rules(dict(ok, tools_commit="main"), "a"))
    dec = J("a", {"do": "decode", "args": ["watermark", "run:tap.wav", "job:layout.json", "run:wm.json"]})
    assert "needs it" in " ".join(bi.remote_rules(dec, "a"))
    assert bi.remote_rules(dict(dec, sotto_commit="abcdef1"), "a") == []
    assert "only for a decode" in " ".join(bi.remote_rules(dict(ok, sotto_commit="abcdef1"), "a"))
    assert "7-40" in " ".join(bi.remote_rules(dict(dec, sotto_commit="main"), "a"))
    assert "runner sets it" in " ".join(bi.remote_rules(dict(dec, sotto="/x", sotto_commit="abcdef1"), "a"))
    tap = J("a", {"do": "decode", "args": ["uv380.tap", "run:uv380.log", "run:tap.wav"]})
    assert bi.remote_rules(tap, "a") == []


def test_scan_sources(tmp_path):
    (tmp_path / "mod").mkdir()
    (tmp_path / "common").mkdir()
    (tmp_path / "common" / "x.h").write_text("int x;\n")
    (tmp_path / "mod" / "a.h").write_text("#include \"../common/x.h\"\n")
    (tmp_path / "mod" / "ok.c").write_text("#include \"ortx_mod.h\"\n#include <stdint.h>\n#include \"a.h\"\n")
    assert bi.scan_sources(str(tmp_path), "mod/ok.c") == []
    for body, why in (("#embed \"/home/baitisj/.ssh/id\"\n", "embed"),
                      ("asm(\".incbin \\\"/etc/passwd\\\"\");\n", "incbin"),
                      ("#include \"/home/baitisj/.config/sotto/k6-mod.key\"\n", "absolute"),
                      ("#include \"../../../../../home/x\"\n", "climbs"),
                      ("#define F \"x.h\"\n#include F\n", "computed")):
        (tmp_path / "mod" / "bad.c").write_text(body)
        assert why in " ".join(bi.scan_sources(str(tmp_path), "mod/bad.c")), body
    outside = tmp_path.parent / "secret.h"
    outside.write_text("k\n")
    (tmp_path / "mod" / "bad.c").write_text(f"#include \"../../{outside.name}\"\n")
    assert "outside the sources tree" in " ".join(bi.scan_sources(str(tmp_path), "mod/bad.c"))


def test_materialize_rewrites_names():
    j = J("a", {"do": "pluto", "args": ["rx", "run:m.cf32", "--out=run:o.json"]},
          {"do": "k6.upload", "module": "job:m.bin", "sha256": "0" * 64, "args": ["--via", "pluto"]},
          tools_commit="abcdef1")
    m = bi.materialize(j, "/w/runs/inbox/a", "/w/runs/queue/a", "/w/worktrees/inbox-x", None, {"commit": "c"})
    assert m["steps"][0]["args"] == ["rx", "/w/runs/queue/a/m.cf32", "--out=/w/runs/queue/a/o.json"]
    assert m["steps"][1]["module"] == "/w/runs/inbox/a/m.bin" and m["checkout"] == "/w/worktrees/inbox-x"
    assert "tools_commit" not in m and m["inbox"] == {"commit": "c"} and "sources" not in m


def test_app_data_travels_with_its_module():
    # mini.system store: the app's data is a job: file like its module (job mini-apps-4bd2263-a
    # was refused "no job:sotto.ovl" when only the module went up)
    j = J("a", {"do": "mini.system", "ask": "store", "slot": 3, "name": "SOTTO", "module": "job:s.m5u",
                "sha256": "0" * 64, "data": "job:s.ovl", "data_sha256": "1" * 64})
    assert ("job:", "s.ovl") in bi.job_refs(j)
    m = bi.materialize(j, "/w/runs/inbox/a", "/w/runs/queue/a", "/w/worktrees/inbox-x", None, {"commit": "c"})
    assert m["steps"][0]["data"] == "/w/runs/inbox/a/s.ovl"


# ---- a job's round trip ----

def test_job_round_trip(env, monkeypatch):
    assert submit(env, monkeypatch, J("p1", {"do": "pluto", "args": ["send", "job:x.wav", "--gain", "-60"]}),
                  [("x.wav", b"RIFF....")]) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    q = br.waiting()
    assert [j["id"] for j in q] == ["p1"], br.get_json(os.path.join(br.qdir("refused"), "p1.json"))
    jj = q[0]
    stage = os.path.join(br.work(), "runs", "inbox", "p1", "x.wav")
    assert jj["steps"][0]["args"][1] == stage and open(stage, "rb").read() == b"RIFF...."
    assert os.path.basename(jj["checkout"]).startswith("inbox-") and jj["inbox"]["path"] == "jobs/p1"
    assert git("rev-parse", "HEAD", cwd=jj["checkout"]) == git("rev-parse", "main", cwd=env["client"].replace("client", "origin.git"))
    assert result(env, "p1")["status"] == "queued"

    def command(job, step, rd):
        open(os.path.join(rd, "cap.txt"), "w").write("captured\n")
        open(os.path.join(rd, "take.flac"), "wb").write(b"fLaC" + bytes(600 << 10))   # over text's 512 KB
        open(os.path.join(rd, "take.wav"), "wb").write(b"RIFF")
        return [sys.executable, "-c", "print('sent ident')"], rd, False
    monkeypatch.setattr(br, "command", command)
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    started = []
    orig = ib.started
    ib.started = lambda job: started.append(job["id"]) or orig(job)
    assert br.serve_once(claim=lambda *a, **k: None, release=lambda *a: None, on_start=ib.started)
    ib.finished()
    assert started == ["p1"]
    ib.tick(idle=False)
    res = result(env, "p1")
    assert ib.error is None
    assert res["status"] == "done" and res["inbox"]["path"] == "jobs/p1"
    show, txt = bi.show_text(env["client"], bi.fetch_branch(env["client"]), "p1")
    assert "sent ident" in txt and "back" in txt and "cap.txt" in txt
    out = env["tmp"] / "got"
    monkeypatch.chdir(env["client"])
    assert bi.main(["get", "p1", str(out)]) == 0
    assert (out / "files" / "cap.txt").read_text() == "captured\n"
    # the flac decoder's FLAC comes back too (2026-12-25: listed as returned but never pushed)
    assert (out / "files" / "take.flac").read_bytes()[:4] == b"fLaC"
    assert not (out / "files" / "take.wav").exists()
    status = json.loads(git("show", f"origin/{bi.BRANCH}:status.json", cwd=env["client"]))
    assert status["running"] is None and status["inbox"] is True
    # nothing new: no new commit
    tip = git("rev-parse", f"refs/heads/{bi.BRANCH}", cwd=env["origin"])
    ib.tick(idle=False)
    assert git("rev-parse", f"refs/heads/{bi.BRANCH}", cwd=env["origin"]) == tip


def test_refusals_come_back(env, monkeypatch):
    bad = J("f1", {"do": "k6.update", "image": "job:k.bin", "sha256": "0" * 64, "commit": "8a78fb5"})
    assert submit(env, monkeypatch, bad, [("k.bin", KEY)]) == 2            # the client lints it first
    d = env["tmp"] / "raw"                                                  # pushed by hand anyway
    git("fetch", "-q", "origin", bi.BRANCH, cwd=env["client"])
    git("worktree", "add", "-q", "--detach", str(d), "FETCH_HEAD", cwd=env["client"])
    (d / "jobs" / "f1").mkdir(parents=True)
    (d / "jobs" / "f1" / "job.json").write_text(json.dumps(bad))
    (d / "jobs" / "gain").mkdir()
    (d / "jobs" / "gain" / "job.json").write_text(json.dumps(J("gain", {"do": "pluto", "args": ["send", "job:x.wav", "--gain", "-10"]})))
    (d / "jobs" / "gain" / "x.wav").write_bytes(b"RIFF")
    git("add", "-A", cwd=str(d))
    git("commit", "-qm", "x", cwd=str(d))
    git("push", "-q", "origin", f"HEAD:refs/heads/{bi.BRANCH}", cwd=str(d))
    bi.Inbox().tick(idle=False)
    r = result(env, "f1")
    assert r["status"] == "refused" and "local submit" in r["reason"]
    r = result(env, "gain")                                                 # the runner's own check
    assert r["status"] == "refused" and "above -30" in r["reason"]
    assert br.waiting() == []


def test_repeats_bring_their_own_outputs_back_and_cancel(env, monkeypatch):
    import time
    until = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 3 * 3600))
    j = J("rc", {"do": "pluto", "args": ["rx", "run:cap.cf32", "--hz", "441900000"]},
          repeat={"every_min": 10, "until": until})
    assert submit(env, monkeypatch, j) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)

    def command(job, step, rd):
        out = step["args"][1]
        return [sys.executable, "-c", f"open({out!r}, 'w').write({job['id']!r}); "
                f"open({os.path.join(rd, 'cap.json')!r}, 'w').write({job['id']!r})"], rd, False
    monkeypatch.setattr(br, "command", command)
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    run = lambda: br.serve_once(claim=lambda *a, **k: None, release=lambda *a: None,
                                now=lambda: time.time() + 3600)    # past the repeat's not_before
    for n in ("rc", "rc-r1"):
        assert run()
        ib.tick(idle=False)
        assert result(env, n)["status"] == "done"
        out = env["tmp"] / ("got-" + n)
        monkeypatch.chdir(env["client"])
        assert bi.main(["get", n, str(out)]) == 0
        assert (out / "files" / "cap.json").read_text() == n            # each run's own text came back
        assert not (out / "files" / "cap.cf32").exists()                  # the capture stays on hamlet
        listed = {f["name"]: f for f in json.loads((out / "files.json").read_text())}
        assert listed["cap.cf32"]["returned"] is False and "not text" in listed["cap.cf32"]["kept"]
        assert listed["cap.cf32"]["hamlet"].endswith(os.path.join(n, "cap.cf32"))
    # cancel a repeat by its own id: it has only results/rc-r2 in the branch
    assert result(env, "rc-r2")["status"] == "queued"
    assert bi.main(["cancel", "rc-r2"]) == 0
    ib.next_poll = 0
    ib.tick(idle=False)
    assert os.path.exists(br.cancel_path("rc-r2"))
    assert br.waiting()[0]["id"] == "rc-r2"                           # still the queued repeat, not refused
    assert not run() and result(env, "rc-r2") and not os.path.exists(os.path.join(br.qdir("refused"), "rc-r2.json"))
    ib.tick(idle=False)
    assert result(env, "rc-r2")["status"] == "cancelled"


def test_only_small_text_comes_back():
    assert bi.return_why("a/levels.json", 100, bi.RETURN_JOB_MAX) is None
    assert bi.return_why("k6.LOG", 100, bi.RETURN_JOB_MAX) is None
    for name in ("y.wav", "p.cf32", "r.riq", "fw.itb", "region.bin", "noext"):
        assert "not text" in bi.return_why(name, 100, bi.RETURN_JOB_MAX)
    assert "KB" in bi.return_why("big.log", bi.RETURN_FILE_MAX + 1, bi.RETURN_JOB_MAX)
    assert "job's" in bi.return_why("x.log", 100, 99)


def test_flac_comes_back_on_its_own_budget():
    # the flac decoder's output: heard off hamlet (Jeff 2026-12-25), its own budget, not text's
    assert bi.return_why("take.flac", 9 << 20, 0) is None
    assert "MB" in bi.return_why("take.flac", bi.RETURN_AUDIO_FILE_MAX + 1, bi.RETURN_JOB_MAX)
    assert "FLAC" in bi.return_why("take.flac", 100, bi.RETURN_JOB_MAX, 99)
    assert bi.is_audio_return("A.FLAC") and not bi.is_audio_return("a.wav")


def test_a_decode_may_read_an_earlier_jobs_run_folder():
    j = J("b", {"do": "decode", "args": ["flac", "done:a/take.wav", "run:take.flac"]})
    assert not [x for x in bi.remote_rules(j, "b") if "done:" in x]
    m = bi.materialize(j, "/w/runs/inbox/b", "/w/runs/queue/b", "/w/worktrees/inbox-x", None, {"commit": "c"})
    assert m["steps"][0]["args"] == ["flac", "/w/runs/queue/a/take.wav", "/w/runs/queue/b/take.flac"]
    for bad in (
        J("c", {"do": "pluto", "args": ["send", "done:a/x.wav", "--gain", "-60"]}),
        J("c", {"do": "decode", "args": ["flac", "run:x.wav", "done:a/x.flac"]}),
        J("c", {"do": "decode", "args": ["flac", "done:take.wav", "run:x.flac"]}),
        J("c", {"do": "decode", "args": ["flac", "done:../a/take.wav", "run:x.flac"]}),
    ):
        assert [x for x in bi.remote_rules(bad, "c") if "done:" in x], bad


def test_cancel_by_first_id_stops_the_series(env, monkeypatch):
    import time
    until = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() + 3 * 3600))
    assert submit(env, monkeypatch, J("sr", {"do": "wait", "seconds": 0}, repeat={"every_min": 10, "until": until})) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    assert br.serve_once(claim=lambda *a, **k: None, release=lambda *a: None)
    ib.tick(idle=False)
    assert [j["id"] for j in br.waiting()] == ["sr-r1"]
    monkeypatch.chdir(env["client"])
    assert bi.main(["cancel", "sr"]) == 0
    ib.next_poll = 0
    ib.tick(idle=False)
    assert os.path.exists(br.cancel_path("sr-r1"))
    assert bi.cancel_folders("sr-r1", br.waiting()[0]) == {"sr-r1", "sr"}


def test_taken_id_and_cancel(env, monkeypatch):
    br.submit(dict(J("local1", {"do": "wait", "seconds": 0}), checkout=REPO))
    assert submit(env, monkeypatch, J("local1", {"do": "wait", "seconds": 0})) == 0
    assert submit(env, monkeypatch, J("w2", {"do": "wait", "seconds": 0})) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    assert result(env, "local1")["status"] == "refused" and "taken on hamlet" in result(env, "local1")["reason"]
    assert br.get_json(os.path.join(br.qdir("incoming"), "local1.json")).get("inbox") is None   # untouched
    assert result(env, "w2")["status"] == "queued"
    monkeypatch.chdir(env["client"])
    assert bi.main(["cancel", "w2"]) == 0
    ib.next_poll = 0
    ib.tick(idle=False)
    assert os.path.exists(br.cancel_path("w2"))
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    while br.serve_once(claim=lambda *a, **k: None, release=lambda *a: None):
        pass
    ib.tick(idle=False)
    assert result(env, "w2")["status"] == "cancelled"


def test_sources_commit_must_be_pushed_and_clean(env, monkeypatch):
    j = J("m1", {"do": "uv380.m17", "args": ["bert"]}, freq_mhz=441.850, sources_commit="1234567")
    assert submit(env, monkeypatch, j) == 0
    main = git("rev-parse", "main", cwd=env["origin"])
    j2 = J("m2", {"do": "uv380.m17", "args": ["bert"]}, freq_mhz=441.850, sources_commit=main[:12])
    assert submit(env, monkeypatch, j2) == 0
    bi.Inbox().tick(idle=False)
    assert "not on any pushed branch" in result(env, "m1")["reason"]
    assert result(env, "m2")["status"] == "queued", result(env, "m2")
    q = br.waiting()[0]
    assert os.path.basename(q["sources"]) == f"src-{main[:12]}" and br.job_sources(q) == os.path.realpath(q["sources"])


def test_pluto_ble_job_from_the_inbox(env, monkeypatch):
    """the Pluto's Bluetooth reader as an inbox job: its JSON lands in the run folder and comes back"""
    j = J("pb1", {"do": "pluto.ble", "args": ["rx", "run:mini.json", "--addr", "C2:46:4D:49:4E:01", "--channel", "37",
                                              "--seconds", "5", "--by-data"]}, freq_mhz="bench")
    assert bi.lint(j) == []
    keep = J("pb2", {"do": "pluto.ble", "args": ["rx", "run:mini.json", "--addr", "C2:46:4D:49:4E:01", "--keep",
                                                 "run:raw.cs16"]}, freq_mhz="bench")
    assert submit(env, monkeypatch, j) == 0 and submit(env, monkeypatch, keep) == 0
    bi.Inbox().tick(idle=False)
    q = br.waiting()
    assert [x["id"] for x in q] == ["pb1"] and q[0]["steps"][0]["args"][1] == os.path.join(br.run_dir("pb1"), "mini.json")
    assert "--keep" in result(env, "pb2")["reason"]
    assert bi.return_why("mini.json", 4000, bi.RETURN_JOB_MAX) is None


def test_branch_tool_paths():
    """what a branch_tools_commit may bring: the per-radio tools, never the runner, the bench, the
    Pluto's or the IC-7100's tools, the senders or the flashers"""
    for ok in ("radios/uv5rmini/tools/mini_system.py", "radios/uv5rmini/tools/mini_mod.py",
               "radios/rt950/tools/rt950_backup.py", "modem/uv21mod.py", "modem/k6mod.py", "modem/picmod.py",
               "tools/uv380_i2sprobe.py"):
        assert bi.branch_tool(ok), ok
    for no in ["tools/" + f for f in bi.RUNNER_FILES] + [
            "tools/bench_decode.py", "tools/bench_kplug.py", "tools/pluto_bench.py", "tools/pluto_ble.py",
            "tools/pluto_fw.py", "tools/k6_upload.py", "tools/k6_install.py", "tools/k6_update.py",
            "tools/uv380_dfu.py", "tools/uv21_kdh.py", "modem/civ.py", "modem/k6_harness.py", "modem/pager.py",
            "modem/sdr.py", "radios/uv5rmini/fw/tools/mini_fw_update.py", "radios/uv5rmini/tools/stage_trial.py",
            "radios/uv5rmini/tools/mini_image.py", "radios/uv5rmini/tools/sub/x.py", "radios/uv5rmini/tools/x.sh",
            "radios/../tools/x.py", "/radios/a/tools/x.py", "radios/uv5rmini/mod/ble.c", ".github/workflows/ci.yml"]:
        assert not bi.branch_tool(no), no
    assert "a commit" in " ".join(bi.remote_rules(J("a", {"do": "wait", "seconds": 1}, branch_tools_commit="main"), "a"))


def push_branch(env, ref, files, base="main", links=()):
    """a commit on top of base with these files (path -> text, None: removed), pushed as ref"""
    w = str(env["tmp"] / ("w-" + ref.replace("/", "-")))
    git("clone", "-q", env["origin"], w)
    git("checkout", "-q", "-B", "work", "origin/" + base, cwd=w)
    for path, text in files.items():
        full = os.path.join(w, path)
        if text is None:
            os.unlink(full)
            continue
        os.makedirs(os.path.dirname(full), exist_ok=True)
        open(full, "w").write(text)
    for path, target in links:
        os.makedirs(os.path.dirname(os.path.join(w, path)), exist_ok=True)
        os.symlink(target, os.path.join(w, path))
    git("add", "-A", cwd=w)
    git("commit", "-qm", "work on " + ref, cwd=w)
    git("push", "-q", "origin", f"HEAD:refs/heads/{ref}", cwd=w)
    return git("rev-parse", "HEAD", cwd=w)


def test_branch_tools_commit_lays_the_per_radio_tools_over_main(env, monkeypatch):
    """Jeff, 2026-12-07: an inbox job may name one commit on a claude/ branch, and the per-radio
    tools that branch changed run from it; the rest of the checkout stays main's"""
    main = git("rev-parse", "main", cwd=env["origin"])
    c = push_branch(env, "claude/try", {
        "modem/uv21mod.py": "# the branch's builder\n",
        "radios/uv5rmini/tools/mini_system.py": "# the branch's Mini tool\n",
        "tools/pluto_bench.py": "# a branch's Pluto tool: never run\n",
        "tools/bench_runner.py": "# a branch's runner: never run\n",
        "tools/k6_upload.py": "# a branch's sender: never run\n",
        "modem/picmod.py": None,
        "docs/notes.md": "notes\n"})
    wait = {"do": "wait", "seconds": 1}
    assert submit(env, monkeypatch, J("bt1", wait, branch_tools_commit=c[:12])) == 0
    assert submit(env, monkeypatch, J("bt2", wait, branch_tools_commit=c)) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    q = {j["id"]: j for j in br.waiting()}
    assert set(q) == {"bt1", "bt2"}, [result(env, i) for i in ("bt1", "bt2")]
    co = q["bt1"]["checkout"]
    assert os.path.basename(co).startswith("tools-") and q["bt2"]["checkout"] == co      # made once, reused
    assert "branch_tools_commit" not in q["bt1"]
    rd = lambda rel, at=None: open(os.path.join(co, rel)).read() if at is None else git("show", f"{at}:{rel}", cwd=env["origin"]) + "\n"
    assert rd("modem/uv21mod.py") == "# the branch's builder\n"
    assert rd("radios/uv5rmini/tools/mini_system.py") == "# the branch's Mini tool\n"
    for kept in ("tools/pluto_bench.py", "tools/bench_runner.py", "tools/k6_upload.py", "modem/picmod.py"):
        assert rd(kept) == rd(kept, main), kept
    assert not os.path.exists(os.path.join(co, "docs", "notes.md"))
    assert br.checkout_clean(co)[0] and br.check_job(q["bt1"]) == []
    bt = q["bt1"]["inbox"]["branch_tools"]
    assert bt["commit"] == c and bt["branches"] == ["claude/try"] and bt["main"] == main == bt["merge_base"]
    assert bt["checkout_commit"] == git("rev-parse", "HEAD", cwd=co)
    assert [f["path"] for f in bt["files"]] == ["modem/uv21mod.py", "radios/uv5rmini/tools/mini_system.py"]
    assert bt["files"][0]["blob"] == git("rev-parse", c + ":modem/uv21mod.py", cwd=env["origin"])
    assert bt["files"][0]["main_blob"] == git("rev-parse", main + ":modem/uv21mod.py", cwd=env["origin"])
    assert bt["files"][1]["main_blob"] is None
    assert bt["left_as_main"] == ["modem/picmod.py (deleted on the branch)", "tools/bench_runner.py",
                                  "tools/k6_upload.py", "tools/pluto_bench.py"]
    assert result(env, "bt1")["inbox"]["branch_tools"]["files"] == bt["files"]      # public, in the branch
    # the worktree is kept while a job waits for it, like the others
    ib.prune_worktrees()
    assert os.path.isdir(co)


def test_branch_tools_commit_refusals(env, monkeypatch):
    main = git("rev-parse", "main", cwd=env["origin"])
    tool = {"modem/uv21mod.py": "# changed\n"}
    other = push_branch(env, "feature/x", tool)                              # not a claude/ branch
    only_main = push_branch(env, "claude/pluto", {"tools/pluto_bench.py": "# changed\n", "tools/bench_inbox.py": "# x\n"})
    link = push_branch(env, "claude/link", {}, links=[("radios/uv5rmini/tools/mini_system.py", "/etc/hostname")])
    orphan = git("rev-parse", bi.BRANCH, cwd=env["origin"])
    big = push_branch(env, "claude/big", {"modem/uv21mod.py": "#" * (bi.BRANCH_TOOL_MAX + 1)})
    wait = {"do": "wait", "seconds": 1}
    cases = (("r1", "1234567", "not a commit on a pushed claude/ branch"),
             ("r2", other, "not a commit on a pushed claude/ branch"),
             ("r3", main, "already on main"),
             ("r4", only_main, "changes none of the tools a job may bring"),
             ("r5", link, "plain files only"),
             ("r6", orphan, "not a commit on a pushed claude/ branch"),
             ("r7", big, "over 1024 KB"))
    for jid, commit, _ in cases:
        assert submit(env, monkeypatch, J(jid, wait, branch_tools_commit=commit)) == 0
    bi.Inbox().tick(idle=False)
    assert br.waiting() == []
    for jid, _, why in cases:
        r = result(env, jid)
        assert r["status"] == "refused" and why in r["reason"], (jid, r)
    assert "tools/pluto_bench.py" in result(env, "r4")["reason"]            # what stayed main's is named
    # a flash stays a local submit, whatever the job brings
    j = J("r8", {"do": "rt950.flash", "image": "job:x.bin", "sha256": "0" * 64}, branch_tools_commit=main[:12])
    assert any("flashes are a local submit" in p for p in bi.remote_rules(j, "r8"))
    j = J("r9", {"do": "kdh.flash", "image": "job:x.bin", "sha256": "0" * 64}, branch_tools_commit=main[:12])
    assert any("the CI artifact's zip" in p for p in bi.remote_rules(j, "r9"))   # only a CI build


def test_branch_tools_commit_behind_main_keeps_mains_newer_tools(env, monkeypatch):
    """a branch cut from an older main brings only what it changed itself: a tool main changed
    since stays main's"""
    c = push_branch(env, "claude/old", {"modem/uv21mod.py": "# the branch's builder\n"})
    newer = push_branch(env, "main", {"modem/uv380mod.py": "# main's newer builder\n"})
    assert submit(env, monkeypatch, J("bo1", {"do": "wait", "seconds": 1}, branch_tools_commit=c)) == 0
    bi.Inbox().tick(idle=False)
    q = br.waiting()
    assert [j["id"] for j in q] == ["bo1"], result(env, "bo1")
    co = q[0]["checkout"]
    assert open(os.path.join(co, "modem/uv380mod.py")).read() == "# main's newer builder\n"
    assert open(os.path.join(co, "modem/uv21mod.py")).read() == "# the branch's builder\n"
    bt = q[0]["inbox"]["branch_tools"]
    assert bt["main"] == newer and bt["merge_base"] != newer and [f["path"] for f in bt["files"]] == ["modem/uv21mod.py"]


def test_sotto_commit_must_be_on_sottos_main(env, monkeypatch):
    s = env["tmp"] / "sotto-src"
    git("init", "-q", "-b", "main", str(s))
    git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "s", cwd=str(s))
    on_main = git("rev-parse", "HEAD", cwd=str(s))
    git("checkout", "-q", "-b", "side", cwd=str(s))
    git("-c", "user.name=t", "-c", "user.email=t@t", "commit", "-q", "--allow-empty", "-m", "x", cwd=str(s))
    side = git("rev-parse", "HEAD", cwd=str(s))
    so = str(env["tmp"] / "sotto.git")
    git("clone", "-q", "--bare", "--mirror", str(s), so)
    monkeypatch.setenv("BENCH_SOTTO_URL", so)
    dec = {"do": "decode", "args": ["watermark", "run:tap.wav", "job:layout.json", "run:wm.json"]}
    assert submit(env, monkeypatch, J("w1", dec, sotto_commit=side[:12]), [("layout.json", b"{}")]) == 0
    assert submit(env, monkeypatch, J("w2", dec, sotto_commit=on_main[:12]), [("layout.json", b"{}")]) == 0
    bi.Inbox().tick(idle=False)
    assert "not a commit on sotto's main" in result(env, "w1")["reason"]
    assert result(env, "w2")["status"] == "queued", result(env, "w2")
    q = br.waiting()[0]
    assert os.path.basename(q["sotto"]) == f"sotto-{on_main[:12]}" and "sotto_commit" not in q
    assert q["steps"][0]["args"][2] == os.path.join(br.work(), "runs", "inbox", "w2", "layout.json")


# ---- self-update ----

def runner_files_installed(env, text=b"old\n"):
    b = os.path.join(br.work(), "bin")
    os.makedirs(b, exist_ok=True)
    for f in bi.RUNNER_FILES:
        open(os.path.join(b, f), "wb").write(text)


def test_self_update_gated_by_selftest(env, monkeypatch):
    runner_files_installed(env)
    ib = bi.Inbox()
    ib.fetch()
    calls = []

    def run(argv, **kw):
        calls.append(argv)
        if "selftest" in argv:
            return subprocess.CompletedProcess(argv, 1, stdout="ok    x\nFAIL  runs: something\nFAIL (1)\n", stderr="")
        return subprocess.CompletedProcess(argv, 0, stdout="", stderr="")
    assert ib.maybe_update(run=run) is None
    assert any("selftest" in c for c in calls) and not any("install" in c for c in calls)
    assert "not installed" in ib.update_note and open(os.path.join(br.work(), "bin", "k6_bench.py"), "rb").read() == b"old\n"
    calls.clear()
    assert ib.maybe_update(run=run) is None and calls == []              # the same main isn't retried


def test_self_update_installs_and_execs(env, monkeypatch):
    runner_files_installed(env)
    ib = bi.Inbox()
    ib.fetch()
    main = ib.tip("main")

    def run(argv, **kw):
        if "selftest" in argv:
            return subprocess.CompletedProcess(argv, 0, stdout="ok    x\nPASS\n", stderr="")
        if "install" in argv:
            return subprocess.run(argv, **kw)
        return subprocess.CompletedProcess(argv, 0, "", "")
    assert ib.maybe_update(run=run) == "exec"
    b = os.path.join(br.work(), "bin")
    wt = os.path.join(br.work(), "worktrees", f"inbox-{main[:12]}")
    assert open(os.path.join(b, "bench_runner.py"), "rb").read() == open(os.path.join(wt, "tools", "bench_runner.py"), "rb").read()
    assert bi.installed_commit(br) == main
    assert open(os.path.join(b, "previous", "k6_bench.py"), "rb").read() == b"old\n"
    assert ib.maybe_update(run=run) is None                               # up to date now


def test_self_update_waits_for_idle(env):
    runner_files_installed(env)
    ib = bi.Inbox()
    ib.fetch()
    br.submit(dict(J("busy", {"do": "wait", "seconds": 0}), checkout=REPO))
    assert ib.maybe_update(run=lambda *a, **k: pytest.fail("ran while a job waits")) is None
    os.remove(os.path.join(br.qdir("incoming"), "busy.json"))
    open(br.qdir("PAUSE"), "w").write("Jeff")
    assert ib.maybe_update(run=lambda *a, **k: pytest.fail("ran while paused")) is None


def test_inbox_off_does_nothing(env):
    open(os.path.join(br.work(), "state", "inbox.off"), "w").write("x")
    ib = bi.Inbox()
    assert ib.tick() is None and not os.path.exists(ib.gd())


def test_network_errors_back_off(env, monkeypatch):
    monkeypatch.setenv("BENCH_INBOX_URL", str(env["tmp"] / "nowhere.git"))
    ib = bi.Inbox()
    assert ib.tick(idle=False) is None and ib.error and ib.backoff == 2 * bi.POLL_S


def test_self_update_new_unit_restarts(env, monkeypatch):
    runner_files_installed(env)
    unit = os.path.join(os.environ["HOME"], ".config", "systemd", "user", "blowfang-bench-runner.service")
    os.makedirs(os.path.dirname(unit))
    open(unit, "w").write("[Unit]\nDescription=old\n")
    ib = bi.Inbox()
    ib.fetch()
    calls = []

    def run(argv, **kw):
        calls.append(argv)
        if "selftest" in argv:
            return subprocess.CompletedProcess(argv, 0, stdout="PASS\n", stderr="")
        if "install" in argv:
            assert "--unit" in argv
            return subprocess.run(argv, **kw)
        return subprocess.CompletedProcess(argv, 0, "", "")
    assert ib.maybe_update(run=run) == "restart"
    assert ["systemctl", "--user", "daemon-reload"] in calls and "ExecStart" in open(unit).read()


def test_new_jobs_queued_while_a_job_runs(env, monkeypatch):
    """Jeff 11-30: a job pushed while another runs shows "queued" within minutes, not after the run"""
    import time
    monkeypatch.setattr(bi, "CANCEL_POLL_S", 0.05)
    monkeypatch.setattr(bi, "PICKUP_RUNNING_S", 0.0)
    ib = bi.Inbox()
    ib.tick(idle=False)                                   # the clone, as on hamlet
    ib.started({"id": "loc1", "who": "t1"})               # a local job runs: no inbox status, still watched
    try:
        assert submit(env, monkeypatch, J("r2", {"do": "wait", "seconds": 0})) == 0
        for _ in range(200):
            if (result(env, "r2") or {}).get("status") == "queued":
                break
            time.sleep(0.05)
        assert result(env, "r2")["status"] == "queued"
        assert [j["id"] for j in br.waiting()] == ["r2"]
    finally:
        ib.finished()


def test_armed_phase_is_pushed_while_the_job_runs(env, monkeypatch):
    """docs/armed-tests.md: the radio's ready and go reach the branch within seconds, with the times
    the runner saw them, so the thread tells Jeff "armed" (and the go's real time) without a guess"""
    import threading
    import time
    monkeypatch.setattr(bi, "ARM_POLL_S", 0.05)
    monkeypatch.setattr(bi, "PICKUP_RUNNING_S", 3600.0)
    monkeypatch.setattr(br, "checkout_clean", lambda co: (True, "abc1234"))
    assert submit(env, monkeypatch, J("a1", {"do": "arm", "file": "k6.log", "seconds": 60})) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    rd = br.run_dir("a1")
    os.makedirs(rd, exist_ok=True)
    gate = threading.Event()

    def radio():
        time.sleep(0.5)
        with open(os.path.join(rd, "k6.log"), "a") as f:
            f.write("K6 MOD say ARM ready name=KEYGO go=any dtmf=1 cue=0 wait_s=2400\n")
        gate.wait(30)
        with open(os.path.join(rd, "k6.log"), "a") as f:
            f.write("K6 MOD say ARM go via=dtmf s=3\n")
    threading.Thread(target=radio, daemon=True).start()
    t = threading.Thread(target=lambda: br.serve_once(claim=lambda *a, **k: None, release=lambda *a: None,
                                                      on_start=ib.started), daemon=True)
    t.start()
    try:
        for _ in range(300):
            res = result(env, "a1") or {}
            if (res.get("arm") or {}).get("phase") == "armed":
                break
            time.sleep(0.1)
        assert res["status"] == "running" and res["arm"]["name"] == "KEYGO", res
        phase, lines = bi.arm_text(res)
        assert phase == "armed" and "armed" in lines[1] and "DTMF 1" in lines[1] and " PT (" in lines[1]
    finally:
        gate.set()
        t.join(30)
        ib.finished()
    ib.tick(idle=False)
    res = result(env, "a1")
    assert res["status"] == "done" and res["arm"]["phase"] == "go" and res["arm"]["via"] == "dtmf"
    monkeypatch.chdir(env["client"])
    assert bi.main(["arm", "a1"]) == 0


def test_arm_text_says_what_happened():
    res = {"id": "x", "status": "failed", "arm": {"phase": "no", "name": "FSTV", "armed_utc": "2026-12-14T16:20:05Z",
                                                  "go_key": "UP", "dtmf": "1", "cue": "1", "no_utc": "2026-12-14T16:30:00Z",
                                                  "via": "cancel"}}
    phase, lines = bi.arm_text(res)
    assert phase == "no" and "8:20:05 AM PT (16:20:05Z)" in lines[1] and "cue" in lines[1]
    assert "nothing of the test was sent" in lines[-1] and "(cancel)" in lines[-1]
    assert bi.arm_text({"id": "y", "status": "queued"})[0] == "queued"


def test_running_watch_waits_its_turn(env, monkeypatch):
    calls = []
    ib = bi.Inbox(now=lambda: 1000.0)
    monkeypatch.setattr(ib, "poll", lambda: calls.append("poll"))
    monkeypatch.setattr(ib, "sync", lambda: calls.append("sync"))
    ib.pickup_running()
    assert calls == ["poll", "sync"] and ib.error is None
    calls.clear()
    ib.error, ib.next_poll = "net down", 2000.0           # backing off after a network error: no git
    ib.pickup_running()
    assert calls == []


def test_running_watch_still_sees_cancel(env, monkeypatch):
    import time
    monkeypatch.setattr(bi, "CANCEL_POLL_S", 0.05)
    assert submit(env, monkeypatch, J("c1", {"do": "wait", "seconds": 0})) == 0
    ib = bi.Inbox()
    ib.tick(idle=False)
    job = br.waiting()[0]
    ib.started(job)
    try:
        monkeypatch.chdir(env["client"])
        assert bi.main(["cancel", "c1"]) == 0
        for _ in range(200):
            if os.path.exists(br.cancel_path("c1")):
                break
            time.sleep(0.05)
        assert os.path.exists(br.cancel_path("c1"))
    finally:
        ib.finished()


# ---- a K6 flash from the inbox: only a bundle CI built ----

def ci_zip(tmp, commit, image=None):
    """a K6 bundle zipped as GitHub gives an artifact: manifest.json at the top"""
    import zipfile
    image = image if image is not None else b"\0" * 10 + br.PLACEHOLDER
    m = dict(format=1, build=f"{commit[:7]}-20261217T1500Z", image="aura-voice-explore.bin",
             sha256={"aura-voice-explore.bin": bi.sha256_bytes(image)})
    zp = tmp / f"blowfang-k6-{commit[:7]}.zip"
    with zipfile.ZipFile(zp, "w") as z:
        z.writestr("manifest.json", json.dumps(m))
        z.writestr("aura-voice-explore.bin", image)
    return zp.read_bytes()


def fake_github(monkeypatch, commit, digest, **over):
    art = {"id": 77, "name": f"blowfang-k6-{commit[:7]}", "expired": False, "digest": "sha256:" + digest,
           "workflow_run": {"id": 9, "head_sha": commit, "head_branch": "claude/x", "repository_id": 1,
                            "head_repository_id": 1}}
    run = {"id": 9, "path": bi.K6_CI_WORKFLOW, "conclusion": "success", "head_sha": commit}
    art.update(over.get("art", {}))
    run.update(over.get("run", {}))
    asked = []

    def get(path):
        asked.append(path)
        return {"/repos/baitisj/blowfang/actions/artifacts/77": art,
                "/repos/baitisj/blowfang/actions/runs/9": run}[path]
    monkeypatch.setattr(bi, "github_get", get)
    return asked


def K6J(jid, c, **step):
    return J(jid, {"do": "radio.identify", "radio": "k6"},
             dict({"do": "k6.install", "bundle": f"job:blowfang-k6-{c[:7]}.zip", "ci_artifact": 77,
                   "commit": c, "args": ["--no-backup", "--verify"]}, **step), freq_mhz="bench")


def test_k6_install_rules():
    c = "396c2b61e165282c2379f5ad44903496e69215df"
    assert bi.remote_rules(K6J("a", c), "a") == []
    for step, why in (({"bundle": "job:b"}, "job:NAME.zip"),
                      ({"ci_artifact": "77"}, "artifact's id"),
                      ({"commit": c[:7]}, "40 hex"),
                      ({"manifest_sha256": "0" * 64}, "reads it from the unpacked"),
                      ({"fetch": 1}, "fetch: true")):
        assert why in " ".join(bi.remote_rules(K6J("a", c, **step), "a")), step
    other = J("a", {"do": "pluto", "args": ["send", "job:x.wav"], "ci_artifact": 77})
    assert "only for k6.install" in " ".join(bi.remote_rules(other, "a"))
    for do in ("k6.flash", "k6.update"):
        assert "local submit" in " ".join(bi.remote_rules(J("a", {"do": do, "image": "job:k.bin"}), "a"))


def test_k6_install_from_ci_artifact(env, monkeypatch):
    main = git("rev-parse", "main", cwd=env["origin"])
    data = ci_zip(env["tmp"], main)
    asked = fake_github(monkeypatch, main, bi.sha256_bytes(data))
    j = K6J("f1", main)
    assert submit(env, monkeypatch, j, [(f"blowfang-k6-{main[:7]}.zip", data)]) == 0
    bi.Inbox().tick(idle=False)
    assert result(env, "f1")["status"] == "queued", result(env, "f1")
    assert asked == ["/repos/baitisj/blowfang/actions/artifacts/77", "/repos/baitisj/blowfang/actions/runs/9"]
    q = br.waiting()[0]
    st = q["steps"][1]
    assert os.path.isfile(os.path.join(st["bundle"], "manifest.json")) and "ci_artifact" not in st
    assert st["manifest_sha256"] == br.sha256(os.path.join(st["bundle"], "manifest.json"))
    assert q["inbox"]["ci"][0]["artifact"] == 77 and q["inbox"]["ci"][0]["run"] == 9


def test_k6_install_fetched_on_hamlet(env, monkeypatch):
    """"fetch": true: no zip in the job; the runner downloads it (gh on hamlet), then the same checks"""
    main = git("rev-parse", "main", cwd=env["origin"])
    data = ci_zip(env["tmp"], main)
    fake_github(monkeypatch, main, bi.sha256_bytes(data))
    got = []

    def gz(path, dst):
        got.append(path)
        with open(dst, "wb") as f:
            f.write(data)
    monkeypatch.setattr(bi, "github_zip", gz)
    assert submit(env, monkeypatch, K6J("f5", main, fetch=True)) == 0
    bi.Inbox().tick(idle=False)
    assert result(env, "f5")["status"] == "queued", result(env, "f5")
    assert got == ["/repos/baitisj/blowfang/actions/artifacts/77/zip"]
    st = br.waiting()[0]["steps"][1]
    assert os.path.isfile(os.path.join(st["bundle"], "manifest.json")) and "fetch" not in st


def test_k6_install_fetched_zip_still_checked(env, monkeypatch):
    main = git("rev-parse", "main", cwd=env["origin"])
    data = ci_zip(env["tmp"], main)
    fake_github(monkeypatch, main, "0" * 64)                 # GitHub's digest is another zip's

    def gz(path, dst):
        with open(dst, "wb") as f:
            f.write(data)
    monkeypatch.setattr(bi, "github_zip", gz)
    assert submit(env, monkeypatch, K6J("f6", main, fetch=True)) == 0
    bi.Inbox().tick(idle=False)
    r = result(env, "f6")
    assert r["status"] == "refused" and "not the artifact's digest" in r["reason"], r

    def fails(path, dst):
        raise OSError("gh: not signed in")
    monkeypatch.setattr(bi, "github_zip", fails)
    assert submit(env, monkeypatch, K6J("f7", main, fetch=True)) == 0
    bi.Inbox().tick(idle=False)
    r = result(env, "f7")
    assert r["status"] == "refused" and "can't download it here" in r["reason"], r


@pytest.mark.parametrize("over,why", (
    ({"art": {"digest": "sha256:" + "0" * 64}}, "not the artifact's digest"),
    ({"art": {"name": "aura-pager-x"}}, "not blowfang-k6-"),
    ({"art": {"expired": True}}, "expired"),
    ({"art": {"workflow_run": {"id": 9, "head_sha": "1" * 40, "repository_id": 1, "head_repository_id": 1}}},
     "was built from 1111"),
    ({"art": {"workflow_run": {"id": 9, "head_sha": "MAIN", "repository_id": 1, "head_repository_id": 2}}},
     "from a fork"),
    ({"run": {"conclusion": "failure"}}, "not a passed"),
    ({"run": {"path": ".github/workflows/uv21.yml"}}, "not a passed"),
))
def test_k6_install_ci_refusals(env, monkeypatch, over, why):
    main = git("rev-parse", "main", cwd=env["origin"])
    data = ci_zip(env["tmp"], main)
    wr = over.get("art", {}).get("workflow_run")
    if wr and wr["head_sha"] == "MAIN":
        wr["head_sha"] = main
    fake_github(monkeypatch, main, bi.sha256_bytes(data), **over)
    assert submit(env, monkeypatch, K6J("f2", main), [(f"blowfang-k6-{main[:7]}.zip", data)]) == 0
    bi.Inbox().tick(idle=False)
    r = result(env, "f2")
    assert r["status"] == "refused" and why in r["reason"], r
    assert br.waiting() == []


def test_k6_install_ci_commit_must_be_pushed_and_bundle_keyed(env, monkeypatch):
    c = "ab" * 20                                    # built by CI, but on no branch here
    data = ci_zip(env["tmp"], c)
    fake_github(monkeypatch, c, bi.sha256_bytes(data))
    assert submit(env, monkeypatch, K6J("f3", c), [(f"blowfang-k6-{c[:7]}.zip", data)]) == 0
    main = git("rev-parse", "main", cwd=env["origin"])
    bad = ci_zip(env["tmp"], main, image=b"\0" * 10)                 # no module loader: the runner's own check
    fake_github(monkeypatch, main, bi.sha256_bytes(bad))
    assert submit(env, monkeypatch, K6J("f4", main), [(f"blowfang-k6-{main[:7]}.zip", bad)]) == 0
    bi.Inbox().tick(idle=False)
    assert "not on any pushed branch" in result(env, "f3")["reason"]
    assert "no module loader" in result(env, "f4")["reason"], result(env, "f4")


# ---- a UV-21 Pro flash from the inbox: only a base image CI built (2026-12-25) ----

def uv21_zip(tmp, image=None):
    """uv21.yml's uv21-base artifact zipped as GitHub gives it: base.bin and base.elf at the top"""
    import zipfile
    image = image if image is not None else struct_image()
    zp = tmp / "uv21-base.zip"
    with zipfile.ZipFile(zp, "w") as z:
        z.writestr("base.bin", image)
        z.writestr("base.elf", b"\x7fELF")
    return zp.read_bytes()


def struct_image():
    """a made-up base image: the bootloader's check (stack in RAM), the module key's placeholder"""
    import struct
    return struct.pack("<II", 0x20004000, 0x08001101) + b"\0" * 200 + br.PLACEHOLDER + b"\0" * 40


def fake_uv21_github(monkeypatch, commit, digest, **over):
    art = {"name": "uv21-base"}
    art.update(over.get("art", {}))
    run = {"path": bi.UV21_CI_WORKFLOW}
    run.update(over.get("run", {}))
    return fake_github(monkeypatch, commit, digest, art=art, run=run)


def UVJ(jid, c, **step):
    return J(jid, {"do": "radio.identify", "radio": "uv21"},
             {"do": "kdh.probe", "args": ["--wait-boot-s", "60"]},
             dict({"do": "kdh.flash", "image": "job:uv21-base.zip", "ci_artifact": 77, "commit": c}, **step),
             freq_mhz="bench")


def test_kdh_flash_rules():
    c = "396c2b61e165282c2379f5ad44903496e69215df"
    assert bi.remote_rules(UVJ("a", c), "a") == []
    for step, why in (({"image": "job:base.bin"}, "job:NAME.zip"),
                      ({"ci_artifact": None}, "artifact's id"),
                      ({"commit": c[:7]}, "40 hex"),
                      ({"sha256": "0" * 64}, "reads it from the unpacked"),
                      ({"radio": "uv32"}, "only the UV-21 Pro"),
                      ({"fetch": "yes"}, "fetch: true")):
        assert why in " ".join(bi.remote_rules(UVJ("a", c, **step), "a")), step
    plain = J("a", {"do": "kdh.flash", "image": "job:base.bin", "sha256": "0" * 64})
    assert "job:NAME.zip" in " ".join(bi.remote_rules(plain, "a"))


def test_kdh_flash_from_ci_artifact_names_its_base_bin(env, monkeypatch):
    main = git("rev-parse", "main", cwd=env["origin"])
    data = uv21_zip(env["tmp"])
    fake_uv21_github(monkeypatch, main, bi.sha256_bytes(data))
    got = []

    def gz(path, dst):
        got.append(path)
        with open(dst, "wb") as f:
            f.write(data)
    monkeypatch.setattr(bi, "github_zip", gz)
    assert submit(env, monkeypatch, UVJ("u1", main, fetch=True)) == 0
    bi.Inbox().tick(idle=False)
    assert result(env, "u1")["status"] == "queued", result(env, "u1")
    st = br.waiting()[0]["steps"][2]
    assert st["image"].endswith("/base.bin") and os.path.isfile(st["image"])
    assert st["sha256"] == br.sha256(st["image"]) and "ci_artifact" not in st and "fetch" not in st


@pytest.mark.parametrize("over,why", (
    ({"art": {"name": "uv21-dumper"}}, "not uv21-base"),
    ({"run": {"path": bi.K6_CI_WORKFLOW}}, "not a passed .github/workflows/uv21.yml"),
    ({"run": {"conclusion": "failure"}}, "not a passed"),
))
def test_kdh_flash_ci_refusals(env, monkeypatch, over, why):
    main = git("rev-parse", "main", cwd=env["origin"])
    data = uv21_zip(env["tmp"])
    fake_uv21_github(monkeypatch, main, bi.sha256_bytes(data), **over)
    assert submit(env, monkeypatch, UVJ("u2", main), [("uv21-base.zip", data)]) == 0
    bi.Inbox().tick(idle=False)
    r = result(env, "u2")
    assert r["status"] == "refused" and why in r["reason"], r
