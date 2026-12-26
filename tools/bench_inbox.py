#!/usr/bin/env python3
"""The bench runner's inbox: cloud threads queue bench jobs by pushing them to the
claude/bench-jobs branch, and the runner on hamlet picks them up, checks them against the bench
rules, runs them and writes the results back to the same branch (Jeff, 2026-11-17). The runner
also keeps itself on main: while idle it installs a newer main once that main's own selftest
passes. docs/bench-runner.md, "The inbox", has the whole picture.

For threads (from any blowfang checkout, cloud or hamlet):

  bench_inbox.py submit JOB.json        push the job, and the files it names as job:NAME (found
                                        beside JOB.json), to the inbox branch
  bench_inbox.py show ID                its result.json, the files that came back, the log's tail
  bench_inbox.py get ID DEST            copy the files that came back into DEST
  bench_inbox.py status                 the runner's status.json and the last results
  bench_inbox.py arm ID [--wait MIN]    an armed job's state (docs/armed-tests.md): when the radio
                                        said ready, its go, how; with --wait, until it changes from
                                        what --since says (default: until armed, then until the go)
  bench_inbox.py cancel ID              ask the runner to drop a waiting job or stop a running one;
                                        a repeat's own id (ID-rN) stops that run, the first id stops
                                        the whole series

The branch:

  jobs/ID/job.json         the job (docs/bench-runner.md), plus its files
  jobs/ID/cancel           (any content) cancel it
  results/ID/result.json   queued | refused | running | done | failed | cancelled, with reasons
  results/ID/runner.log    the run's log, its tail if long
  results/ID/files/...     the run folder's small text files and the flac decoder's FLAC (files.json
                           lists them all; other audio, IQ, images and anything big stay on hamlet)
  status.json              the runner: its commit, the running job, the queue, the last poll

A job from the inbox differs from a local one in what it may name, because whoever can push to
the repository can queue it:
  - files only as "job:NAME" (a file pushed in the job's folder) or "run:NAME" (the job's run
    folder on hamlet, for outputs such as a Pluto capture), and a decode's input also as
    "done:JOB/NAME" (an earlier job's run folder, to decode a capture again); no hamlet paths
  - the tools run from main: "tools_commit" may pin a commit on main (default: main's tip). The
    UV-380 module steps may build the checkout's module sources from any pushed commit
    ("sources_commit"), once the module's #include files are checked to stay inside that tree
  - "branch_tools_commit" (Jeff, 2026-12-07) names one commit on a pushed claude/ branch: the
    per-radio tools that branch changed (BRANCH_TOOLS) run from it, laid over main's tree. That
    code runs unattended as the bench user, with the module key in reach. The runner, the bench
    limits, the Pluto and IC-7100 tools and everything that flashes stay main's
  - a decode step whose decoder runs from sotto (bench_runner.DECODERS) takes sotto at
    "sotto_commit", a commit on sotto's main (a worktree beside the others)
  - no flashes (k6.flash, k6.update, uv380.flash, pluto.flash, kdh.flash, rt950.flash,
    mini.flash) and no .c K6 modules: those stay a local submit on hamlet. A K6 module comes built
    (.bin), and the runner signs it. The flashes the inbox takes (Jeff, 2026-12-15: no overnight
    blocks): mini.next, the keyed trial image a mini.stage of the same job staged, onto a Mini
    that runs a system image, after its report gave a battery over the floor; k6.install of a
    K6 bundle that CI built; and (2026-12-25) kdh.flash of a UV-21 Pro base image that CI built
    (the uv21-base artifact of a passed "UV-21 Pro" run: its base.bin; the UV-21 only, never the
    UV-32). Either (ci_bundle): the job pushes the artifact's zip as it came from GitHub
    with "ci_artifact" (its id) and "commit" (40 hex) (or, with "fetch": true, leaves the zip out
    and the runner downloads it on hamlet with gh: a cloud session can't always reach the host
    GitHub serves artifact zips from), and the runner asks GitHub that the zip's
    sha256 is that artifact's digest, made by a passed run of that radio's workflow on that
    commit, a commit on a pushed branch, before it unpacks it; then the runner's own checks
    (manifest, keys, never-flash, identify gate, battery gate) as for a local submit
  - every other check is the runner's own, unchanged (bench_runner.check_job)

Standard library only. SPDX-License-Identifier: MIT
"""
import argparse
import copy
import datetime
import fnmatch
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

BRANCH = "claude/bench-jobs"
DEFAULT_URL = "https://github.com/baitisj/blowfang"
SOTTO_URL = "https://github.com/baitisj/sotto"     # BENCH_SOTTO_URL overrides (decoders from sotto)
POLL_S = 60                        # the inbox fetch, idle
POLL_MAX_S = 900                   # backoff after network errors
CANCEL_POLL_S = 60                 # a running inbox job: look for jobs/ID/cancel this often
ARM_POLL_S = 5                     # a running job's arm.json (docs/armed-tests.md): pushed this soon after
                                   # it changes, so the thread tells Jeff "armed" and the go's real time
PICKUP_RUNNING_S = 120             # a job running: queue new inbox jobs this often (Jeff 11-30: within 3 min)
UPDATE_EVERY_S = 300               # look for a newer main this often (idle only)
HEARTBEAT_S = 3600                 # status.json pushed at least this often
MAX_FILES = 64                     # files in one job's folder
MAX_FILE = 16 << 20
MAX_JOB = 32 << 20
# What comes back in results/ID/files: small text only. The branch is public and every clone
# carries all of it, so audio, IQ, images and dumps stay in the run folder on hamlet (files.json
# lists them with size, sha256 and path). Until 2026-11-27 runs sent back files up to 20 MB, and
# the branch grew to ~800 MB, off-air captures included.
RETURN_TYPES = (".json", ".jsonl", ".log", ".txt", ".out", ".md", ".csv", ".tsv")
RETURN_FILE_MAX = 512 << 10        # a run's file that comes back in results/ID/files
RETURN_JOB_MAX = 4 << 20
# FLAC comes back too, only ever made on purpose by the flac decoder (a job asks for it), so that a
# take can be heard off hamlet. Jeff 2026-12-25 22:08Z, about his own voice on the air: "I don't
# mind my voice out there". Keep it to takes of our own transmissions.
RETURN_AUDIO_TYPES = (".flac",)
RETURN_AUDIO_FILE_MAX = 16 << 20
RETURN_AUDIO_JOB_MAX = 32 << 20
LOG_MAX = 512 << 10
KEEP_WORKTREES = 6                 # inbox-* / src-* worktrees kept beside the ones in use
FINAL = ("done", "failed", "refused", "cancelled")
REMOTE_NO_STEPS = ("k6.flash", "k6.update", "uv380.flash", "pluto.flash", "rt950.flash",
                   "mini.flash")
# k6.install from the inbox: only a bundle CI built (ci_bundle). The repository whose Actions made
# it and the workflow that must have made it; BENCH_GITHUB_API / BENCH_CI_REPO override for tests.
GITHUB_API = "https://api.github.com"
CI_REPO = "baitisj/blowfang"
K6_CI_WORKFLOW = ".github/workflows/k6-firmware.yml"
K6_CI_ARTIFACT = "blowfang-k6-"      # + the commit's first 7 hex (k6-firmware.yml's bundle)
UV21_CI_WORKFLOW = ".github/workflows/uv21.yml"
UV21_CI_ARTIFACT = "uv21-base"       # base.bin and base.elf (uv21.yml)
# the steps the inbox takes a CI build for: the step's field that names the zip, the workflow, the
# artifact's name for a commit, and the file in it the step then names (with its sha256)
CI_STEPS = {
    "k6.install": ("bundle", K6_CI_WORKFLOW, lambda c: K6_CI_ARTIFACT + c[:7], "manifest.json"),
    "kdh.flash": ("image", UV21_CI_WORKFLOW, lambda c: UV21_CI_ARTIFACT, "base.bin"),
}
CI_ZIP_FILES = 64                    # members of an artifact zip
CI_ZIP_MAX = 16 << 20                # bytes unpacked
SOURCES_STEPS = (
    "uv380.send",
    "uv380.m17",
    "uv380.ysf",
    "uv380.voice",
    "uv380.sotto",
    "uv380.rx",
    "uv21.mod",
    "mod.run",
    "mod.air",
    "k6.resident",                  # its module, sent now and again after every job on the K6
)
PATH_FIELDS = (
    "bundle",
    "image",
    "module",
    "radio_tool",
    "core",
    "data",                         # mini.system store: an app's data beside its module
)
RUNNER_FILES = (
    "bench_runner.py",
    "bench_inbox.py",
    "bench_battery.py",
    "bench_jeff_ok.py",
    "k6_bench.py",
    "k6-reset-trigger.sh",
)
# What an inbox job's branch_tools_commit may bring from a claude/ branch (Jeff, 2026-12-07: "Make
# it so. Let's make building and iterating on ram modules quick", and his card the same day): the
# per-radio tools on the path of a RAM module run, and no more. A pattern's * stays inside one
# path part. Everything else in the checkout is main's: the runner and its limits, the bench
# tools, the Pluto's and the IC-7100's tools, the tools that send (k6_upload.py) or flash.
BRANCH_TOOLS = (
    "radios/*/tools/*.py",          # a radio's own host tools (the Mini's mini_system.py, mini_mod.py, ...)
    "modem/*mod.py",                # the module builders: k6mod, picmod, uv21mod, uv380mod
    "tools/uv380_i2sprobe.py",      # the UV-380's bench commands over USB
)
BRANCH_TOOLS_NEVER = (              # inside the patterns, but on the way to a flash
    "radios/uv5rmini/tools/stage_trial.py",
    "radios/uv5rmini/tools/mini_image.py",
)
BRANCH_TOOLS_MAX = 32               # files one job may bring
BRANCH_TOOL_MAX = 1 << 20           # bytes, each
BRANCH_TOOL_DIRS = ("tools/", "modem/", "radios/")      # a changed file here that stays main's is listed
IDENT = ["-c", "user.name=hamlet bench runner", "-c", "user.email=bench-runner@hamlet.invalid"]
HEX_RE = re.compile(r"^[0-9a-f]{7,40}$")
NAME_RE = re.compile(r"^[A-Za-z0-9._-][A-Za-z0-9._/-]{0,199}$")
# a module source may not read files from outside its tree: these would put a hamlet file in the
# module (and so on the air) or in the compiler's errors (and so in the public log)
SOURCE_BAD = (re.compile(r"^\s*#\s*embed\b", re.M), re.compile(r"__has_embed"),
              re.compile(r"\.incbin\b"), re.compile(r"\.include\b"), re.compile(r"\bincbin\b"))
INCLUDE_RE = re.compile(r"^\s*#\s*(include|include_next|import)\b\s*(.*)$", re.M)

BR = None                          # the bench_runner module (bind() sets it; the runner's own copy)


class InboxError(Exception):
    pass


def bind(br):
    global BR
    if br is not None:
        BR = br


def _br():
    global BR
    if BR is None:                 # a thread's checkout: the runner beside this file, for the rules
        sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
        import bench_runner
        BR = bench_runner
    return BR


def return_why(rel, size, budget, audio_budget=RETURN_AUDIO_JOB_MAX):
    """None when a run's file comes back in the branch, else why it stays on hamlet; the text
    budget and the FLAC budget are separate (is_audio_return says which a file spends)"""
    if is_audio_return(rel):
        if size > RETURN_AUDIO_FILE_MAX:
            return f"over {RETURN_AUDIO_FILE_MAX >> 20} MB"
        if size > audio_budget:
            return f"over the job's {RETURN_AUDIO_JOB_MAX >> 20} MB of FLAC"
        return None
    if not rel.lower().endswith(RETURN_TYPES):
        return "not text or FLAC (other audio, IQ, images and dumps stay on hamlet)"
    if size > RETURN_FILE_MAX:
        return f"over {RETURN_FILE_MAX >> 10} KB"
    if size > budget:
        return f"over the job's {RETURN_JOB_MAX >> 20} MB"
    return None


def is_audio_return(rel):
    return rel.lower().endswith(RETURN_AUDIO_TYPES)


def utcnow():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def sha256_bytes(b):
    return hashlib.sha256(b).hexdigest()


# ---- the rules for a job from the inbox (both sides: submit lints with them, the runner refuses) ----

def job_refs(job):
    """every (prefix, name) a job names as job:NAME / run:NAME, in path fields and args"""
    out = []
    for step in job.get("steps") or []:
        if not isinstance(step, dict):
            continue
        vals = [step.get(f) for f in PATH_FIELDS] + list(step.get("args") or [])
        for v in vals:
            if not isinstance(v, str):
                continue
            if v.startswith("--") and "=" in v:
                v = v.split("=", 1)[1]
            for pfx in ("job:", "run:", "done:"):
                if v.startswith(pfx):
                    out.append((pfx, v[len(pfx):]))
    return out


def safe_name(n):
    """a relative name inside a folder: no absolute path, no .., no hidden first part"""
    if not isinstance(n, str) or not NAME_RE.match(n) or n.startswith("/"):
        return False
    parts = n.split("/")
    return all(p not in ("", ".", "..") for p in parts) and not parts[0].startswith(".")


def branch_tool(path):
    """may a job's branch_tools_commit bring this file (a path in the repository)?"""
    if path in BRANCH_TOOLS_NEVER or not safe_name(path):
        return False
    parts = path.split("/")
    if parts[0] == "tools" and (parts[-1] in RUNNER_FILES or parts[-1].startswith(("bench_", "pluto_"))):
        return False
    for pat in BRANCH_TOOLS:
        pp = pat.split("/")
        if len(pp) == len(parts) and all(fnmatch.fnmatchcase(a, b) for a, b in zip(parts, pp)):
            return True
    return False


def remote_rules(job, jid=None):
    """the problems with a job from the inbox beyond the runner's own checks"""
    br = _br()
    p = []
    if not isinstance(job, dict):
        return ["the job is not a JSON object"]
    if jid is not None and job.get("id") != jid:
        p.append(f"id {job.get('id')!r} must be the folder's name ({jid})")
    for k in ("checkout", "sources", "sotto", "inbox", "take_serial"):
        if k in job:
            p.append(f"{k}: the runner sets it for an inbox job (use tools_commit / branch_tools_commit /"
                     " sources_commit / sotto_commit)")
    for k in ("tools_commit", "branch_tools_commit", "sources_commit", "sotto_commit"):
        if k in job and not (isinstance(job[k], str) and HEX_RE.match(job[k])):
            p.append(f"{k}: a commit, 7-40 lower-case hex")
    steps = job.get("steps")
    if not isinstance(steps, list):
        return p + ["steps: a list"]
    dos = [s.get("do") for s in steps if isinstance(s, dict)]
    if "sources_commit" in job and not any(d in SOURCES_STEPS for d in dos):
        p.append(f"sources_commit: only for the module steps ({', '.join(SOURCES_STEPS)})")
    sotto_decodes = [s for s in steps if isinstance(s, dict) and s.get("do") == "decode" and s.get("args")
                     and (br.DECODERS.get(s["args"][0]) or {}).get("repo") == "sotto"]
    if sotto_decodes and "sotto_commit" not in job:
        p.append("sotto_commit: a decode from sotto needs it (a commit on sotto's main)")
    if "sotto_commit" in job and not sotto_decodes:
        p.append("sotto_commit: only for a decode step whose decoder runs from sotto")
    for i, s in enumerate(steps):
        if not isinstance(s, dict):
            continue
        what = f"step {i + 1} ({s.get('do')})"
        if s.get("do") in REMOTE_NO_STEPS:
            p.append(f"{what}: flashes are a local submit on hamlet (bench_runner.py submit), not the inbox")
        if s.get("do") not in br.STEP_TIMEOUT:
            p.append(f"{what}: 'do' must be one of {', '.join(br.STEP_TIMEOUT)}")
        if s.get("do") == "k6.upload" and str(s.get("module", "")).endswith(".c"):
            p.append(f"{what}: push the built module (.bin) and its sha256; the inbox doesn't compile K6 modules")
        if s.get("do") == "k6.upload" and not s.get("sha256"):
            p.append(f"{what}: needs sha256 of the module")
        if s.get("do") in CI_STEPS:
            p += ci_step_rules(s, what)
        elif "ci_artifact" in s:
            p.append(f"{what}: ci_artifact: only for {', '.join(CI_STEPS)}")
        if s.get("do") == "mini.stage" and not (isinstance(s.get("battery"), str)
                                                and 0 < len(s["battery"].strip()) <= 200):
            p.append(f"{what}: battery: Jeff's word on the battery, 1-200 characters (the runner refuses more)")
        vals = [s.get(f) for f in PATH_FIELDS if f in s] + [a for a in s.get("args") or [] if isinstance(a, str)]
        for v in vals:
            if not isinstance(v, str):
                continue
            x = v.split("=", 1)[1] if v.startswith("--") and "=" in v else v
            if x.startswith(("/", "~")):
                p.append(f"{what}: '{v}': name files as job:NAME or run:NAME, not hamlet paths")
            if x.startswith("done:") and not decode_input(br, s, v):
                p.append(f"{what}: '{v}': done:JOB/NAME (an earlier job's run folder) is only a decode's input")
            elif x.startswith("done:") and len(x[len("done:"):].split("/")) < 2:
                p.append(f"{what}: '{v}': done:JOB/NAME, an earlier job's id, then the file in its run folder")
    for pfx, n in job_refs(job):
        if not safe_name(n):
            p.append(f"'{pfx}{n}': a plain relative name (no /, .., or leading dot)")
    return p


def decode_input(br, s, v):
    """is v one of a decode step's inputs (not its output)?"""
    args = s.get("args") or []
    d = br.DECODERS.get(args[0]) if s.get("do") == "decode" and args else None
    return bool(d) and any(a == v and k == "in" for k, a in zip(d["args"], args[1:]))


def ci_step_rules(s, what):
    """an inbox k6.install or kdh.flash: the CI artifact's zip as GitHub gave it, its id and the
    full commit; the runner works out the rest (ci_bundle)"""
    p = []
    field = CI_STEPS[s["do"]][0]
    b = s.get(field)
    if not (isinstance(b, str) and b.startswith("job:") and b.endswith(".zip")):
        p.append(f"{what}: {field}: job:NAME.zip, the CI artifact's zip as GitHub gave it (gh api"
                 " repos/OWNER/REPO/actions/artifacts/ID/zip)")
    a = s.get("ci_artifact")
    if not (isinstance(a, int) and not isinstance(a, bool) and a > 0):
        p.append(f"{what}: ci_artifact: the artifact's id (a number) from the radio's firmware run")
    if not (isinstance(s.get("commit"), str) and re.match(r"^[0-9a-f]{40}$", s["commit"])):
        p.append(f"{what}: commit: the whole commit (40 hex) the CI run built")
    for f in ("manifest_sha256", "sha256"):
        if f in s:
            p.append(f"{what}: {f}: the runner reads it from the unpacked artifact")
    if s["do"] == "kdh.flash" and s.get("radio", "uv21") != "uv21":
        p.append(f"{what}: from the inbox only the UV-21 Pro (its CI base image); the UV-32 stays local")
    if "fetch" in s and s["fetch"] is not True:
        p.append(f"{what}: fetch: true (the runner downloads the zip), or leave it out")
    return p


def github_get(path):
    """GET a GitHub REST path (no token: the repository is public) -> the JSON (a seam for tests)"""
    import urllib.request
    url = os.environ.get("BENCH_GITHUB_API", GITHUB_API).rstrip("/") + path
    req = urllib.request.Request(url, headers={"Accept": "application/vnd.github+json",
                                               "User-Agent": "blowfang-bench-runner"})
    with urllib.request.urlopen(req, timeout=30) as r:
        return json.loads(r.read().decode())


def github_zip(path, dst):
    """GET a GitHub REST path that answers with a redirect to a zip (an artifact's) into dst, with
    hamlet's gh (signed in: GitHub serves artifact zips only to a signed-in client, even for a
    public repository) (a seam for tests)"""
    with open(dst, "wb") as f:
        r = subprocess.run(["gh", "api", path], stdout=f, stderr=subprocess.PIPE, timeout=300)
    if r.returncode:
        os.unlink(dst)
        raise OSError(r.stderr.decode(errors="replace").strip()[:200] or f"gh exit {r.returncode}")


def ci_bundle(stage, step, pushed):
    """check an inbox k6.install's or kdh.flash's zip against GitHub (the artifact's digest, from
    a passed run of the radio's workflow on the job's commit, on a pushed branch: pushed(commit)
    says) and unpack it beside it; -> (the job: name the step then names: the unpacked folder for
    a k6.install, its base.bin for a kdh.flash; the sha256 of its manifest / image; what was
    checked). Raises InboxError."""
    import zipfile
    field, workflow, art_name, inner = CI_STEPS[step["do"]]
    name = step[field][len("job:"):]
    zp = os.path.join(stage, name)
    commit, aid = step["commit"], step["ci_artifact"]
    repo = os.environ.get("BENCH_CI_REPO", CI_REPO)
    if not os.path.isfile(zp) and step.get("fetch") is True:
        try:
            github_zip(f"/repos/{repo}/actions/artifacts/{aid}/zip", zp)
        except (OSError, subprocess.SubprocessError) as e:
            raise InboxError(f"ci_artifact {aid}: can't download it here ({e})")
        if os.path.getsize(zp) > CI_ZIP_MAX:
            raise InboxError(f"{name}: over {CI_ZIP_MAX >> 20} MB")
    if not os.path.isfile(zp):
        raise InboxError(f"{field} {step[field]}: not pushed with the job")
    try:
        art = github_get(f"/repos/{repo}/actions/artifacts/{aid}")
        run_id = (art.get("workflow_run") or {}).get("id")
        run = github_get(f"/repos/{repo}/actions/runs/{run_id}") if run_id else {}
    except (OSError, ValueError) as e:
        raise InboxError(f"ci_artifact {aid}: can't ask GitHub ({e})")
    wr = art.get("workflow_run") or {}
    want = art_name(commit)
    probs = []
    if art.get("name") != want:
        probs.append(f"ci_artifact {aid} is {art.get('name')!r}, not {want}")
    if art.get("expired"):
        probs.append(f"ci_artifact {aid} has expired")
    if wr.get("head_sha") != commit or run.get("head_sha") != commit:
        probs.append(f"ci_artifact {aid} was built from {wr.get('head_sha')}, not {commit}")
    if wr.get("head_repository_id") != wr.get("repository_id"):
        probs.append(f"ci_artifact {aid} was built from a fork")
    if run.get("path") != workflow or run.get("conclusion") != "success":
        probs.append(f"ci_artifact {aid}: run {run_id} is {run.get('path')} {run.get('conclusion')},"
                     f" not a passed {workflow}")
    digest = sha256_bytes(open(zp, "rb").read())
    if art.get("digest") != "sha256:" + digest:
        probs.append(f"{name}: sha256 {digest} is not the artifact's digest {art.get('digest')}")
    if not pushed(commit):
        probs.append(f"commit {commit}: not on any pushed branch")
    if probs:
        raise InboxError("; ".join(probs))
    dname = name[:-len(".zip")]
    d = os.path.join(stage, dname)
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    try:
        with zipfile.ZipFile(zp) as z:
            infos = [i for i in z.infolist() if not i.is_dir()]
            if len(infos) > CI_ZIP_FILES or sum(i.file_size for i in infos) > CI_ZIP_MAX:
                raise InboxError(f"{name}: at most {CI_ZIP_FILES} files, {CI_ZIP_MAX >> 20} MB unpacked")
            for i in infos:
                if not safe_name(i.filename) or (i.external_attr >> 16) & 0o170000 == 0o120000:
                    raise InboxError(f"{name}: {i.filename!r}: not a plain relative file")
                dst = os.path.join(d, i.filename)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, "wb") as f:
                    f.write(z.read(i))
    except zipfile.BadZipFile as e:
        raise InboxError(f"{name}: {e}")
    mp = os.path.join(d, inner)
    if not os.path.isfile(mp):
        raise InboxError(f"{name}: no {inner} at its top")
    seen = {"artifact": aid, "name": art.get("name"), "digest": art.get("digest"), "run": run_id,
            "workflow": run.get("path"), "branch": wr.get("head_branch"), "commit": commit}
    ref = "job:" + dname + ("" if step["do"] == "k6.install" else "/" + inner)
    return ref, sha256_bytes(open(mp, "rb").read()), seen


def lint(job):
    """the checks a thread can run without hamlet: the inbox rules and the job's shape"""
    br = _br()
    p = remote_rules(job, job.get("id") if isinstance(job, dict) else None)
    if not isinstance(job, dict):
        return p
    if not br.ID_RE.match(str(job.get("id", ""))):
        p.append("id: lower case letters, digits, . _ -, up to 64")
    if not br.WHO_RE.match(str(job.get("who", ""))):
        p.append("who: one short word (the thread)")
    f = job.get("freq_mhz", 440.850)
    if f != "bench":
        try:
            if not br.kb.in_band(br.as_hz(f)):
                p.append(f"freq_mhz {f}: a 70 cm channel (430.010-449.990) or \"bench\"")
        except (TypeError, ValueError):
            p.append(f"freq_mhz {f!r}: MHz, such as 440.850")
    m = job.get("minutes")
    if not isinstance(m, (int, float)) or not 0 < m <= br.JOB_MAX_MIN:
        p.append(f"minutes: 1..{br.JOB_MAX_MIN}")
    return p


def scan_sources(root, rel):
    """the problems with a module source and the files it #includes, inside the tree root: every
    quoted include found must stay in root, none may be absolute or climb out with .., and no
    #embed / .incbin / asm .include (they read any file)"""
    root = os.path.realpath(root)
    todo, seen, p = [os.path.join(root, rel)], set(), []
    while todo:
        f = os.path.realpath(todo.pop())
        if f in seen:
            continue
        seen.add(f)
        if not (f == root or f.startswith(root + os.sep)):
            p.append(f"{os.path.relpath(f, root)}: outside the sources tree")
            continue
        try:
            text = open(f, errors="replace").read()
        except OSError as e:
            p.append(f"{os.path.relpath(f, root)}: {e}")
            continue
        r = os.path.relpath(f, root)
        for bad in SOURCE_BAD:
            if bad.search(text):
                p.append(f"{r}: '{bad.pattern}' is not allowed in a module from the inbox")
        for m in INCLUDE_RE.finditer(text):
            arg = m.group(2).strip()
            q = re.match(r'^"([^"]+)"|^<([^>]+)>', arg)
            if not q:
                p.append(f"{r}: '#{m.group(1)} {arg}': a computed include")
                continue
            name = q.group(1) or q.group(2)
            if name.startswith("/") or "\\" in name:
                p.append(f"{r}: #include {name}: an absolute path")
                continue
            if q.group(1):
                cand = os.path.realpath(os.path.join(os.path.dirname(f), name))
                if os.path.exists(cand):
                    todo.append(cand)       # the walk checks it stays inside root
                    continue
            if ".." in name.split("/"):
                p.append(f"{r}: #include {name}: climbs out of the include path")
    return p


# ---- git ----

def git(*args, gd=None, cwd=None, data=None, env=None, check=True, timeout=180):
    argv = ["git"] + (["--git-dir", gd] if gd else []) + list(args)
    e = dict(os.environ, GIT_TERMINAL_PROMPT="0", **(env or {}))
    r = subprocess.run(argv, cwd=cwd, input=data, capture_output=True, env=e, timeout=timeout)
    if check and r.returncode:
        raise InboxError(f"git {' '.join(args[:3])}: {(r.stderr or r.stdout).decode(errors='replace').strip()[:300]}")
    return r


def out(*args, **kw):
    return git(*args, **kw).stdout.decode(errors="replace").strip()


def rev(ref, gd=None, cwd=None):
    r = git("rev-parse", "--verify", "-q", ref + "^{commit}", gd=gd, cwd=cwd, check=False)
    return r.stdout.decode().strip() if r.returncode == 0 else None


def ls_tree(tip, path, gd=None, cwd=None, recursive=True):
    """[(mode, type, sha, size, name)] under path in tip (names relative to path)"""
    args = ["ls-tree", "-z", "-l"] + (["-r"] if recursive else []) + [tip, "--", path.rstrip("/") + "/"]
    r = git(*args, gd=gd, cwd=cwd, check=False)
    ents = []
    for e in r.stdout.decode(errors="replace").split("\0"):
        if not e:
            continue
        meta, name = e.split("\t", 1)
        mode, typ, sha, size = meta.split()
        ents.append((mode, typ, sha, int(size) if size.isdigit() else 0, name[len(path.rstrip("/")) + 1:]))
    return ents


def blob(sha, gd=None, cwd=None):
    return git("cat-file", "blob", sha, gd=gd, cwd=cwd).stdout


# ---- the runner's side ----

class Inbox:
    """the inbox inside the runner's serve loop: tick() between jobs, started() when one starts"""

    def __init__(self, now=time.time):
        self.now = now
        self.next_poll = 0.0
        self.backoff = POLL_S
        self.next_update = now() + 60
        self.last_status = None
        self.last_status_push = 0.0
        self.last_poll = None
        self.error = None
        self.update_note = None
        self.cancel_watch = None
        self.lock = threading.Lock()      # the repo's git: the serve loop or the cancel watch, not both

    # where things are
    @staticmethod
    def root():
        return os.path.join(_br().work(), "inbox")

    def gd(self):
        return os.path.join(self.root(), "blowfang.git")

    def state_path(self):
        return os.path.join(self.root(), "state.json")

    def state(self):
        return _br().get_json(self.state_path()) or {"seen": {}, "pushed": {}}

    def save(self, st):
        _br().put_json(self.state_path(), st)

    @staticmethod
    def enabled():
        return not os.path.exists(os.path.join(_br().work(), "state", "inbox.off"))

    @staticmethod
    def autoupdate():
        return not os.path.exists(os.path.join(_br().work(), "state", "autoupdate.off"))

    def url(self):
        if os.environ.get("BENCH_INBOX_URL"):
            return os.environ["BENCH_INBOX_URL"]
        r = git("-C", _br().default_checkout(), "remote", "get-url", "origin", check=False)
        u = r.stdout.decode().strip() if r.returncode == 0 else ""
        return u or DEFAULT_URL

    def ensure_clone(self):
        if not os.path.isdir(self.gd()):
            os.makedirs(self.root(), exist_ok=True)
            git("clone", "--bare", "--quiet", self.url(), self.gd(), timeout=600)
            _br().note(f"inbox: cloned {self.url()} into {self.gd()}")

    def fetch(self):
        self.ensure_clone()
        git("fetch", "--quiet", "--prune", "origin", "+refs/heads/*:refs/heads/*", gd=self.gd(), timeout=120)
        self.last_poll = utcnow()

    def tip(self, ref=BRANCH):
        return rev("refs/heads/" + ref, gd=self.gd())

    # worktrees
    def worktree(self, commit, kind, gd=None):
        """a clean detached worktree of commit under worktrees/, made once and reused"""
        gd = gd or self.gd()
        p = os.path.join(_br().work(), "worktrees", f"{kind}-{commit[:12]}")
        if os.path.isdir(p) and rev("HEAD", cwd=p) == commit:
            ok, _ = _br().checkout_clean(p)
            if ok:
                return p
            raise InboxError(f"{p} has changed files (someone worked in it); remove it and retry")
        git("worktree", "prune", gd=gd, check=False)
        if os.path.exists(p):
            raise InboxError(f"{p} exists and isn't at {commit[:12]}")
        git("worktree", "add", "--detach", "--force", p, commit, gd=gd, timeout=300)
        return p

    def branch_tools(self, base, want):
        """(commit, record) for a job's branch_tools_commit: a commit of the runner's own making,
        main's tree at base with the per-radio tools the branch changed laid over it. The commit
        depends only on base and the branch's commit, so its worktree is made once and reused"""
        gd = self.gd()
        full = rev(want, gd=gd)
        refs = [r for r in out("for-each-ref", "--contains", full, "--format=%(refname)", "refs/heads/claude/",
                               gd=gd).split() if r != "refs/heads/" + BRANCH] if full else []
        if not refs:
            raise InboxError(f"branch_tools_commit {want}: not a commit on a pushed claude/ branch")
        r = git("merge-base", base, full, gd=gd, check=False)
        mb = r.stdout.decode().strip() if r.returncode == 0 else ""
        if not mb:
            raise InboxError(f"branch_tools_commit {want}: shares no history with main")
        if mb == full:
            raise InboxError(f"branch_tools_commit {want}: already on main (use tools_commit)")
        recs = git("diff-tree", "-r", "-z", "--no-renames", mb, full, gd=gd).stdout.decode(errors="replace").split("\0")
        mains = {}

        def main_blob(path):
            if path not in mains:
                e = git("ls-tree", "-z", base, "--", path, gd=gd).stdout.decode(errors="replace")
                mains[path] = e.split("\t")[0].split()[2] if e else None
            return mains[path]

        files, left = [], []
        for meta, path in zip(recs[0::2], recs[1::2]):
            _, mode, _, sha, status = meta.lstrip(":").split()
            if not branch_tool(path):
                if path.startswith(BRANCH_TOOL_DIRS):
                    left.append(path)
                continue
            if status == "D":
                left.append(path + " (deleted on the branch)")
                continue
            if mode not in ("100644", "100755"):
                raise InboxError(f"branch_tools_commit: {path}: plain files only (no links or submodules)")
            if int(out("cat-file", "-s", sha, gd=gd)) > BRANCH_TOOL_MAX:
                raise InboxError(f"branch_tools_commit: {path}: over {BRANCH_TOOL_MAX >> 10} KB")
            if main_blob(path) != sha:
                files.append({"path": path, "mode": mode, "blob": sha, "main_blob": main_blob(path)})
        if not files:
            raise InboxError(f"branch_tools_commit {want}: the branch changes none of the tools a job may bring"
                             f" ({', '.join(BRANCH_TOOLS)}); leave it out" +
                             (f". These stay main's: {', '.join(left[:12])}" if left else ""))
        if len(files) > BRANCH_TOOLS_MAX:
            raise InboxError(f"branch_tools_commit {want}: {len(files)} tools (at most {BRANCH_TOOLS_MAX})")
        when = out("show", "-s", "--format=%ct", base, gd=gd) + " +0000"
        fd, idx = tempfile.mkstemp(prefix="index-", dir=self.root())
        os.close(fd)
        os.unlink(idx)
        env = {"GIT_INDEX_FILE": idx, "GIT_AUTHOR_NAME": "hamlet bench runner", "GIT_COMMITTER_NAME": "hamlet bench runner",
               "GIT_AUTHOR_EMAIL": "bench-runner@hamlet.invalid", "GIT_COMMITTER_EMAIL": "bench-runner@hamlet.invalid",
               "GIT_AUTHOR_DATE": when, "GIT_COMMITTER_DATE": when}
        try:
            git("read-tree", base, gd=gd, env=env)
            git("update-index", "--add", "--index-info", gd=gd, env=env,
                data="".join(f"{f['mode']} {f['blob']}\t{f['path']}\n" for f in files).encode())
            tree = out("write-tree", gd=gd, env=env)
            commit = out("commit-tree", tree, "-p", base, "-p", full, "-m",
                         f"main {base[:12]} with the per-radio tools of {full[:12]} (an inbox job's branch_tools_commit)",
                         gd=gd, env=env)
        finally:
            if os.path.exists(idx):
                os.unlink(idx)
        return commit, {"commit": full, "branches": [r[len("refs/heads/"):] for r in refs[:4]], "main": base,
                        "merge_base": mb, "checkout_commit": commit,
                        "files": [{k: f[k] for k in ("path", "blob", "main_blob")} for f in files],
                        "left_as_main": left[:40]}

    def sotto_gd(self):
        return os.path.join(self.root(), "sotto.git")

    def sotto_worktree(self, commit):
        """sotto at commit, which must be on sotto's main (a decoder runs its code on hamlet)"""
        gd = self.sotto_gd()
        if not os.path.isdir(gd):
            git("clone", "--bare", "--quiet", os.environ.get("BENCH_SOTTO_URL") or SOTTO_URL, gd, timeout=600)
        git("fetch", "--quiet", "origin", "+refs/heads/main:refs/heads/main", gd=gd, timeout=180)
        full = rev(commit, gd=gd)
        if not full or git("merge-base", "--is-ancestor", full, "refs/heads/main", gd=gd, check=False).returncode:
            raise InboxError(f"sotto_commit {commit}: not a commit on sotto's main")
        return self.worktree(full, "sotto", gd=gd)

    def prune_worktrees(self):
        """drop old inbox-* / src-* / tools-* worktrees no queued or running job uses (the newest kept)"""
        br = _br()
        base = os.path.realpath(os.path.join(br.work(), "worktrees"))
        used = set()
        for j in br.waiting() + [((br.get_json(br.qdir("running.json")) or {}).get("job") or {})]:
            for k in ("checkout", "sources", "sotto"):
                if j.get(k):
                    used.add(os.path.realpath(j[k]))
        saver = getattr(br, "saver_state", lambda: {})()       # the Mini's idle screensaver runs its tools
        if saver.get("on") and saver.get("tools"):
            used.add(os.path.realpath(saver["tools"]))
        for kinds, gd in (("inbox|src|tools", self.gd()), ("sotto", self.sotto_gd())):
            mine = []
            for n in os.listdir(base) if os.path.isdir(base) else []:
                if re.match(rf"^({kinds})-[0-9a-f]{{12}}$", n):
                    p = os.path.join(base, n)
                    mine.append((os.path.getmtime(p), p))
            for _, p in sorted(mine)[:-KEEP_WORKTREES]:
                if os.path.realpath(p) not in used:
                    git("worktree", "remove", "--force", p, gd=gd, check=False)

    # picking jobs up
    def poll(self):
        """fetch; queue (or refuse) every job in the branch not seen yet; look for cancels"""
        self.fetch()
        tip = self.tip()
        if tip is None:
            raise InboxError(f"no {BRANCH} branch at {self.url()}")
        st = self.state()
        done = {e[4].split("/")[0] for e in ls_tree(tip, "results", gd=self.gd()) if "/" in e[4]}
        jobs = {}
        for e in ls_tree(tip, "jobs", gd=self.gd()):
            if "/" in e[4]:
                jobs.setdefault(e[4].split("/")[0], []).append(e)
        cancels = {jid for jid, ents in jobs.items() if any(e[4] == f"{jid}/cancel" for e in ents)}
        for jid, (status, job) in self.inbox_jobs().items():
            if status in ("queued", "running") and cancel_folders(jid, job) & cancels:
                if not os.path.exists(_br().cancel_path(jid)):
                    open(_br().cancel_path(jid), "w").write("inbox")
                    _br().note(f"inbox: cancel {jid} asked in the branch")
        for jid, ents in sorted(jobs.items()):
            if jid in st["seen"] or jid in done:
                continue
            if not any(e[4] == f"{jid}/job.json" for e in ents):
                continue                      # only a cancel (a repeat's, jobs/ID-rN/cancel): not a job
            if not _br().ID_RE.match(jid):
                _br().note(f"inbox: skipped jobs/{jid}: not a job id")
                st["seen"][jid] = "skipped"
                continue
            if jid in _br().known_ids():      # a local job has the id: answer in the branch only
                st.setdefault("direct", {})[jid] = {
                    "id": jid, "status": "refused", "reason": f"id {jid} is taken on hamlet (pick a new id)",
                    "inbox": {"branch": BRANCH, "commit": tip, "path": f"jobs/{jid}"}}
                st["seen"][jid] = "refused"
                continue
            self.save(st)
            st["seen"][jid] = self.pickup(tip, jid, [(m, t, s, z, n[len(jid) + 1:]) for m, t, s, z, n in ents])
        self.save(st)

    def pickup(self, tip, jid, ents):
        br = _br()
        meta = {"branch": BRANCH, "commit": tip, "path": f"jobs/{jid}"}
        base = {"id": jid, "who": "?", "inbox": meta}
        try:
            if len(ents) > MAX_FILES:
                raise InboxError(f"{len(ents)} files in the job's folder (at most {MAX_FILES})")
            total = 0
            for mode, typ, sha, size, name in ents:
                if typ != "blob" or mode not in ("100644", "100755"):
                    raise InboxError(f"{name}: plain files only (no links or submodules)")
                if not safe_name(name):
                    raise InboxError(f"{name}: not a plain relative name")
                if size > MAX_FILE:
                    raise InboxError(f"{name}: {size} bytes (at most {MAX_FILE})")
                total += size
            if total > MAX_JOB:
                raise InboxError(f"the job's files are {total} bytes (at most {MAX_JOB})")
            jent = [e for e in ents if e[4] == "job.json"]
            if not jent:
                raise InboxError("no job.json")
            try:
                job = json.loads(blob(jent[0][2], gd=self.gd()))
            except ValueError as e:
                raise InboxError(f"job.json: {e}")
            if isinstance(job, dict) and br.WHO_RE.match(str(job.get("who", ""))):
                base["who"] = job["who"]
            probs = remote_rules(job, jid)
            if probs:
                return self.refuse(base, probs)
            stage = os.path.join(br.work(), "runs", "inbox", jid)
            shutil.rmtree(stage, ignore_errors=True)
            for mode, typ, sha, size, name in ents:
                if name in ("job.json", "cancel"):
                    continue
                dst = os.path.join(stage, name)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                with open(dst, "wb") as f:
                    f.write(blob(sha, gd=self.gd()))
            os.makedirs(stage, exist_ok=True)
            main = self.tip("main")
            tc = job.get("tools_commit")
            if tc:
                full = rev(tc, gd=self.gd())
                if not full or git("merge-base", "--is-ancestor", full, main, gd=self.gd(), check=False).returncode:
                    return self.refuse(base, [f"tools_commit {tc}: not a commit on main (the tools run from main)"])
                tc = full
            else:
                tc = main
            if job.get("branch_tools_commit"):
                syn, meta["branch_tools"] = self.branch_tools(tc, job["branch_tools_commit"])
                co = self.worktree(syn, "tools")
            else:
                co = self.worktree(tc, "inbox")
            src = None
            if job.get("sources_commit"):
                sc = rev(job["sources_commit"], gd=self.gd())
                if not sc or not out("for-each-ref", "--contains", sc, "refs/heads", gd=self.gd()):
                    return self.refuse(base, [f"sources_commit {job['sources_commit']}: not on any pushed branch"])
                src = self.worktree(sc, "src")
                probs = []
                for s in job["steps"]:
                    mod = module_rel(br, s)
                    if mod:
                        if os.path.isfile(os.path.join(src, *mod)):
                            probs += scan_sources(src, os.path.join(*mod))
                        else:
                            probs.append(f"sources_commit has no {'/'.join(mod)}")
                if probs:
                    return self.refuse(base, probs)
            for ks in job["steps"]:
                if isinstance(ks, dict) and ks.get("do") in CI_STEPS and "ci_artifact" in ks:
                    def pushed(c):
                        full = rev(c, gd=self.gd())
                        return bool(full and out("for-each-ref", "--contains", full, "refs/heads", gd=self.gd()))
                    field = CI_STEPS[ks["do"]][0]
                    ks[field], sha, seen = ci_bundle(stage, ks, pushed)
                    ks["manifest_sha256" if ks["do"] == "k6.install" else "sha256"] = sha
                    ks.pop("ci_artifact", None)
                    ks.pop("fetch", None)
                    meta.setdefault("ci", []).append(seen)
                    br.note(f"inbox: {jid}: {seen['name']} is artifact {seen['artifact']} of run {seen['run']}"
                            f" ({seen['branch']} {seen['commit'][:12]}), digest {seen['digest']}")
            sotto = self.sotto_worktree(job["sotto_commit"]) if job.get("sotto_commit") else None
            rd = br.run_dir(jid)
            os.makedirs(rd, exist_ok=True)
            j = materialize(job, stage, rd, co, src, meta, sotto)
            probs = br.submit(j)
            if probs:
                return self.refuse(base, probs)
            bt = meta.get("branch_tools")
            br.note(f"inbox: queued {jid} by {base['who']} (tools {tc[:12]}" +
                    (f" with {len(bt['files'])} of branch commit {bt['commit'][:12]}: "
                     f"{', '.join(f['path'] for f in bt['files'])}" if bt else "") +
                    (f", sources {src[-12:]})" if src else ")"))
            return "queued"
        except (InboxError, OSError, subprocess.TimeoutExpired) as e:
            return self.refuse(base, [str(e)])

    def refuse(self, base, probs):
        _br().finish(base, {"id": base["id"], "status": "refused", "reason": "; ".join(probs),
                            "problems": probs, "inbox": base["inbox"]}, "refused")
        return "refused"

    # results
    def inbox_jobs(self):
        """{id: (status, job)} for every inbox job the runner knows locally"""
        br = _br()
        found = {}
        r = br.get_json(br.qdir("running.json"))
        if r and (r.get("job") or {}).get("inbox"):
            found[r["id"]] = ("running", r["job"])
        for j in br.waiting():
            if j.get("inbox"):
                found.setdefault(j["id"], ("queued", j))
        horizon = self.now() - 3 * 86400
        for d in FINAL:
            for f in os.listdir(br.qdir(d)):
                p = os.path.join(br.qdir(d), f)
                if f.endswith(".json") and os.path.getmtime(p) > horizon:
                    j = br.get_json(p)
                    if j and j.get("inbox"):
                        found.setdefault(j["id"], (d, j))
        return found

    def result_files(self, jid, status, job):
        """[(path in the branch, bytes)] for results/ID"""
        br = _br()
        rd = br.run_dir(jid)
        res = br.get_json(os.path.join(rd, "result.json")) if status in FINAL else None
        if res is None:
            res = dict(job.get("result") or {}, id=jid, status=status)
        if status == "queued":
            res["queued"] = job.get("submitted")
        if status == "running":
            res["since"] = (br.get_json(br.qdir("running.json")) or {}).get("since")
        res["inbox"] = job.get("inbox")
        arm = br.get_json(os.path.join(rd, "arm.json")) if status != "queued" else None
        if arm:
            res["arm"] = arm
        res["runner_commit"] = installed_commit(br)
        res["updated"] = utcnow()
        files = [(f"results/{jid}/result.json", (json.dumps(res, indent=1) + "\n").encode())]
        lp = os.path.join(rd, "runner.log")
        if os.path.exists(lp) and status != "queued":
            data = open(lp, "rb").read()
            if len(data) > LOG_MAX:
                data = b"(the log's first %d bytes are on hamlet)\n" % (len(data) - LOG_MAX) + data[-LOG_MAX:]
            files.append((f"results/{jid}/runner.log", data))
        if status in FINAL and os.path.isdir(rd):
            listing, budget, abudget = [], RETURN_JOB_MAX, RETURN_AUDIO_JOB_MAX
            allf = []
            for dp, _, fs in os.walk(rd):
                for f in fs:
                    p = os.path.join(dp, f)
                    rel = os.path.relpath(p, rd)
                    if rel in ("result.json", "runner.log") or os.path.islink(p):
                        continue
                    allf.append((os.path.getsize(p), rel, p))
            for size, rel, p in sorted(allf):
                kept = return_why(rel, size, budget, abudget)
                back = kept is None
                h = hashlib.sha256()
                with open(p, "rb") as fh:
                    for b in iter(lambda: fh.read(1 << 20), b""):
                        h.update(b)
                e = {"name": rel, "bytes": size, "sha256": h.hexdigest(), "returned": back, "hamlet": p}
                if kept:
                    e["kept"] = kept
                listing.append(e)
                if back:
                    if is_audio_return(rel):
                        abudget -= size
                    else:
                        budget -= size
                    files.append((f"results/{jid}/files/{rel}", open(p, "rb").read()))
            files.append((f"results/{jid}/files.json", (json.dumps(listing, indent=1) + "\n").encode()))
        return files

    def status_doc(self):
        br = _br()
        r = br.get_json(br.qdir("running.json"))
        return {"runner_commit": installed_commit(br), "inbox": self.enabled(), "autoupdate": self.autoupdate(),
                "paused": open(br.qdir("PAUSE")).read().strip() if os.path.exists(br.qdir("PAUSE")) else None,
                "ic7100_held": open(br.hold_path()).read().strip() if os.path.exists(br.hold_path()) else None,
                "running": {"id": r["id"], "who": r["who"], "since": r["since"]} if r else None,
                "waiting": [{"id": j["id"], "who": j["who"], "not_before": j.get("not_before")}
                            for j in br.waiting()],
                "last_poll": self.last_poll, "error": self.error, "update": self.update_note,
                "battery": br.bb.last() if getattr(br, "bb", None) else None,
                "saver": br.saver_status() if hasattr(br, "saver_status") else None,
                "resident": br.resident_status() if hasattr(br, "resident_status") else None,
                "k6_resident": br.k6_resident_status() if hasattr(br, "k6_resident_status") else None}

    def sync(self, force_status=False):
        """push results/ID for every inbox job whose status changed, and status.json when it changed
        (or hourly); one commit, retried on a race with a thread's push"""
        st = self.state()
        changed = {jid: v for jid, v in self.inbox_jobs().items() if st["pushed"].get(jid) != push_key(jid, v[0])}
        direct = st.get("direct") or {}
        sd = self.status_doc()
        same = {k: v for k, v in sd.items() if k != "last_poll"}
        due = force_status or same != self.last_status or self.now() - self.last_status_push > HEARTBEAT_S
        if not changed and not direct and not due:
            return False
        files = []
        for jid, (status, job) in changed.items():
            files += self.result_files(jid, status, job)
        for jid, res in direct.items():
            files.append((f"results/{jid}/result.json", (json.dumps(dict(res, updated=utcnow()), indent=1) + "\n").encode()))
            changed[jid] = (res["status"], None)
        files.append(("status.json", (json.dumps(dict(sd, updated=utcnow()), indent=1) + "\n").encode()))
        what = ", ".join(f"{j} {v[0]}" for j, v in sorted(changed.items())) or "status"
        self.commit_push(files, [f"results/{j}" for j in changed], f"bench runner: {what}")
        for jid, (status, _) in changed.items():
            st["pushed"][jid] = push_key(jid, status)
        st["direct"] = {}
        self.save(st)
        self.last_status, self.last_status_push = same, self.now()
        return True

    def commit_push(self, files, replace_dirs, msg, tries=4):
        gd = self.gd()
        for attempt in range(tries):
            if attempt:
                time.sleep(2 * attempt)
                self.fetch()
            tip = self.tip()
            with tempfile.TemporaryDirectory() as td:
                env = {"GIT_INDEX_FILE": os.path.join(td, "index")}
                git("read-tree", tip, gd=gd, env=env)
                gone = []
                for d in replace_dirs:      # a bare repo has no work tree: mode 0 lines drop entries
                    gone += [o for o in out("ls-files", "-z", "--", d + "/", gd=gd, env=env).split("\0") if o]
                if gone:
                    git("update-index", "--index-info", gd=gd, env=env,
                        data="".join(f"0 {'0' * 40}\t{o}\n" for o in gone).encode())
                for path, data in files:
                    sha = out("hash-object", "-w", "--stdin", gd=gd, data=data)
                    git("update-index", "--add", "--cacheinfo", f"100644,{sha},{path}", gd=gd, env=env)
                tree = out("write-tree", gd=gd, env=env)
            if tree == out("rev-parse", tip + "^{tree}", gd=gd):
                return tip
            c = out(*IDENT, "commit-tree", tree, "-p", tip, "-m", msg, gd=gd)
            r = git("push", "--quiet", "origin", f"{c}:refs/heads/{BRANCH}", gd=gd, check=False, timeout=90)
            if r.returncode == 0:
                git("update-ref", f"refs/heads/{BRANCH}", c, gd=gd)
                return c
            err = r.stderr.decode(errors="replace").strip()
            if "rejected" not in err and "fetch first" not in err and "non-fast-forward" not in err:
                raise InboxError(f"push: {err[:300]}")
        raise InboxError(f"push: still racing after {tries} tries")

    # the serve loop's hooks
    def started(self, job):
        """a job starts: push its running status (an inbox job's), and watch the branch while it runs:
        its cancel every CANCEL_POLL_S, new jobs every PICKUP_RUNNING_S (queued now, run after it)"""
        if not self.enabled():
            return
        folders = cancel_folders(job["id"], job) if job.get("inbox") else set()
        if job.get("inbox"):
            with self.lock:
                try:
                    if not self.backing_off():
                        self.sync()
                except (InboxError, OSError, subprocess.TimeoutExpired) as e:
                    self.fail(e)
        self.cancel_watch = threading.Event()
        threading.Thread(target=self.watch_running, args=(job["id"], self.cancel_watch, folders),
                         daemon=True).start()

    def finished(self):
        if self.cancel_watch:
            self.cancel_watch.set()
            self.cancel_watch = None

    def watch_running(self, jid, stop, folders=()):
        next_pickup = self.now() + PICKUP_RUNNING_S
        next_cancel = self.now() + CANCEL_POLL_S
        while not stop.wait(min(ARM_POLL_S, CANCEL_POLL_S)):
            if not self.lock.acquire(blocking=False):
                continue
            try:
                if folders and self.now() >= next_cancel:
                    next_cancel = self.now() + CANCEL_POLL_S
                    if self.cancel_asked(jid, folders):
                        folders = ()              # asked once; new jobs are still picked up
                if self.now() >= next_pickup:
                    next_pickup = self.now() + PICKUP_RUNNING_S
                    self.pickup_running()
                elif self.arm_changed(jid):
                    self.arm_push()
            finally:
                self.lock.release()

    def arm_changed(self, jid):
        """an armed module said ready, go or no (the runner's arm.json): not yet pushed"""
        st = self.state()
        return st["pushed"].get(jid, "").startswith("running") and st["pushed"][jid] != push_key(jid, "running")

    def arm_push(self):
        if self.backing_off() or not self.enabled():
            return
        try:
            self.sync()
        except (InboxError, OSError, ValueError, subprocess.TimeoutExpired) as e:
            self.fail(e)

    def cancel_asked(self, jid, folders):
        """jobs/F/cancel in the branch for one of the running job's folders: ask the runner to stop it"""
        try:
            git("fetch", "--quiet", "origin", f"+refs/heads/{BRANCH}:refs/heads/{BRANCH}", gd=self.gd(),
                timeout=120)
            if any(git("cat-file", "-e", f"refs/heads/{BRANCH}:jobs/{f}/cancel", gd=self.gd(),
                       check=False).returncode == 0 for f in sorted(folders)):
                open(_br().cancel_path(jid), "w").write("inbox")
                _br().note(f"inbox: cancel {jid} asked in the branch")
                return True
        except (InboxError, OSError, subprocess.TimeoutExpired):
            pass
        return False

    def pickup_running(self):
        """while a job runs: queue (or refuse) new inbox jobs and push their status, so a thread sees
        "queued" within minutes; they run after the running job, one at a time as always. No pruning
        and no self-update here: those wait for the serve loop between jobs"""
        if self.backing_off() or not self.enabled():
            return
        try:
            self.poll()
            self.error = None
            self.backoff = POLL_S
            self.next_poll = self.now() + POLL_S
            self.sync()
        except (InboxError, OSError, ValueError, subprocess.TimeoutExpired) as e:
            self.fail(e)

    def backing_off(self):
        """after a network error, no git until the next poll is due (a local job mustn't wait on it)"""
        return self.error is not None and self.now() < self.next_poll

    def fail(self, e):
        self.error = f"{utcnow()} {type(e).__name__}: {e}"[:400]
        _br().note(f"inbox: {self.error}")
        self.backoff = min(POLL_MAX_S, self.backoff * 2)
        self.next_poll = self.now() + self.backoff

    def tick(self, idle=True):
        """between jobs: poll the branch when due, push changed results, update the runner if a newer
        main passes its selftest. Never raises: the runner outlives the network"""
        if not self.enabled():
            return None
        _br().ensure_dirs()
        with self.lock:
            return self._tick(idle)

    def _tick(self, idle):
        try:
            if self.now() >= self.next_poll:
                self.poll()
                self.prune_worktrees()
                self.error = None
                self.backoff = POLL_S
                self.next_poll = self.now() + POLL_S
            if os.path.isdir(self.gd()) and not self.backing_off():
                self.sync()
            if idle and self.now() >= self.next_update and self.autoupdate():
                self.next_update = self.now() + UPDATE_EVERY_S
                return self.maybe_update()
        except (InboxError, OSError, ValueError, subprocess.TimeoutExpired) as e:
            self.fail(e)
        return None

    # keeping the runner on main
    def maybe_update(self, run=subprocess.run):
        """when nothing waits, install main if the runner's files changed and main's selftest passes.
        Returns "exec" (the caller re-executes the new runner), "restart" (exit so systemd restarts
        it on a new unit) or None"""
        br = _br()
        br.ensure_dirs()
        if os.path.exists(br.qdir("PAUSE")) or br.get_json(br.qdir("running.json")):
            return None
        if any(not j.get("not_before") or br.parse_utc(j["not_before"]) <= self.now() + 120 for j in br.waiting()):
            return None
        if any(p.poll() is None for p in br.BACKGROUND):
            return None
        main = self.tip("main")
        st = self.state()
        if not main or main == installed_commit(br) or main == st.get("update_failed"):
            return None
        binp = os.path.join(br.work(), "bin")
        changed = []
        for f in RUNNER_FILES:
            r = git("cat-file", "blob", f"{main}:tools/{f}", gd=self.gd(), check=False)
            have = open(os.path.join(binp, f), "rb").read() if os.path.exists(os.path.join(binp, f)) else None
            if r.returncode == 0 and r.stdout != have:
                changed.append(f)
        if not changed:
            write_installed(br, main, "unchanged runner files")
            return None
        wt = self.worktree(main, "inbox")
        env = dict(os.environ, BLOWFANG_WORK=br.work())
        t = run([sys.executable, os.path.join(wt, "tools", "bench_runner.py"), "selftest", "--checkout", wt],
                cwd=wt, env=env, capture_output=True, text=True, timeout=600)
        lines = (t.stdout or "").strip().splitlines()
        if t.returncode or not lines or lines[-1].strip() != "PASS":
            st["update_failed"] = main
            self.save(st)
            fails = [ln for ln in lines if ln.startswith("FAIL")][:5]
            self.update_note = f"{utcnow()} main {main[:12]} not installed: selftest " + ("; ".join(fails) or
                                                                                         f"exit {t.returncode}")
            br.note("self-update: " + self.update_note)
            return None
        prev = os.path.join(binp, "previous")
        os.makedirs(prev, exist_ok=True)
        for f in RUNNER_FILES:
            if os.path.exists(os.path.join(binp, f)):
                shutil.copy2(os.path.join(binp, f), os.path.join(prev, f))
        unit = os.path.expanduser("~/.config/systemd/user/blowfang-bench-runner.service")
        before = open(unit).read() if os.path.exists(unit) else None
        argv = [sys.executable, os.path.join(wt, "tools", "bench_runner.py"), "install"] + (["--unit"] if before else [])
        i = run(argv, cwd=wt, env=env, capture_output=True, text=True, timeout=120)
        if i.returncode:
            for f in os.listdir(prev):
                shutil.copy2(os.path.join(prev, f), os.path.join(binp, f))
            st["update_failed"] = main
            self.save(st)
            self.update_note = f"{utcnow()} main {main[:12]} install failed: {(i.stderr or i.stdout)[-200:]}"
            br.note("self-update: " + self.update_note)
            return None
        write_installed(br, main, f"self-update from {installed_commit(br) or '?'}: {', '.join(changed)}")
        self.update_note = f"{utcnow()} installed main {main[:12]} ({', '.join(changed)}); selftest PASS"
        br.note("self-update: " + self.update_note)
        try:
            self.sync(force_status=True)
        except (InboxError, OSError, subprocess.TimeoutExpired) as e:
            self.fail(e)
        after = open(unit).read() if os.path.exists(unit) else None
        if before is not None and after != before:
            run(["systemctl", "--user", "daemon-reload"], capture_output=True, timeout=60)
            return "restart"
        return "exec"


def cancel_folders(jid, job):
    """the jobs/ folders whose cancel stops this job: its own, and for a repeat (ID-rN) the folder it
    was pushed in, which stops the whole series"""
    out = {jid}
    p = ((job or {}).get("inbox") or {}).get("path", "")
    if p.startswith("jobs/"):
        out.add(p[len("jobs/"):])
    return out


def module_rel(br, step):
    """the checkout-relative module a UV-380, UV-21 or mod.run step builds, or None"""
    do, args = step.get("do"), step.get("args") or []
    if do == "uv380.send":
        return br.UV380_SEND_MODULE
    if do == "uv380.m17" and len(args) == 1 and args[0] in br.UV380_M17_PLANS:
        return br.uv380_m17_module(args[0])
    if do == "uv380.ysf" and len(args) == 1 and args[0] in getattr(br, "UV380_YSF_PLANS", ()):
        return br.uv380_ysf_module(args[0])
    if do == "uv380.voice" and len(args) == 1 and args[0] in br.UV380_VOICE_PLANS:
        return br.uv380_voice_module(args[0])
    if (do == "uv380.sotto" and 1 <= len(args) <= 2 and args[0] in getattr(br, "UV380_SOTTO_AIRS", ())
            and args[1:] in ([], ["dry"])):
        return br.uv380_sotto_module(args)
    if do == "uv380.rx" and len(args) == 1 and args[0] in getattr(br, "UV380_RX_PLANS", {}):
        return br.uv380_rx_module(args[0])
    if do == "uv21.mod" and args and isinstance(args[0], str) and getattr(br, "UV21_MOD_RE", None) \
            and br.UV21_MOD_RE.match(args[0]):
        return br.uv21_module(args[0])
    if do in ("mod.run", "mod.air") and step.get("radio") in getattr(br, "MOD_RUN_DIRS", {}) and args \
            and isinstance(args[0], str) and br.UV21_MOD_RE.match(args[0]):
        return br.mod_run_module(step)
    return None


def materialize(job, stage, rd, co, src, meta, sotto=None):
    """the job as the runner runs it: job:NAME -> the staged file, run:NAME -> the run folder,
    done:JOB/NAME -> an earlier job's run folder (a decode's input), the checkout, sources and
    sotto worktrees, and where it came from"""
    j = copy.deepcopy(job)

    def fix(v):
        if not isinstance(v, str):
            return v
        pre, x = "", v
        if v.startswith("--") and "=" in v:
            pre, x = v.split("=", 1)
            pre += "="
        for pfx, base in (("job:", stage), ("run:", rd), ("done:", os.path.dirname(rd))):
            if x.startswith(pfx):
                return pre + os.path.join(base, x[len(pfx):])
        return v

    for s in j["steps"]:
        for f in PATH_FIELDS:
            if f in s:
                s[f] = fix(s[f])
        if isinstance(s.get("args"), list):
            s["args"] = [fix(a) for a in s["args"]]
    j.pop("tools_commit", None)
    j.pop("branch_tools_commit", None)
    j.pop("sources_commit", None)
    j.pop("sotto_commit", None)
    j["checkout"] = co
    if src:
        j["sources"] = src
    if sotto:
        j["sotto"] = sotto
    j["inbox"] = meta
    return j


def installed_path(br):
    return os.path.join(br.work(), "bin", ".installed.json")


def push_key(jid, status):
    """what was pushed for a job: its status, and a running job's armed phase (arm.json: arming,
    armed, go, no, expired), so each phase goes out once, as soon as it changes"""
    if status != "running":
        return status
    a = _br().get_json(os.path.join(_br().run_dir(jid), "arm.json"))
    return "running/" + a["phase"] if a and a.get("phase") else "running"


def installed_commit(br):
    return (br.get_json(installed_path(br)) or {}).get("commit")


def write_installed(br, commit, why):
    br.put_json(installed_path(br), {"commit": commit, "at": utcnow(), "why": why})


# ---- a thread's side ----

def repo_root():
    r = git("rev-parse", "--show-toplevel", check=False)
    if r.returncode:
        raise SystemExit("run this inside a blowfang checkout")
    return r.stdout.decode().strip()


def fetch_branch(cwd):
    r = git("fetch", "--quiet", "origin", f"+refs/heads/{BRANCH}:refs/remotes/origin/{BRANCH}", cwd=cwd, check=False)
    if r.returncode:
        raise SystemExit(f"can't fetch {BRANCH}: {r.stderr.decode(errors='replace').strip()}")
    return rev(f"refs/remotes/origin/{BRANCH}", cwd=cwd)


def cmd_submit(a):
    job = json.load(open(a.job))
    here = os.path.dirname(os.path.abspath(a.job))
    files = {}
    fetched = {s[CI_STEPS[s["do"]][0]][4:] for s in job.get("steps") or []
               if isinstance(s, dict) and s.get("do") in CI_STEPS and s.get("fetch") is True
               and isinstance(s.get(CI_STEPS[s["do"]][0]), str)}
    for pfx, n in job_refs(job):
        if pfx == "job:" and safe_name(n) and n not in fetched:     # (a fetched zip: hamlet downloads it)
            p = os.path.join(a.dir or here, n)
            if not os.path.isfile(p):
                raise SystemExit(f"job:{n}: no file {p}")
            files[n] = p
    for s in job.get("steps") or []:                 # the sha256 of a job: module or image, when missing
        if isinstance(s, dict) and s.get("do") in CI_STEPS:
            continue                                 # (a CI zip: the runner takes the sha256 from it)
        for f in ("module", "image"):
            v = s.get(f) if isinstance(s, dict) else None
            if isinstance(v, str) and v.startswith("job:") and v[4:] in files and not s.get("sha256"):
                s["sha256"] = hashlib.sha256(open(files[v[4:]], "rb").read()).hexdigest()
    probs = lint(job)
    total = sum(os.path.getsize(p) for p in files.values())
    if len(files) + 1 > MAX_FILES or total > MAX_JOB or any(os.path.getsize(p) > MAX_FILE for p in files.values()):
        probs.append(f"files: at most {MAX_FILES}, {MAX_FILE >> 20} MB each, {MAX_JOB >> 20} MB in all")
    for p in probs:
        print("REFUSED:", p)
    if probs:
        return 2
    if a.dry_run:
        print(json.dumps(job, indent=1))
        return 0
    root = repo_root()
    jid = job["id"]
    with tempfile.TemporaryDirectory() as td:
        wt = os.path.join(td, "inbox")
        for attempt in range(5):
            tip = fetch_branch(root)
            if tip is None:
                raise SystemExit(f"no {BRANCH} branch yet: the runner's inbox isn't set up")
            if ls_tree(tip, f"jobs/{jid}", cwd=root) or ls_tree(tip, f"results/{jid}", cwd=root):
                raise SystemExit(f"id {jid} is taken in the inbox: pick a new id")
            if os.path.isdir(wt):
                git("worktree", "remove", "--force", wt, cwd=root, check=False)
            git("worktree", "add", "--detach", "--quiet", wt, tip, cwd=root)
            try:
                d = os.path.join(wt, "jobs", jid)
                os.makedirs(d)
                with open(os.path.join(d, "job.json"), "w") as f:
                    json.dump(job, f, indent=1)
                    f.write("\n")
                for n, p in files.items():
                    os.makedirs(os.path.dirname(os.path.join(d, n)), exist_ok=True)
                    shutil.copyfile(p, os.path.join(d, n))
                git("add", "jobs/" + jid, cwd=wt)
                git("commit", "--quiet", "-m", f"bench job {jid} by {job['who']}", cwd=wt)
                r = git("push", "--quiet", "origin", f"HEAD:refs/heads/{BRANCH}", cwd=wt, check=False)
                if r.returncode == 0:
                    print(f"queued {jid} in {BRANCH}: the runner picks it up within a minute or two;"
                          f" python3 tools/bench_inbox.py show {jid}")
                    return 0
                err = r.stderr.decode(errors="replace").strip()
            finally:
                git("worktree", "remove", "--force", wt, cwd=root, check=False)
            print(f"push refused ({err.splitlines()[-1] if err else '?'}), retrying", file=sys.stderr)
            time.sleep(2 * (attempt + 1))
    raise SystemExit("push kept failing")


def show_text(root, tip, jid, lines=40):
    try:
        res = json.loads(git("show", f"{tip}:results/{jid}/result.json", cwd=root).stdout)
    except InboxError:
        if ls_tree(tip, f"jobs/{jid}", cwd=root):
            return None, f"{jid}: in the inbox, not picked up yet (the runner fetches every minute while idle)"
        return None, f"no job {jid} in the inbox"
    txt = [json.dumps(res, indent=1)]
    r = git("show", f"{tip}:results/{jid}/files.json", cwd=root, check=False)
    if r.returncode == 0:
        for f in json.loads(r.stdout):
            txt.append(f"  {'back' if f['returned'] else 'hamlet'}  {f['bytes']:>11}  {f['name']}"
                       + (f"  ({f['kept']})" if f.get("kept") else ""))
    r = git("show", f"{tip}:results/{jid}/runner.log", cwd=root, check=False)
    if r.returncode == 0:
        txt.append(f"--- runner.log (last {lines} lines)")
        txt.append("".join(r.stdout.decode(errors="replace").splitlines(True)[-lines:]).rstrip())
    return res, "\n".join(txt)


def cmd_show(a):
    root = repo_root()
    end = time.monotonic() + 60 * a.wait
    while True:
        res, txt = show_text(root, fetch_branch(root), a.id, a.lines)
        if not a.wait or (res and res.get("status") in FINAL) or time.monotonic() > end:
            print(txt)
            return 0 if res else 1
        time.sleep(30)


ARM_ORDER = ("queued", "arming", "armed", "go", "no", "expired", "failed", "done")


def arm_when(utc):
    """"2026-12-14T16:20:05Z" -> "8:20:05 AM PT (16:20:05Z)": a thread quotes it to Jeff as is"""
    t = datetime.datetime.strptime(utc, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc)
    try:
        from zoneinfo import ZoneInfo
        la = t.astimezone(ZoneInfo("America/Los_Angeles"))
        return f"{la:%I:%M:%S %p}".lstrip("0") + f" PT ({t:%H:%M:%S}Z)"
    except Exception:                    # no tz database: UTC alone
        return f"{t:%H:%M:%S}Z"


def arm_text(res):
    """(phase, the lines a thread reads) from a result.json"""
    if not res:
        return "queued", ["not picked up yet"]
    a = res.get("arm")
    st = res.get("status")
    if not a:
        return ("queued" if st == "queued" else "done" if st in FINAL else "arming"), [
            f"{res.get('id')}: {st}, no ARM line from the radio yet"]
    out = [f"{res.get('id')}: {st}, {a.get('name', '?')} {a['phase']}"]
    if a.get("armed_utc"):
        how = a.get("how") or (f"go = key {a.get('go_key')}"
                               + (f" or DTMF {a['dtmf']}" if a.get("dtmf") not in (None, "-1") else ""))
        if a.get("cue") == "1":
            how += "; the radio sends its cue (AG7EW) and the Pluto starts on it"
        out.append(f"  armed  {arm_when(a['armed_utc'])}: {how}")
    if a.get("go_utc"):
        out.append(f"  go     {arm_when(a['go_utc'])} by {a.get('via')}"
                   + (f" after {a['waited_s']} s armed" if a.get("waited_s") else ""))
    if a.get("next"):
        out.append(f"  next   {a['next']['do']} started {a.get('go_to_next_s', '?')} s after the go")
    for k in ("no_utc", "expired_utc", "failed_utc"):
        if a.get(k):
            out.append(f"  {k[:-4]:6} {arm_when(a[k])}" + (f" ({a['via']})" if k == "no_utc" else "")
                       + ": nothing of the test was sent")
    phase = a["phase"] if st not in FINAL or a["phase"] in ("no", "expired", "failed") else "done"
    return phase, out


def cmd_arm(a):
    root = repo_root()
    end = time.monotonic() + 60 * a.wait
    since = a.since
    while True:
        res, _ = show_text(root, fetch_branch(root), a.id, 0)
        phase, lines = arm_text(res)
        want_past = since or ("arming" if phase in ("queued", "arming") else "armed")
        done = ARM_ORDER.index(phase) > ARM_ORDER.index(want_past) if phase in ARM_ORDER else True
        if not a.wait or done or time.monotonic() > end:
            print("\n".join(lines))
            return 0 if res else 1
        time.sleep(10)


def cmd_get(a):
    root = repo_root()
    tip = fetch_branch(root)
    os.makedirs(a.dest, exist_ok=True)
    n = 0
    for mode, typ, sha, size, name in ls_tree(tip, f"results/{a.id}", cwd=root):
        if typ == "blob" and safe_name(name):
            p = os.path.join(a.dest, name)
            os.makedirs(os.path.dirname(p), exist_ok=True)
            open(p, "wb").write(blob(sha, cwd=root))
            n += 1
    print(f"{n} files from results/{a.id} into {a.dest}")
    return 0 if n else 1


def cmd_status(a):
    root = repo_root()
    tip = fetch_branch(root)
    r = git("show", f"{tip}:status.json", cwd=root, check=False)
    print(r.stdout.decode() if r.returncode == 0 else "no status.json yet: the runner hasn't written to the inbox")
    rows = []
    for mode, typ, sha, size, name in ls_tree(tip, "results", cwd=root):
        if name.endswith("/result.json"):
            try:
                res = json.loads(blob(sha, cwd=root))
            except ValueError:
                continue
            rows.append((res.get("updated", ""), name.split("/")[0], res.get("status"), res.get("reason", "")))
    for u, jid, s, why in sorted(rows)[-a.last:]:
        print(f"{u}  {s:9s} {jid}" + (f": {why[:120]}" if why else ""))
    return 0


def cmd_cancel(a):
    root = repo_root()
    with tempfile.TemporaryDirectory() as td:
        wt = os.path.join(td, "inbox")
        for attempt in range(5):
            tip = fetch_branch(root)
            if not ls_tree(tip, f"jobs/{a.id}", cwd=root) and not ls_tree(tip, f"results/{a.id}", cwd=root):
                raise SystemExit(f"no job {a.id} in the inbox")   # a repeat (ID-rN) has only results/ID-rN
            git("worktree", "add", "--detach", "--quiet", wt, tip, cwd=root)
            try:
                os.makedirs(os.path.join(wt, "jobs", a.id), exist_ok=True)
                open(os.path.join(wt, "jobs", a.id, "cancel"), "w").write(f"{utcnow()}\n")
                git("add", f"jobs/{a.id}/cancel", cwd=wt)
                git("commit", "--quiet", "-m", f"bench job {a.id}: cancel", cwd=wt)
                if git("push", "--quiet", "origin", f"HEAD:refs/heads/{BRANCH}", cwd=wt, check=False).returncode == 0:
                    print(f"asked: the runner drops {a.id} if it waits, or stops it within about a minute")
                    return 0
            finally:
                git("worktree", "remove", "--force", wt, cwd=root, check=False)
            time.sleep(2 * (attempt + 1))
    raise SystemExit("push kept failing")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    s = sub.add_parser("submit")
    s.add_argument("job")
    s.add_argument("--dir", help="where the job:NAME files are (default: beside JOB.json)")
    s.add_argument("--dry-run", action="store_true", help="lint and print the job, push nothing")
    s.set_defaults(fn=cmd_submit)
    s = sub.add_parser("show")
    s.add_argument("id")
    s.add_argument("--lines", type=int, default=40)
    s.add_argument("--wait", type=float, default=0, help="minutes to wait for a final status (0)")
    s.set_defaults(fn=cmd_show)
    s = sub.add_parser("get")
    s.add_argument("id")
    s.add_argument("dest")
    s.set_defaults(fn=cmd_get)
    s = sub.add_parser("status")
    s.add_argument("--last", type=int, default=15)
    s.set_defaults(fn=cmd_status)
    s = sub.add_parser("arm")
    s.add_argument("id")
    s.add_argument("--wait", type=float, default=0, help="minutes to wait for the next phase (0: print now)")
    s.add_argument("--since", choices=ARM_ORDER, help="wait until past this phase (default: armed, once armed the go)")
    s.set_defaults(fn=cmd_arm)
    s = sub.add_parser("cancel")
    s.add_argument("id")
    s.set_defaults(fn=cmd_cancel)
    a = ap.parse_args(argv)
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
