#!/usr/bin/env python3
"""The hamlet bench runner: one long-lived service that runs the threads' staged bench jobs under
Jeff's bench rules, so no thread needs Jeff's typed go for each flash or key-up (Jeff, 11-17).
docs/bench-runner.md has the job format and the rules.

  bench_runner.py submit JOB.json      check the job now, then queue it (exit 2 and the reasons when
                                       it breaks a rule; nothing is queued then)
  bench_runner.py check JOB.json       the same checks, no queueing
  bench_runner.py status               the runner, the running job, the queue, the last jobs
  bench_runner.py show ID              a job's result and the tail of its log
  bench_runner.py cancel ID [--by WHO] take a waiting job out, or stop the running one (SIGTERM:
                                       the keying tools unkey on it)
  bench_runner.py pause [WHY]          start no new job (the running one finishes); resume undoes it
  bench_runner.py hold-ic7100 [WHY]    Jeff uses the IC-7100 (HF, Ragtime): no IC-7100 step runs;
                                       free-ic7100 undoes it
  bench_runner.py serve                the runner itself (the blowfang-bench-runner user unit)
  bench_runner.py selftest             the rule checks against sample jobs, then this machine's
                                       setup (key, cable, rigctld, Pluto launcher, Aura)
  bench_runner.py install [--unit]     copy this file, bench_inbox.py, bench_battery.py, bench_jeff_ok.py and k6_bench.py into
                                       $BLOWFANG_WORK/bin; --unit also writes the user unit
  bench_runner.py inbox on|off         take jobs from cloud threads (the claude/bench-jobs branch,
                                       tools/bench_inbox.py) and push their results back (on)
  bench_runner.py autoupdate on|off    while idle, install main once main's own selftest passes (on)
  bench_runner.py rollback             put back the runner the last self-update replaced
  bench_runner.py saver [off]          the Mini's idle screensaver: what the last mini.saver step set,
                                       and whether ours runs; "off" switches it off and wakes it

A job is a JSON file: who (the thread, one word), a channel to claim, how long, a checkout, and
steps. Every step is one of a fixed set (STEP_TIMEOUT's keys, one a line here so that two
branches adding steps don't collide), turned into one command of the bench's own tools:
  k6.install
  k6.flash
  k6.update
  k6.upload
  pluto
  ic7100
  ic7100.tune
  ic7100.power0
  ic7100.af
  ic7100.tot
  ic7100.rec
  voice.take
  logger
  logger.stop
  wait
  arm
  uv380.flash
  uv380.cmd
  uv380.send
  uv380.m17
  uv380.ysf
  uv380.voice
  uv380.sotto
  uv380.air
  uv380.rx
  pluto.fw
  pluto.flash
  pluto.ble
  ble.kiss
  ble.kbd
  ble.bms
  bt.hf
  tnc.serve
  tnc.plain
  kplug.read
  kdh.identify
  kdh.probe
  kdh.dump
  kdh.flash
  kdh.console
  uv21.mod
  uv21.sotto
  uv21.tts
  mod.run
  mod.air
  sim.soapyfang
  serial.list
  serial.identify
  rt950.info
  rt950.read
  rt950.compare
  rt950.files
  rt950.flash
  rt950.listen
  rt950.keys
  mini.identify
  mini.diag
  mini.flash
  mini.stage
  mini.next
  mini.system
  mini.saver
  mini.resident
  k6.resident
  decode
  radio.identify
  esp32.identify
  esp32.console
  esp32.backup
  esp32.flash
There is no step that runs a script: a script could do anything, and the point is that the
runner checks everything before it keys. The checks, in code:

  - transmit only in 430.010-449.990 MHz, inside the job's claimed channel (100 kHz guard);
    receive (pluto rx) anywhere
  - every K6 image keyed with ~/.config/sotto/k6-mod.key (or k6_install keys it with that key);
    every module signed with it (k6_upload gets --key-file from the runner, never from the job)
  - nothing on the never-flash list (acd06ba, a1a86f9, 35e982f), and each staged file's sha256
    matches the job's, checked again right before it is used
  - the K6 cable only through k6_install / k6_update / a serial-hold logger / bench_kplug's
    read-only clone (kplug.read: a stock Baofeng on that cable, ident and "R" reads only, never a
    write) / uv21_kdh's bootloader handshake, dumper capture and app-area flash (kdh.probe,
    kdh.dump, kdh.flash: the UV-21 Pro, or with "radio": "uv32" the UV-32 on its own cable, the
    same bootloader with a 120 KB app area; the flash takes one staged image whose sha256 the job
    pins, region 1 only, and is a local submit only; a UV-32 flash also needs a kdh.identify step
    for the UV-32 before it in the job, whose result the tool checks: the radio says who it is, by
    our image's banner or the stock CPS ident and model reply, before anything is written; the one
    way round is "recovery": "why" for a radio stuck in its bootloader that was confirmed on that
    hub port before) / the bring-up image's console (kdh.console:
    its read-only commands only) / modem.uv21mod's RAM module upload to the port running SURF
    (uv21.mod: one of the checkout's radios/uv21/mod/*.c with checked -D numbers; the image's
    receive-only filter takes every register write a module makes); each radio on its own K-plug
    cable (the K6's, the UV-21's: state/cables.json, serial.identify), never a guessed tty; no job
    argument may name a /dev path
  - the RT-950 Pro's programming cable only through rt950_backup.py's info and read (rt950.info,
    rt950.read: the CPS handshake and reads, never a write opcode), its port found by the USB ids
    the job names among the /dev/serial/by-id ports, never the K6 cable (PL2303), the IC-7100, a
    ttyACM port (Pluto, UV-380) or a port another process has open; the backup itself stays in
    ~/blowfang-work/private/rt950, the run folder gets its manifest (hashes) only
  - rt950.compare opens no port: an earlier rt950.read's 64 KB against Stage A's Bluetooth read
    (or another rt950.read, "against"), region by region (counts and offsets only, and with
    --keys the session-key indexes that make a region agree, into the run folder)
  - rt950.files opens no port: the .BTF files in ~/blowfang-work/rt950/stock and ci-image, their
    sha256, and jm's firmware_upload.py verify on each stock one
  - rt950.flash (a local submit only, never the inbox): jm's firmware_upload.py upload of one
    .BTF from ~/blowfang-work/rt950/stock or ci-image whose sha256 the job pins, on the RT-950
    cable as above; a stock image must pass verify first, and the dump-only image (ci-image) only
    goes up while a stock .BTF that passes verify sits in stock/ (the way back). It needs a
    battery reading with volts under 30 min old that isn't LOW (SURF's "bat" line, read before
    the job or by rt950.listen while the radio still runs its image), unless the step says why it
    is a recovery ("recovery": "SURF won't boot"); the bootloader itself prints nothing
  - rt950.listen only listens: the RT-950 cable opened O_RDONLY for up to 10 min, SURF's lines
    (battery every 10 s, both chips' levels every 2 s) into the run folder; it may run in the
    background (a child process, bench_runner.py rt950-listen) so a Pluto send can come meanwhile
  - rt950.keys: the same, with SURF's own keys sent over the cable as "k<c>" / "l<c>" lines
    (only those: nothing else can be spelled, so no CPS or update handshake), up to 60
    With "wait_s" (and --ptt) the flash is armed: it probes the cable every 2 s, one bootloader
    probe packet each, until the side-key bootloader answers, so the go is one action on the radio
  - the UV-5R Mini's cable (state/cables.json "uv5rmini") only through the vendored firmware's own
    tools (radios/uv5rmini/fw/tools): mini.diag sends the public N39 build's one telemetry request;
    mini.identify sends only update-mode pings and passes when a radio in update mode answers them
    while N39's telemetry stays silent (stock's update mode, or our trial core: N39 itself answers
    pings at any time, so a pong alone proves nothing), with "wait_s" armed, so the go is one
    action on the radio (power on with PTT-A and = held); mini.flash (a local submit only) sends one
    .ufw from ~/blowfang-work/uv5rmini/images (or "stock": private/uv5rmini/stock-nrfb-v0.05.ufw)
    whose sha256 the job pins: the public N39 build and stock V0.05 by their known hashes, a trial
    image only when mini_image.py check-trial shows it is N39 plus one trial blob and nothing
    else. No other Mini image goes to a radio from here. "via" says which update path must be
    live first ("update": as mini.identify; "n39": N39's own listener, telemetry answering, not
    keyed). A stock Mini cannot tell its battery over the cable, so the step carries Jeff's word
    on it ("battery": "full, on the charger"). mini.stage sends nothing: it runs stage_trial.py on
    a trial core named by its sha256 and commit, which builds the trial images and writes their
    flash jobs on hamlet (each still a local submit). mini.next (the inbox may send it: Jeff,
    2026-12-15, no overnight blocks) flashes the trial image 1 that a mini.stage step earlier in
    the same job made, keyed, onto a Mini that runs a BLOWFANG system image: the image's report
    first (it must say BFSY, the RF chip, and mv= at least "min_mv", default MINI_NEXT_MIN_MV),
    then BFUP, the update (the trial image checked as mini.flash checks it), and the new image's
    report. mini.system speaks to a BLOWFANG system
    image with our own radios/uv5rmini/tools/mini_system.py: "ask": "id" sends the four letters
    BFID and passes when the image's report line comes back, "ask": "update" sends BFUP, on which
    the image restarts into the update core, "ask": "watch" with "seconds" sends BFID once and
    then writes down the lines the image says at every change of its keys (a person pressing
    them is the test: the radio is lit and says PRESS KEYS, the watch is armed for up to 40
    minutes, and both PTTs held together end it), "ask": "grab" sends BFSG, on which the image
    (3 on) reads its panel back and says the screen in the shared screen-grab lines: the step
    passes when every band and the CRC are right, and the lines are in the run's
    mini-system.out for tools/screen_grab.py; "ask": "tune" with "hz" and "ask": "rx" (4 on)
    tune the image's receiver and read the level there; "ask": "mod" with "module" and its
    "sha256" sends a RAM module built by radios/uv5rmini/tools/mini_mod.py, signed here with the
    module key, and passes when it returned ("expect": "hung": when the watchdog ended it and
    the image came back up); none of those writes anything to the radio's flashes. Image 10 on:
    "ask": "store" with "slot" (1-7), "name" (what the launcher shows), "module" and its "sha256"
    (and "data", a file of bytes signed here, with its "data_sha256") keeps an app in the upper
    megabyte of the Mini's settings flash, which the image itself checks blank before it first
    writes there and never writes outside; "ask": "apps" lists them; "ask": "app" with "slot"
    runs one as the launcher does (as "mod", with "seconds" and "expect"). mini.saver (Jeff,
    2026-12-09: the screensaver "run when the mini is not busy") switches the idle screensaver
    on ("set": "on", with its "module", radios/uv5rmini/mod/saver.c built, its "sha256" and
    "idle_min", 2-240, default 10) or off ("set": "off", which also wakes one that runs): while
    the runner has no job, it asks the Mini's report once a minute, and once nothing has changed
    for idle_min (no key, no PTT, no new frequency or monitor, no job of the Mini's, the saver
    not just woken by a key) it sends the module and leaves it running; a key on the radio wakes
    it, and the runner sends "stop" (BFMX) before any job that touches the Mini. It never runs
    while the runner is paused or a module of anyone else's runs. mini.resident (Jeff,
    2026-12-15: "I anticipate multiple projects using the bench at once") puts the Mini in
    service: "set": "on" with "module", "sha256" and "name" keeps that module running on the
    Mini for the job's "who" (PigAlarm's live alarm relay): it starts now, and while it is on,
    a job by anyone else that touches the Mini is refused unless it says "borrow": ["uv5rmini"];
    after every job that touched the Mini (borrowed, or the owner's own) the runner puts the
    module back, and while idle it asks the Mini's report every few minutes and restarts the
    module when none runs. The idle screensaver stays off while a resident is on. "set": "off"
    (the owner's) ends the service; "stop": true also stops the module. k6.resident does the same
    for the K6 (PigAlarm's live alarm receiver): "set": "on" with "args" (a c/k6/mod module and
    its NAME=number settings, as mod.run) and "name" starts it now ("start": false: it runs
    already) from the job's sources; a job by anyone else that touches the K6 (k6.*, mod.run,
    radio.identify on it) is refused unless it says "borrow": ["k6"], and after every job that
    touched the K6 the runner starts the module again. A K6 module that stays (pigrx -D
    PIG_STAY=1) only ends by MENU at the radio, so a borrower needs it ended there first
  - identify before flash (Jeff, 2026-12-07): a step that writes a radio's flash, or restarts the
    Mini into its update core, runs only after a step of the same job heard that radio answer on
    the same port within 30 minutes (radio.identify: tools/bench_identify.py for the K6, UV-21,
    UV-380 and RT-950; kdh.identify for the UV-32 and UV-21; mini.system ask "id", mini.diag or
    kplug.read for the Mini); a flash uses that up (identify_gate, docs/bench-runner.md)
  - ESP32 boards (tools/bench_esp32.py: the PigAlarm P4) only by their USB ids, never a radio's
    cable, ttyUSB2, the Pluto, the UV-380 or the IC-7100; esp32.backup and esp32.flash only after an
    esp32.identify of the same job on the same port (the ROM's answer through the auto-reset lines,
    so the way back needs no hands), and a flash only while hamlet holds a verified backup of that
    very board; a built image must be an ESP32-P4 merged image for the board's chip revision
  - serial.list opens no port: it lists the by-id ports' USB ids and names, serial numbers masked
  - serial.identify only listens: each candidate port opened O_RDONLY, so nothing can reach a radio;
    --assign uv5rmini=PORT or uv32=PORT (a stock radio that says nothing) is kept only for a silent, unmapped port
    (with --reassign also the UV-21's port heard silent: its image is never silent that long)
  - Pluto gain at most -30 dB (a job's OK in bench_jeff_ok.py may raise it for that job, to -10 at
    most; on the standing 2 m and 1.25 m channels their own -3 dB, the carrier within 6 kHz of the
    channel's centre), from a checkout with the keeper fix (note_self_ided)
  - UV-380: only the bench commands (power 0, zero, listen, phy, trim, gain, emph, freq on its two
    channels), each read back; a send only at power 0 (read back first) on 441.850 or 440.850 inside
    the claim, through the checkout's own txreq.c module (the image sends ident first), or one of
    the checkout's own M17 modules (c6m17tx_bert/sms/voice.c: tx_tone's ident first), or its YSF
    modules (c6ysftx_dn/data.c: tx_tone's ident first), or one of
    its DMR voice-burst modules (c6vcheck.c and c6dvtx.c, which never key; c6dvtx_pn/live/msg.c:
    tx_tone's ident first), or its receive-only modules (c6fmtap.c, c6phyrx.c, c6m17rx.c: uv380.rx, which may
    run in the background while a Pluto send comes; the job waits for it before it ends), or
    the image's own M17 / YSF / DMR send (uv380.air: milestone 4's "air" command, tx_tone's ident
    first; only with the FM trim, since the image offsets these sends itself)
  - a Pluto step may run in the background only to receive (rx)
  - a UV-21 module may run in the background only if it only listens (UV21_RX_BG: sottorx,
    rssimon), so a Pluto send can come while it runs; the job waits for it before it ends. So may
    uv21.sotto (HZ SECONDS: the image's own sotto 1200 receiver, `um s`, which only listens and
    plays), and a kdh.console that sends nothing (it only reads the cable: SURF's lines, such as
    its CW wake, while a Pluto send comes)
  - a Mini RAM module that is expected to return (mini.system, ask "mod") may run in the
    background too (its system image cannot key the radio); no other mini. step may follow it
    in the job: the cable is the module's until the job ends
  - IC-7100: never while Jeff holds it (hold-ic7100), RF power read back at most the job's limit
    (0 by default, 0.5 at most; the runner only ever lowers it, to 0), rig on 70 cm in the claim
  - one job at a time, under a k6_bench claim (the per-frequency claim other threads see)
  - staged files and outputs under ~/blowfang-work (or the checkout), checkouts clean
Ident is the tools' own: Pluto MCW first and last, IC-7100 sends through k6_bench (ID first when
due, the keeper), k6_upload's closing CW ID.

Standard library only, beside k6_bench.py in $BLOWFANG_WORK/bin. SPDX-License-Identifier: MIT
"""
import argparse
import contextlib
import datetime
import fnmatch
import glob
import hashlib
import importlib.util
import json
import os
import re
import shutil
import signal
import socket
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import k6_bench as kb  # noqa: E402
try:                                   # the inbox (cloud threads' jobs) and self-update: optional
    import bench_inbox as bi  # noqa: E402
except ImportError:                    # an install from before it
    bi = None
try:                                   # the batteries (Jeff 11-30): every 10 min, before and after jobs
    import bench_battery as bb  # noqa: E402
except ImportError:                    # an install from before it
    bb = None

NEVER_FLASH = ("acd06ba", "a1a86f9", "35e982f")
PLACEHOLDER = b"sotto-K6MOD-key!"            # modem/k6mod.py: an unkeyed image's key bytes
PLUTO_GAIN_MAX = -30.0
IC7100_POWER_CAP = 0.5                         # hamlet's own cap; 0 unless the job asks
POWER_SLACK = 0.02                             # the IC-7100 reads its lowest setting as ~0.01
LOGGER_MAX_S = 6 * 3600
# ic7100.rec (Jeff 2026-12-25: "Go ahead and use the icom 7100 for the next test"): the IC-7100's
# receive audio (its USB codec, parec) into a WAV in the run folder, which stays on hamlet. It
# never keys the radio and sends it nothing: no rigctld, no CI-V, no setting touched, so it may run
# while Jeff has the radio (only its audio is read)
IC7100_REC_MAX_S = 1800
IC7100_REC_RATE = 16000
IC7100_REC_DEVICE = "alsa_input.usb-Burr-Brown_from_TI_USB_Audio_CODEC-00.analog-stereo"
# voice.take (Jeff 2026-12-25): a take where the operator talks or keys by hand. "Start with a 30
# second recording ring buffer, with state triggering on a statistically significant increase in
# signal level over a rolling five second interval. At state transition to 'test recording,' a CW
# ident is sent by the receiving station to confirm start of recording" (the ident in his first
# pause, his card). tools/bench_voicetake.py on the IC-7100's receive audio; the Pluto sends the
# ident. A plain ic7100.rec must say "no_operator": true, so that a talk take can't use it
VOICE_TAKE_MAX_S = 1800
VOICE_TAKE_IDLE_S = (10, 600)
# a take counts as armed only once the radio has said its module runs (module_ready in
# module_log), and stops with a reason the moment the module's end line (module_exit) shows: on
# 2026-12-25 a take sat "armed" while its module had never loaded ("no cable session" in a
# background mod.run), and the operator was told to talk to nothing
VOICE_TAKE_READY_S = (10, 600)
VOICE_TAKE_EXIT = r"K6 MOD ret="
WAIT_MAX_S = 3600
JOB_MAX_MIN = 240
# the `arm` step (docs/armed-tests.md, Jeff 2026-12-14: one way to arm a hands-on test): the
# module's "ARM ready" line within ready_s, then its go within seconds (as long as the other armed
# waits); arm.json in the run folder keeps the real times, and the inbox pushes it at once
ARM_MAX_S = 2400
ARM_READY_S = 300
ARM_LINE = re.compile(r"\bARM (ready|go|no|cue)\b([^\r\n]*)")
CUE_HEARD = re.compile(r"^(\d\d:\d\d:\d\d)Z cue: heard a burst of ([\d.]+) s(?!.*not a cue)", re.M)
CLAIM_RETRY_S = 30
# over the RT-950's cable: SURF's keys (k tap, l held), and the glue's pokes for checking the
# receive paths: p? the GPIO dump, p<pin><0|1> on the receive path selects only, r<chip><reg> any
# register read, w<chip><reg><value> on the gain / AGC / LDO registers only
# (radios/rt950/port/jm_glue.c, RX_PINS and W_REGS)
RT950_KEY_RE = re.compile(r"[kl][0-9*#WXMNUDABRS]|p\?|p(?:B0|E12|E13|A7|C5|B9|C12)[01]|d[01]|t[01]|s(?:[1-9]|1[0-2])"
                          r"|r[01][0-9A-F]{2}|w[01](?:1[0-4C]|37|3F|43|48|49|7E)[0-9A-F]{4}")
RT950_KEYS_MAX = 60
RT950_LISTEN_MAX_S = 600          # rt950.listen: SURF's "bat" line comes every 10 s, "diag" every 2 s
# ESP32 boards (tools/bench_esp32.py, docs/bench-runner.md "ESP32 boards"): the PigAlarm P4 first
ESP32_CONSOLE_MAX_S = 120
# esp32.console "send": lines written to the board's console (Jeff 2026-12-15: PigAlarm's
# "pig thresh C"); bench_esp32.py checks the same
ESP32_SEND_MAX = 4
ESP32_SEND_RE = re.compile(r"[A-Za-z0-9 =.,_:+-]{1,48}")
ESP32_BAUDS = (
    115200,
    230400,
    460800,
    921600,
    1500000,
    2000000,
)
ESP32_NOT_IDS = (                   # never an ESP32 board: the radios' cables, the Pluto, the UV-380, the IC-7100
    "067b:",
    "0456:b673",
    "0483:",
    "10c4:ea60",
)
ESP32_IMAGE_MAX = 32 << 20          # the P4 board's flash

STEP_TIMEOUT = {
    "k6.install": 900,
    "k6.flash": 600,
    "k6.update": 600,
    "k6.upload": 900,
    "pluto": 1800,
    "ic7100": 300,
    "ic7100.tune": 30,
    "ic7100.power0": 30,
    "ic7100.af": 30,
    "ic7100.tot": 30,
    "ic7100.rec": IC7100_REC_MAX_S + 60,
    "voice.take": VOICE_TAKE_MAX_S + 180,
    "logger": 30,
    "logger.stop": 60,
    "wait": WAIT_MAX_S + 30,
    "arm": ARM_MAX_S + ARM_READY_S + 30,
    "uv380.flash": 300,
    "uv380.cmd": 60,
    "uv380.send": 120,
    "uv380.m17": 120,
    "uv380.ysf": 120,
    "uv380.voice": 120,
    "uv380.sotto": 120,
    "uv380.air": 120,
    "uv380.rx": 240,
    "decode": 1200,
    "pluto.fw": 900,
    "pluto.flash": 900,
    "pluto.ble": 600,
    "ble.kiss": 960,
    "ble.kbd": 960,
    "ble.bms": 300,
    "bt.hf": 660,
    "tnc.serve": 3660,
    "tnc.plain": 1830,
    "kplug.read": 180,
    "kdh.probe": 240,
    "kdh.dump": 3600,
    "kdh.flash": 300,
    "kdh.console": 300,
    "kdh.identify": 60,
    "uv21.mod": 300,
    "uv21.sotto": 720,
    "uv21.tts": 120,
    "mod.run": 300,
    "mod.air": 300,
    "sim.soapyfang": 3600,
    "serial.list": 30,
    "serial.identify": 90,
    "rt950.info": 60,
    "rt950.read": 1800,
    "rt950.compare": 60,
    "rt950.files": 300,
    "rt950.flash": 900,
    "rt950.listen": RT950_LISTEN_MAX_S + 60,
    "rt950.keys": RT950_LISTEN_MAX_S + 60,
    "mini.identify": 120,
    "mini.diag": 60,
    "mini.flash": 600,
    "mini.stage": 180,
    "mini.next": 900,
    "mini.system": 60,
    "mini.saver": 120,
    "mini.resident": 600,
    "k6.resident": 300,
    "radio.identify": 240,
    "esp32.identify": 600,           # the first one makes the esptool venv
    "esp32.console": ESP32_CONSOLE_MAX_S + 60,
    "esp32.backup": 1800,
    "esp32.flash": 1800,
}
CHAN_MAX_S = 1500                  # pluto chan: under the step's 1800 s timeout
# pluto.ble (2026-12-07): the Pluto reads Bluetooth LE advertising on 2.4 GHz, receive only, and
# measures one advertiser's carrier (tools/pluto_ble.py). Only our own radios' addresses: what it
# writes about the asked address (its advertising data with --by-data) goes back to a public
# branch, and the neighbours' lamps and phones are nobody's to name. No --keep: a raw capture
# holds their advertising.
PLUTO_BLE_ADDRS = (                          # addresses of our making (bench_ble.OURS' LE ones)
    "C2:46:4D:49:4E:01",                     # BLOWFANG MINI (radios/uv5rmini/mod/ble.c)
    "C2:46:4E:55:53:02",                     # BLOWFANG PIG / NUS (pigalarm's nusimg.c, the Mini's PigAlarm relay)
)
PLUTO_BLE_MAX_S = 300
PLUTO_BLE_OPTS = {
    "--addr": 1,
    "--channel": 1,
    "--seconds": 1,
    "--gain": 1,
    "--by-data": 0,
    "--hz": 1,
}
# ble.kiss (2026-12-07): hamlet's own Bluetooth adapter as the central of one of our BLE-KISS
# radios (tools/bench_ble.py): it writes a few numbered KISS frames and writes down what comes
# back, so a link test through the Mini's Bluetooth module is a job like any other. The radio
# sends what it is written on 440.850 (its module's link, under its image's transmit gate), so
# the job claims that channel. Only our own radios' addresses; the tool masks every other
# address in what it logs (the adapter's own too: a run's text goes back to a public branch).
# With --start-file NAME (a file in the run folder, such as mini-system.out) and --start-pattern
# it scans only after the radio's module has said that line. --service nus (2026-12-15) makes it
# the ESP32-P4 PigAlarm instead: the central of the Mini's Nordic UART Service (pigalarm's
# mini/pignus.c), writing text lines and reading lines back; the relay sends each line on
# 440.850, so the same claim holds.
BLE_KISS_SERVICES = (
    "kiss",
    "nus",
)
BLE_KISS_OPTS = {            # option: (lowest, highest, whole) for a number, None for a text
    "--addr": None,
    "--frames": (1, 20, True),
    "--every": (5, 120, False),
    "--text": None,
    "--expect": None,
    "--after": (0, 300, False),
    "--seconds": (1, 900, False),
    "--scan": (1, 120, False),
    "--first-scan": (1, 300, False),
    "--start-file": None,
    "--start-pattern": None,
    "--start-wait": (0, WAIT_MAX_S, False),
    "--service": None,
}
BLE_KISS_TEXT_MAX = 40                       # a link packet's data (c/k6/mod/minilink.h)
# ble.kbd (2026-12-08): hamlet's own Bluetooth adapter as a stand-in BLE keyboard for one of our
# radios' keyboard host (tools/bench_kbd.py, the Mini's mod/bt/bt_kbd.c): it advertises as a
# keyboard, takes the passkey for the pairing from the radio's own line in the run folder (as a
# person reads it off the screen), types a test line and passes when the radio's "kbd typed" line
# ends with it. Bluetooth only: nothing goes out on 70 cm, so no channel claim. Only our own
# radios may pair; the tool masks every other address in what it logs.
BLE_KBD_OPTS = {             # option: (lowest, highest, whole) for a number, None for a text
    "--log": None,
    "--text": None,
    "--keys": None,
    "--seconds": (1, 900, False),
    "--start-pattern": None,
    "--start-wait": (0, WAIT_MAX_S, False),
}
BLE_KBD_TEXT_MAX = 32
# ble.bms (2026-12-16, PigAlarm's battery alarm): hamlet's own Bluetooth adapter reads one of
# Jeff's own batteries' BMS (tools/bench_bms.py): what it advertises, its GATT table, and its state
# of charge over the JBD protocol's three read requests (nothing else is ever written). Only the
# batteries named in BLE_BMS_NAMES (bench_bms.NAMES); the tool keeps only the maker's prefix of the
# battery's address and masks every other one. Bluetooth only: nothing on the air, so no channel claim.
BLE_BMS_NAMES = (
    "BATT_29C3",                             # Jeff's 150 Ah LiFePO4s (Eco-Worthy app); the repeater's
    "BATT_46B0",                             # from 2026-12-15 (bench_bms.ADDR_SHA256 finds each)
)
BLE_BMS_OPTS = {             # option: (lowest, highest, whole) for a number, None for a text
    "--name": None,
    "--scan": (1, 120, False),
    "--listen": (0, 60, False),
    "--reads": (1, 10, True),
    "--every": (1, 60, False),
}
# bt.hf (2026-12-08): hamlet's own Bluetooth adapter as a stand-in Hands-Free headset for one of our
# radios' Audio Gateway host (tools/bench_hfp.py, the Mini's mod/hshost.c with mod/bt/hfp_ag.c): it
# finds the radio by classic discovery, pairs Just Works, runs HFP's service level connection over
# RFCOMM, presses talk (AT+BVRA=1), writes two tones and a gap into the voice link the radio opens,
# then stop; it passes on the radio's own lines (each second's level). Bluetooth only: nothing on
# 70 cm, so no channel claim. Only our own radios may pair; the tool masks every other address.
BT_HF_OPTS = {               # option: (lowest, highest, whole) for a number, None for a text
    "--log": None,
    "--seconds": (1, 900, False),
    "--start-pattern": None,
    "--start-wait": (0, WAIT_MAX_S, False),
}
BT_HF_DEFAULT_S = (240, 600)                 # the tool's own --seconds and --start-wait
BLE_KBD_KEYS_MAX = 200                        # --keys as written ({ENTER}, {WAITn}...); the tool checks the rest
BLE_KBD_DEFAULT_S = (240, 600)               # the tool's own --seconds and --start-wait
BLE_KISS_DEFAULT_S = (300, 600)              # the tool's own --seconds and --start-wait
# tnc.serve and tnc.plain (2026-12-07, Jeff: "connecting the Ragtime application to the UV-5R
# mini"): tools/bench_tnc.py. serve is one of our BLE-KISS radios as the KISS modem on two TCP
# ports that Ragtime wants (hamlet's Bluetooth adapter behind them, as ble.kiss); plain is a
# stand-in for Ragtime's side of those ports that sends test frames cut the way Ragtime cuts
# them. Both only on this computer (127.0.0.1) and only on ports of the bench's own: 8100 and
# 8300 are Ragtime's defaults, where Jeff's own Ragtime and its modem may be. The radio sends
# what it is given on 440.850, so the job claims that channel, as for ble.kiss.
TNC_KISS_PORTS, TNC_CMD_PORTS = (8110, 8199), (8310, 8399)
TNC_CALL = "AG7EW"                           # the call a test frame names: ours, it goes on the air
TNC_SEND_MAX = 8                             # test frames a plain step may send (56 packets at most)
TNC_SERVE_OPTS = {
    "--addr": None,
    "--kiss-port": TNC_KISS_PORTS + (True,),
    "--cmd-port": TNC_CMD_PORTS + (True,),
    "--seconds": (1, 3600, False),
    "--leave-after": (1, 600, False),
    "--over-s": (4, 60, False),
    "--out": None,
    "--start-file": None,
    "--start-pattern": None,
    "--start-wait": (0, WAIT_MAX_S, False),
}
TNC_PLAIN_OPTS = {
    "--kiss-port": TNC_KISS_PORTS + (True,),
    "--cmd-port": TNC_CMD_PORTS + (True,),
    "--call": None,
    "--frame": (24, 40, True),
    "--send": None,
    "--every": (0, 120, False),
    "--first-wait": (0, 600, False),
    "--expect": (0, 20, True),
    "--after-heard": (0, 20, True),
    "--connect-s": (0, 120, False),
    "--first": (1, 80, True),
    "--seconds": (1, 1800, False),
}
PLUTO_SUBS = (
    "info",
    "quiet",
    "send",
    "steps",
    "rx",
    "measure",
    "peaks",
    "cal",
    "fsk24",
    "parrot",
    "cue",
    "chan",
    "sotto",
    "chirp",
    "ft8",
    "cw",
    "tnc",
    "adv",
    "fstv",
    "datv",
    "relay",
    "pigcap",
)
PLUTO_TX = (
    "send",
    "steps",
    "fsk24",
    "parrot",
    "cue",
    "chirp",
    "ft8",
    "cw",
    "tnc",
    "adv",
    "fstv",
    "datv",
    "relay",
    "pigcap",
)
RELAY_PROFILES = (
    "fast",
    "slow",
    "slower",
)
RELAY_GAINS_MAX = 24                        # pluto_bench relay: sends in one step
RELAY_SEND_EXTRA_S = 13                     # each send's two IDs, the RX before and after, the decode
ADV_MAX_S = 150                             # pluto_bench adv: one transmission at most this long
FSTV_MAX_S = 140                            # pluto_bench fstv --seconds: the picture, the two IDs besides
FSTV_AMP_MAX = 0.9                          # pluto_bench fstv --amp: of the DAC's full scale (over 0.5 needs full_power)
# tools/pluto_fw.py: the Pluto's boot image and runtime PL (the earshot channelizer, Jeff 11-22). Every
# image it puts on the Pluto is pinned by sha256 in pluto_fw.py on main; flash is its own step
# (pluto.flash), a local submit only (bench_inbox REMOTE_NO_STEPS)
PLUTO_FW_SUBS = ("doctor", "info", "backup", "ramboot", "fpga", "psd", "riq", "reboot")
CUE_MAX_S = 1700                            # a cue waits for its call this long at most (the step: 1800 s, with the send)
CUE_REPEAT_MAX = 8                          # cue --repeat: the WAV this many times after the call, at most
CUE_GAP_MAX_S = 60                          # cue --gap-s: between them, at most
CUE_SEND_S = 60                             # what one send is counted as, its ID included (a WAV of up to ~50 s)
PARROT_MAX_MIN = 25                         # a parrot holds the bench: 25 min at most (the step's 1800 s)
IC7100_SUBS = ("send", "id", "stop")
# sim.soapyfang: the UV-21 port image (or with --radio rt950 the RT-950 SURF image, sim/rt950) on its
# emulated board, its RF chips fed by the Pluto's live I/Q (sim/soapyfang), the workbench page on
# hamlet's 127.0.0.1 only. Receive only: PlutoIioSource opens no transmit stream (pluto_bench.setup's
# quiet() powers the TX LO down first)
SOAPYFANG_PORT = 5058
SOAPYFANG_MAX_MIN = 55                       # under the step's 3600 s timeout
SOAPYFANG_OPTS = ("--minutes", "--gain", "--center", "--rate", "--image", "--syms", "--dbm-offset", "--radio",
                  "--drive")
# --drive: a headless drive (sim/soapyfang/page.py drive_steps): waits, screens and key taps, then the
# session stops; the runner adds --out (the run folder), so each screen's .json comes back
SOAPYFANG_DRIVE_RE = re.compile(r"^(w\d{1,4}(\.\d{1,3})?|s[A-Za-z0-9_-]{1,24}|[A-Z0-9*#]{1,6})$")
SOAPYFANG_RADIOS = {"uv21": "sim.soapyfang", "rt950": "sim.rt950"}
ID_RE = re.compile(r"^[a-z0-9][a-z0-9._-]{0,63}$")
WHO_RE = re.compile(r"^[A-Za-z0-9_-]{1,32}$")
HEX_RE = re.compile(r"^[0-9a-f]{64}$")
# the UV-380's USB bench commands a job may send (OpMode_Pager.cpp tuneCommand, "phy", "listen"):
# nothing that writes memory or registers (the probe also takes wr, c6w, pin, ...), power only 0
UV380_CMD_RE = re.compile(r"^(tune|listen|listen [01]|power 0|zero [12]|phy (fsk|rng|m17|ysf|dmr)|emph [01]|"
                          r"trim -?\d{1,4}|gain -?\d{1,2}|freq \d{6})$")
UV380_SEND_HZ = (441_850_000, 440_850_000)    # the image sends only on these (SEND_HZ, SEND_K6_HZ)
UV380_SEND_MODULE = ("firmware", "uv380-openrtx", "mod", "txreq.c")
UV380_M17_PLANS = ("bert", "sms", "voice")     # firmware/uv380-openrtx/mod/c6m17tx_PLAN.c
UV380_YSF_PLANS = (                             # firmware/uv380-openrtx/mod/c6ysftx_PLAN.c
    "dn",
    "data",
    "echo",                                     # the FTM parrot: listens, then sends each call back
)
# how long a plan's module may run (Ctrl-C after): echo waits up to 15 min for calls to echo
UV380_YSF_RUN_S = {"echo": 960}
# the radio's sotto message through the shared C6000 core (docs/uv380-multimode.md): uv380.sotto
# AIR [dry] -> the checkout's c6sotto_AIR.c or c6sotto_AIR_dry.c (dry never keys)
UV380_SOTTO_AIRS = (
    "m17",
    "ysf",
    "dmr",
    "dsr",                                      # DSotto raw, DSR120 frames (docs/uv380-dsotto-raw.md)
)
# the same from the image's flash (milestone 4, OpMode_Pager.cpp airCommand): uv380.air AIR [test]
# [dry] -> "air AIR [test] [dry]" over USB (test: the test message, dry: never keys). DSotto raw is
# a RAM module only, so the image's own modes are these:
UV380_AIR_AIRS = (
    "m17",
    "ysf",
    "dmr",
)
UV380_AIR_EXTRAS = ([], ["test"], ["dry"], ["test", "dry"])
UV380_AIR_DONE = 0x50                         # c6air_run: the whole message went out
# receive-only modules (docs/uv380-m17-rx.md): plan -> the checkout's module. None of them keys
# (no tx_tone, no 0x60 = 0x80); a step may run in the background so a Pluto send can come during it
UV380_RX_PLANS = {
    "tap": "c6fmtap.c",
    "tap1c": "c6fmtap_1c.c",
    "phy": "c6phyrx.c",
    "m17": "c6m17rx.c",
    "m17tap": "c6m17rx_tap.c",
    "scan": "atscan.c",
    "ysf": "c6ysfrx.c",
    "ysftap": "c6ysfrx_tap.c",
    "dmr": "c6dmrrx_long.c",
    "m17sotto": "c6sottorx_m17.c",
    "ysfsotto": "c6sottorx_ysf.c",
    # the screen as OpenRTX drew it (module API level 6), in c/common/scrgrab.h's lines for
    # tools/screen_grab.py: reads RAM only
    "screen": "scrgrab.c",
}
UV380_RX_RUN_S = 200                           # Ctrl-C to a receive module still going after this


# DMR voice bursts (docs/uv380-c6000-modem.md, "Voice bursts (V0-V2)"): plan -> the checkout's module.
# check and dry never key (c6vcheck.c: the voice port only; c6dvtx.c: TX_DRY 1); the others key
UV380_VOICE_PLANS = {"check": "c6vcheck.c", "dry": "c6dvtx.c", "pn": "c6dvtx_pn.c",
                     "live": "c6dvtx_live.c", "msg": "c6dvtx_msg.c"}


def uv380_m17_module(plan):
    return ("firmware", "uv380-openrtx", "mod", f"c6m17tx_{plan}.c")


def uv380_ysf_module(plan):
    return ("firmware", "uv380-openrtx", "mod", f"c6ysftx_{plan}.c")


def uv380_voice_module(plan):
    return ("firmware", "uv380-openrtx", "mod", UV380_VOICE_PLANS[plan])


def uv380_sotto_module(args):
    dry = "_dry" if len(args) == 2 else ""
    return ("firmware", "uv380-openrtx", "mod", f"c6sotto_{args[0]}{dry}.c")


def uv380_rx_module(plan):
    return ("firmware", "uv380-openrtx", "mod", UV380_RX_PLANS[plan])


# uv21.mod (the operator, 11-24: register trials from RAM modules, automated): a module by its name
# in the checkout's radios/uv21/mod, then up to UV21_MOD_DEFINES -D settings. The setting's form is
# modem/uv21mod.py's DEFINE (tests/test_bench_kdh.py keeps them equal): a C name and numbers only,
# so a job can't reach the compiler's other options or a file
UV21_MOD_RE = re.compile(r"^[a-z][a-z0-9_]{0,31}$")
UV21_MOD_DEFINE = re.compile(r"[A-Z][A-Z0-9_]{0,23}=(0x[0-9A-Fa-f]{1,8}|[0-9]{1,10})(,(0x[0-9A-Fa-f]{1,8}|[0-9]{1,10})){0,31}")
UV21_MOD_DEFINES = 16
UV21_MOD_RUN_S = 180               # modem.uv21mod --run-timeout: inside the step's 300 s


def uv21_module(name):
    return ("radios", "uv21", "mod", name + ".c")


# mod.run (Jeff 11-30: "parity with all our radio targets"): one step that runs a RAM module on any
# radio over its own cable, the same way: {"do": "mod.run", "radio": R, "args": [NAME, NAME=number...]}
# with NAME the module's source in that radio's module folder (the job's sources or checkout) and up
# to UV21_MOD_DEFINES -D settings where the radio's build takes them. "seconds": how long the tool
# waits for the module's return line (its say lines meanwhile go to the run folder's log).
#   k6     tools/k6_install.py run: the image's cable session (protocol 2, images from 2026-11-30)
#          takes the signed chunks, checks them as over the air and runs the module in the arena;
#          the core's transmit gate (70 cm, its own CW ID) holds for it as for k6.upload
#   uv21   modem.uv21mod run over the K-plug cable (as uv21.mod)
#   uv380  tools/uv380_i2sprobe.py mod over OpenRTX's USB serial, signed; only the modules that
#          never key (MOD_RUN_UV380: the uv380.rx plans' and bootinfo), since the UV-380's own
#          transmit steps carry its power checks
#   rt950  refused: its image has no module loader yet
MOD_RUN_DIRS = {"k6": ("c", "k6", "mod"), "uv21": ("radios", "uv21", "mod"),
                "uv380": ("firmware", "uv380-openrtx", "mod")}
MOD_RUN_RADIOS = ("k6", "uv21", "uv380", "rt950")
MOD_RUN_DEFINES = ("k6", "uv21")             # whose module builds take -D settings
MOD_RUN_S = {"k6": 180, "uv21": UV21_MOD_RUN_S, "uv380": UV380_RX_RUN_S}
# the most a job may ask for with "seconds". The K6's is longer than its default (2026-12-07): its
# link module listens while another radio's module is uploaded and run (the Mini's Bluetooth
# link test), as k6.upload's modules always could
MOD_RUN_MAX_S = dict(MOD_RUN_S, k6=600)
# mod.run "install": N on the K6 keeps the module in that library slot (its MENU list) instead of
# running it (Jeff 2026-12-15); 9-15 hold EXPLORE's code pages and the help decks. "replaces": what
# that slot holds now, by name ("DMR RX", or "empty"): k6_install.py reads the slot first, and stops
# with nothing written if it holds anything else, or if the step doesn't say (Jeff 2026-12-27)
K6_MODULE_SLOTS = (
    *range(0, 9),
    *range(16, 32),
)
MOD_RUN_UV380 = tuple(sorted(set(UV380_RX_PLANS.values()) | {"bootinfo.c"}))


# mod.air: the same module, signed, as audio for the radio's receiver, for a test with the speaker
# or mic (Jeff 11-30: over the air only then, the cable out). It builds RD/mod-air.wav and never
# transmits: a pluto send step of run:mod-air.wav (an inbox job) or of that path sends it, with that
# step's own checks (70 cm, the claimed channel, gain, its CW ID).
#   uv21   modem.uv21mod air: XL 0xAB chunks at D/2400 for the port's sotto receiver (armed by
#          uv21.sotto with SECONDS 0 or SURF's long 0); the image checks it and runs it there
#   k6     k6.upload (its ARQ upload, which listens for the K6's reports); uv380: its uv380.air
MOD_AIR_RADIOS = ("uv21",)
MOD_AIR_WAV = "mod-air.wav"


# a module's name as the K6's MENU shows it (12 characters at most), or empty, unnamed, bad
K6_REPLACES_RE = re.compile(r"[ -~]{1,12}")


def k6_install_checks_slot(co):
    """does the checkout's k6_install.py look at a slot before it installs there? An older one
    writes over whatever the slot holds"""
    try:
        return '"--replaces"' in open(os.path.join(co, "tools", "k6_install.py")).read()
    except OSError:
        return False


def mod_run_module(step):
    return MOD_RUN_DIRS[step["radio"]] + (step["args"][0] + ".c",)


def mod_run_bg(step):
    """may this mod.run go on in the background while later steps run (a Pluto send to it)?"""
    r, name = step.get("radio"), (step.get("args") or [""])[0]
    return r in ("k6", "uv380") or (r == "uv21" and name in UV21_RX_BG)


# [S12] the UV-21 modules that only listen, and so may run in the background while a Pluto send
# comes (as uv380.rx does): the job waits for them before it ends, and they hold the UV-21's cable.
# sottorx arms the RF chip's FSK receiver and counts the K6 pager's sotto packets; rssimon reads
# the level on one frequency every 100 ms (the C base's radio check: the Pluto at three gains)
UV21_RX_BG = ("sottorx", "rssimon")

# decode (2026-12-01): a named decoder run on hamlet over the job's files and its run folder, so a
# capture (audio, IQ, a tap log) is reduced to text on hamlet and never has to leave it (the inbox
# sends back small text files only). name -> where it runs ("blowfang": the job's checkout;
# "sotto": the job's sotto worktree, which an inbox job pins with sotto_commit, a commit on sotto's
# main), what it builds there first, and its argv after the runner's Python. Each arg is a file:
# "in" one it reads (the job's folder or the run folder: job:NAME, run:NAME), "out" one it writes
# (a plain name in the run folder: run:NAME); {0}, {1}, ... in argv are those args in order.
DECODERS = {
    # the UV-380 FM tap's log (uv380.rx tap / tap1c) -> an 8 kHz WAV (OUT ending .wav), its length,
    # lines lost and level in the log (tools/bench_decode.py). Not modem.m17rx tap: its BERT search
    # over minutes of speech outlasted the job (wmuv-g, 12-01)
    "uv380.tap": {"repo": "blowfang", "args": ("in", "out"), "build": (),
                  "argv": ("tools/bench_decode.py", "uv380tap", "{0}", "{1}")},
    # the voice watermark (sotto watermark/ota.py read): an 8 kHz discriminator WAV and the
    # layout.json beside the sent WAVs -> raw bit errors and time to the ID per clip, as JSON
    "watermark": {"repo": "sotto", "args": ("in", "in", "out"),
                  "build": (("make", "lib"), ("make", "-C", "watermark/c", "full")),
                  "argv": ("watermark/ota.py", "read", "{0}", "{1}", "--tracker", "c", "--json", "{2}")},
    # Bell 202 AFSK overs in a Pluto capture (pluto rx OUT.wav --wav-only, 16 kHz or more) -> each
    # burst's frames, tones, deviation, bit clock and CTCSS as JSON, a line each in the log
    # (tools/bench_afsk.py: PigAlarm's Mini AFSK through the cross-band repeater, 12-15)
    "afsk": {"repo": "blowfang", "args": ("in", "out"), "build": (),
             "argv": ("tools/bench_afsk.py", "{0}", "{1}")},
    # PigAlarm's 16-FSK in a Pluto capture (pluto rx OUT.wav --wav-only) -> the packets of every
    # profile, the data tones' deviation and the CTCSS, as JSON and a line a packet in the log
    # (tools/bench_pigfsk.py: the Mini's sender radios/uv5rmini/mod/pig16tx.c, 12-15)
    "pigfsk": {"repo": "blowfang", "args": ("in", "out"), "build": (),
               "argv": ("tools/bench_pigfsk.py", "{0}", "{1}")},
    # a carrier's place moment by moment in a Pluto IQ capture (pluto rx OUT.cf32) -> a 10 ms trace
    # of its frequency and level and 50 ms windows of its spread and strongest tone, as JSON
    # (tools/bench_carrier.py: the Mini's all-ones CDCSS carrier steps, docs/bk-ssb-test-plan.md, 12-15)
    "carrier": {"repo": "blowfang", "args": ("in", "out"), "build": (),
                "argv": ("tools/bench_carrier.py", "{0}", "{1}")},
    # FT8 sent as one moving carrier (SSB-style), in a Pluto IQ capture (pluto rx OUT.cf32) -> the
    # dial under its line, USB audio, the K6's FT8 decoder over sliding 15 s windows, as JSON
    # (tools/bench_ft8usb.py: the Mini's REG_51 FT8, radios/uv5rmini/mod/cdcss_ft8.c, 12-16)
    "ft8usb": {"repo": "blowfang", "args": ("in", "out"), "build": (),
               "argv": ("tools/bench_ft8usb.py", "{0}", "{1}")},
    # a few seconds of a Pluto IQ capture (pluto rx OUT.cf32), narrowed to 8 kS/s around its
    # strongest line + 2 kHz and packed as base64 int8 IQ in JSON, small enough for the inbox: the
    # thread demodulates it itself (tools/bench_iqslice.py: the Mini's frequency-only SSB, 12-16)
    "iqslice": {"repo": "blowfang", "args": ("in", "out"), "build": (),
                "argv": ("tools/bench_iqslice.py", "{0}", "{1}")},
    # the SSB overs in a Pluto IQ capture (pluto rx OUT.cf32) -> a WAV to listen to, which stays in
    # the run folder on hamlet (tools/bench_usbwav.py: the Mini's live SSB, 12-24)
    # a WAV of somebody talking (ic7100.rec, usbwav's OUT) -> its levels only, as JSON: 50 ms block
    # levels, the talk/pause split, the noise floor between words and the speech's band levels
    # against the floor's (tools/bench_wavstats.py: the K6 USB TRX's hiss, 12-25). No audio leaves
    "wavstats": {
        "repo": "blowfang",
        "args": (
            "in",
            "out",
        ),
        "build": (),
        "argv": (
            "tools/bench_wavstats.py",
            "{0}",
            "{1}",
        ),
    },
    "usbwav": {
        "repo": "blowfang",
        "args": ("in", "out"),
        "build": (),
        "argv": (
            "tools/bench_usbwav.py",
            "{0}",
            "{1}",
        ),
    },
    # a WAV -> OUT.flac, lossless, through ffmpeg or flac: the one audio the inbox sends back, for a
    # take of our own transmissions to be heard off hamlet (Jeff 2026-12-25)
    "flac": {
        "repo": "blowfang",
        "args": ("in", "out"),
        "build": (),
        "argv": (
            "tools/bench_flac.py",
            "{0}",
            "{1}",
        ),
    },
}

UV380_READBACK = {"power": "pwr", "zero": "zero", "trim": "trim", "gain": "gain", "emph": "emph",
                  "freq": "freq"}


class Refused(Exception):
    pass


STOPPING = []          # set by SIGTERM: the running step is stopped as if cancelled, then serve exits
BACKGROUND = []        # loggers started by jobs (reaped as they end)


# ---- where things live ----

def work():
    return kb.work()


def qdir(name=""):
    return os.path.join(work(), "queue", name) if name else os.path.join(work(), "queue")


def run_dir(job_id):
    return os.path.join(work(), "runs", "queue", job_id)


def key_path():
    return os.path.expanduser(os.environ.get("BLOWFANG_KEY") or "~/.config/sotto/k6-mod.key")


def key_opt(path, key):
    """["--key-file", key] for a UV-21 tool that signs or keys (uv21_kdh.py flash, modem.uv21mod,
    signed UV-21 modules from 2026-11-30 on), [] for an older checkout's copy that has no such
    option (its port takes unsigned modules)"""
    try:
        return ["--key-file", key] if "--key-file" in open(path).read() else []
    except OSError:
        return []


def aura_dir():
    return os.path.join(work(), "aura")


def hold_path():
    return os.path.join(work(), "state", "ic7100.hold")


def runner_log():
    return os.path.join(work(), "logs", "bench-runner.txt")


def default_checkout():
    return os.path.abspath(os.path.expanduser(os.environ.get("BLOWFANG_REPO") or "~/blowfang"))


def roots(checkout=None):
    """where a job's files may be: $BLOWFANG_WORK, ~/blowfang, and the job's checkout"""
    r = [work(), default_checkout()]
    if checkout:
        r.append(checkout)
    return [os.path.realpath(x) for x in r]


def under(p, rs):
    rp = os.path.realpath(os.path.expanduser(p))
    return any(rp == r or rp.startswith(r + os.sep) for r in rs)


# ---- the radios' K-plug cables (Jeff 11-27: a USB hub, a cable on each radio, no more moving
# one cable between the K6 and the UV-21) ----
#
# The K6's cable is a Prolific PL2303 and the UV-21's a CH340 (like the RT-950's Radtel cable), none
# with a serial number: two adapters of one kind get one shared /dev/serial/by-id name, which points
# at only one of them. The runner keys each radio to its
# own port instead: $BLOWFANG_WORK/state/cables.json, which serial.identify writes from what the radios
# themselves say on their cables (the K6's "K6 ..." report lines, the UV-21 image's "alive" line
# every 10 s), each entry a by-path name (the hub port) or, for a cable with a serial number of its
# own, its by-id name. K6_CABLE / UV21_CABLE in the unit override the map. With no map, the one
# PL2303 on the machine is both radios' cable, as before the hub.

CABLE_ENV = {"k6": "K6_CABLE", "uv21": "UV21_CABLE", "uv5rmini": "UV5RMINI_CABLE", "uv32": "UV32_CABLE"}
CABLE_NAME = {"k6": "the K6 cable", "uv21": "the UV-21 cable", "uv5rmini": "the UV-5R Mini cable",
              "uv32": "the UV-32 cable"}
# radios that say nothing on their cable (a stock UV-5R Mini): serial.identify can't hear them, so a
# job names the hub port (--assign uv5rmini=BY-PATH-NAME, from serial.list) and identify checks that
# port is silent, is a ttyUSB and is nobody else's before saving it; kplug.read's ident then proves it
ASSIGN_RADIOS = ("uv5rmini", "uv32")
KPLUG_IDS = "067b:"                  # Prolific PL2303: the K-plug cables
ICOM_IDS = "10c4:ea60"               # the IC-7100's own CP2102 pair (rigctld holds one)


def cables_path():
    return os.path.join(work(), "state", "cables.json")


def cable_map():
    """{radio: {"link": /dev/serial/by-path/... or by-id/..., "ids": "067b:2303", "how", "job", "at"}}"""
    try:
        m = json.load(open(cables_path()))
    except (OSError, ValueError):
        return {}
    return {k: v for k, v in m.items() if k in CABLE_ENV and isinstance(v, dict) and v.get("link")} \
        if isinstance(m, dict) else {}


def radio_cable(radio):
    """the radio's K-plug cable as a /dev/tty path: $K6_CABLE / $UV21_CABLE / $UV5RMINI_CABLE / $UV32_CABLE, else
    its port in cables.json (refused when that port is empty or holds another kind of adapter), else,
    with no map, the machine's one PL2303 (the K6 and the UV-21 only)"""
    name = CABLE_NAME[radio]
    if os.environ.get(CABLE_ENV[radio]):
        return os.environ[CABLE_ENV[radio]]
    m = cable_map()
    if m:
        e = m.get(radio)
        if not e:
            raise Refused(f"{name}: not in {cables_path()} (a serial.identify job with --save maps it)")
        if not os.path.exists(e["link"]):
            raise Refused(f"{name}: nothing in its port {os.path.basename(e['link'])} (unplugged, or moved"
                          " to another hub port: run serial.identify --save again)")
        dev = os.path.realpath(e["link"])
        ids = usb_info(dev)["ids"]
        if e.get("ids") and ids != e["ids"]:
            raise Refused(f"{name}: its port {os.path.basename(e['link'])} now holds a {ids} adapter, not"
                          f" the {e['ids']} cable serial.identify saw (run it again)")
        for other, o in m.items():
            if other != radio and os.path.exists(o["link"]) and os.path.realpath(o["link"]) == dev:
                raise Refused(f"{name}: {CABLE_NAME[other]} has the same port in {cables_path()}")
        return dev
    if radio in ASSIGN_RADIOS:                 # never the machine's one PL2303 (that is the K6's)
        raise Refused(f"{name}: no {cables_path()} (a serial.identify job with --assign {radio}=PORT --save maps it)")
    hits = sorted({x["dev"] for x in serial_ports() if (x["ids"] or "").startswith(KPLUG_IDS)})
    if len(hits) != 1:
        raise Refused(f"{name}: {len(hits)} PL2303 cables and no {cables_path()} (want one cable, or"
                      f" a serial.identify job with --save to tell them apart; {CABLE_ENV[radio]} in the unit overrides)")
    return hits[0]


def k6_cable():
    return radio_cable("k6")


def uv21_cable():
    return radio_cable("uv21")


def uv380_port():
    """the UV-380 (OpenRTX's USB serial, 0483:5740) by the USB ids behind each by-id name, or
    $UV380_DEV. Never a guess: ttyACM0 on hamlet is the Pluto's console (by-id names carry the
    product and serial, not the ids, so a name glob found nothing and fell back to it)"""
    if os.environ.get("UV380_DEV"):
        return os.environ["UV380_DEV"]
    hits = []
    for p in sorted(glob.glob("/dev/serial/by-id/*")):
        dev = os.path.basename(os.path.realpath(p))
        usb = os.path.realpath(f"/sys/class/tty/{dev}/device/..")
        try:
            ids = (open(os.path.join(usb, "idVendor")).read().strip(),
                   open(os.path.join(usb, "idProduct")).read().strip())
        except OSError:
            continue
        if ids == ("0483", "5740"):
            hits.append(os.path.realpath(p))
    if len(set(hits)) != 1:
        raise Refused(f"the UV-380: {len(set(hits))} ports with USB ids 0483:5740 (want one: is it on"
                      " and on the probe image? UV380_DEV in the unit overrides)")
    return hits[0]


def utcnow():
    return datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")


def parse_utc(s):
    return datetime.datetime.strptime(s, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc).timestamp()


def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 16), b""):
            h.update(b)
    return h.hexdigest()


def note(line):
    p = runner_log()
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "a") as f:
        f.write(f"{utcnow()} {line}\n")


# ---- the checks ----

def opts(args, name):
    """every value of --name V / --name=V in args"""
    out = []
    for i, a in enumerate(args):
        if a == name and i + 1 < len(args):
            out.append(args[i + 1])
        elif a.startswith(name + "="):
            out.append(a.split("=", 1)[1])
    return out


def as_hz(v):
    x = float(v)
    return int(round(x * 1e6)) if x < 10_000 else int(round(x))


def claim_hz(job):
    f = job.get("freq_mhz", 440.850)
    return None if f == "bench" else as_hz(f)


def jeff_ok_table(job):
    """tools/bench_jeff_ok.py (one job's OK'd frequency outside 70 cm): beside the runner, else from
    the job's checkout (a runner that self-updated with an older file list has no copy); None: none"""
    for d in (HERE, os.path.join(job_checkout(job), "tools")):
        p = os.path.join(d, "bench_jeff_ok.py")
        if os.path.isfile(p):
            spec = importlib.util.spec_from_file_location("bench_jeff_ok", p)
            m = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(m)
            return m
    return None


def check_tx_hz(job, hz, what, problems, rig="pluto"):
    if not kb.in_band(hz):
        jo = jeff_ok_table(job)
        ok = jo and (jo.allows(job.get("id"), hz, rig=rig) or               # one job, one frequency, his OK (bench_jeff_ok.py)
                     (rig == "pluto" and getattr(jo, "channel", lambda h, s=0: None)(
                         hz, getattr(jo, "CHANNEL_SPAN_HZ", 0))))
        if ok:
            if claim_hz(job) is not None:
                problems.append(f"{what}: {kb.mhz(hz)} under Jeff's OK needs the whole bench (freq_mhz \"bench\")")
            return
        problems.append(f"{what}: {hz} Hz is outside 430.010-449.990 MHz")
        return
    c = claim_hz(job)
    if c is not None and abs(hz - c) >= kb.GUARD_HZ:
        problems.append(f"{what}: {kb.mhz(hz)} is outside the job's claim ({kb.mhz(c)}, 100 kHz guard)")


def check_args(args, rs, what, problems):
    """no /dev paths, no keys, no rigctld elsewhere; every path-looking argument under rs"""
    if not isinstance(args, list) or not all(isinstance(a, str) for a in args):
        problems.append(f"{what}: args must be a list of strings")
        return False
    for a in args:
        v = a.split("=", 1)[1] if a.startswith("--") and "=" in a else a
        if "/dev/" in v or "ttyUSB" in v or "ttyACM" in v:
            problems.append(f"{what}: '{a}': no device paths in a job (the runner finds the ports)")
        elif v.startswith(("/", "~")) and not under(v, rs):
            problems.append(f"{what}: '{a}' is outside ~/blowfang-work and the checkout")
    for bad in ("--key-file", "--port", "--south-of-line-a", "--aura", "--trigger", "--manual", "--uri"):
        if any(a == bad or a.startswith(bad + "=") for a in args):
            problems.append(f"{what}: {bad} is the runner's to set, not the job's")
    for r in opts(args, "--rigctld"):
        if r not in ("localhost:4532", "127.0.0.1:4532"):
            problems.append(f"{what}: --rigctld {r}: the bench's rigctld only")
    return True


def staged_file(step, field, rs, what, problems, need_sha=True):
    p = step.get(field)
    if not isinstance(p, str) or not p:
        problems.append(f"{what}: needs {field}")
        return None
    p = os.path.realpath(os.path.expanduser(p))
    if not under(p, rs):
        problems.append(f"{what}: {field} {p} is outside ~/blowfang-work and the checkout (stage it there)")
        return None
    if not os.path.exists(p):
        problems.append(f"{what}: {field} {p} does not exist")
        return None
    if need_sha:
        want = str(step.get("sha256", "")).lower()
        if not HEX_RE.match(want):
            problems.append(f"{what}: needs sha256 (64 hex) of {field}")
        elif os.path.isfile(p) and sha256(p) != want:
            problems.append(f"{what}: {p} sha256 differs from the job's (a different file was staged)")
    return p


def never_flash(commit):
    c = (commit or "").lower()
    return any(c.startswith(n) or (len(c) >= 7 and n.startswith(c)) for n in NEVER_FLASH)


def check_commit(step, what, problems, also=()):
    c = step.get("commit")
    if not isinstance(c, str) or not re.match(r"^[0-9a-f]{7,40}$", c):
        problems.append(f"{what}: needs commit (the source commit, 7+ hex) so the never-flash list can be checked")
        return
    for x in (c,) + tuple(also):
        if x and never_flash(x.split("-")[0]):
            problems.append(f"{what}: {x} is on the never-flash list ({', '.join(NEVER_FLASH)})")


def read_key():
    """the module key's 16 bytes: the file holds 32 hex digits (modem/k6mod.py new_key/read_key)"""
    try:
        k = bytes.fromhex(open(key_path()).read().strip())
    except (OSError, ValueError, UnicodeDecodeError):
        return None
    return k if len(k) == 16 else None


def check_image_keys(data, what, problems, want_keyed):
    """want_keyed: the image itself must carry our key (k6_update flashes it as it is);
    else k6_install keys it: our key, or the placeholder it writes our key over"""
    key = read_key()
    if key is None:
        problems.append(f"{what}: no module key (32 hex digits) at {key_path()}")
        return
    n_key, n_ph = data.count(key), data.count(PLACEHOLDER)
    if want_keyed:
        if n_ph or n_key != 1:
            problems.append(f"{what}: not the keyed build (key {n_key}x, placeholder {n_ph}x): key it with"
                            " modem.k6 keyimage first")
    elif not (n_key == 1 and n_ph == 0) and not (n_ph == 1 and n_key == 0):
        problems.append(f"{what}: keyed with another key or no module loader (key {n_key}x, placeholder {n_ph}x)")


def check_bundle(step, d, what, problems):
    try:
        m = json.load(open(os.path.join(d, "manifest.json")))
    except (OSError, ValueError) as e:
        problems.append(f"{what}: no readable manifest.json in {d} ({e})")
        return None
    want = str(step.get("manifest_sha256", "")).lower()
    if not HEX_RE.match(want):
        problems.append(f"{what}: needs manifest_sha256 (the bundle's manifest.json)")
    elif sha256(os.path.join(d, "manifest.json")) != want:
        problems.append(f"{what}: manifest.json sha256 differs from the job's")
    for name, h in (m.get("sha256") or {}).items():
        p = os.path.join(d, name)
        if not os.path.isfile(p) or sha256(p) != h:
            problems.append(f"{what}: {name} doesn't match the bundle's manifest")
    img = os.path.join(d, m.get("image", "aura-voice-explore.bin"))
    if os.path.isfile(img):
        check_image_keys(open(img, "rb").read(), what, problems, want_keyed=False)
    check_commit(step, what, problems, also=(m.get("build", ""),))
    b = (m.get("build") or "").split("-")[0]
    c = step.get("commit") or ""
    if b and c and not (b.startswith(c) or c.startswith(b)):
        problems.append(f"{what}: the bundle was built from {b}, the job says {c}")
    return m


def check_voice_take(job, i, step, rs, what, problems):
    """voice.take: its limits, and its ident checked as the same pluto cw step would be"""
    sec = step.get("seconds")
    if isinstance(sec, bool) or not isinstance(sec, (int, float)) or not 0 < sec <= VOICE_TAKE_MAX_S:
        problems.append(f"{what}: seconds 1..{VOICE_TAKE_MAX_S} (the most, armed included)")
    f = step.get("file")
    if not isinstance(f, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+\.wav", f) or f.startswith("."):
        problems.append(f"{what}: file is a plain NAME.wav in the job's run folder")
    idle = step.get("idle_s", 60)
    if isinstance(idle, bool) or not isinstance(idle, (int, float)) or not \
            VOICE_TAKE_IDLE_S[0] <= idle <= VOICE_TAKE_IDLE_S[1]:
        problems.append(f"{what}: idle_s {VOICE_TAKE_IDLE_S[0]}..{VOICE_TAKE_IDLE_S[1]}")
    hz, gain = step.get("cw_hz"), step.get("cw_gain", -10)
    if isinstance(hz, bool) or not isinstance(hz, int) or isinstance(gain, bool) or not isinstance(gain, (int, float)):
        problems.append(f"{what}: cw_hz (the Pluto's ident, Hz) and cw_gain (dB) are numbers")
    else:
        sub = []
        check_step(job, i, {"do": "pluto", "args": voice_take_ident(step)}, rs, sub)
        problems += [p.replace("(pluto)", "(voice.take's ident)") for p in sub]
    f = step.get("module_log", "k6mod.log")
    if not isinstance(f, str) or "/" in f or f.startswith("."):
        problems.append(f"{what}: module_log is a plain name in the job's run folder")
    for k in ("module_ready", "module_exit"):
        if k == "module_ready" and not isinstance(step.get(k), str):
            problems.append(f"{what}: module_ready: the radio's line that its module runs (a regex);"
                            " the take is armed only once it shows")
            continue
        try:
            re.compile(step.get(k, VOICE_TAKE_EXIT))
        except (re.error, TypeError):
            problems.append(f"{what}: {k} is not a regex")
    r = step.get("ready_s", 90)
    if isinstance(r, bool) or not isinstance(r, (int, float)) or not VOICE_TAKE_READY_S[0] <= r <= VOICE_TAKE_READY_S[1]:
        problems.append(f"{what}: ready_s {VOICE_TAKE_READY_S[0]}..{VOICE_TAKE_READY_S[1]}")
    if step.get("args"):
        problems.append(f"{what}: takes no args")
    if step.get("background"):
        problems.append(f"{what}: runs in the foreground (the job goes on once the take is DONE)")


def voice_take_ident(step):
    return ["cw", "AG7EW", "--hz", str(step["cw_hz"]), "--gain", f"{step.get('cw_gain', -10):g}"]


def check_step(job, i, step, rs, problems):
    what = f"step {i + 1}"
    if not isinstance(step, dict) or step.get("do") not in STEP_TIMEOUT:
        problems.append(f"{what}: 'do' must be one of {', '.join(STEP_TIMEOUT)}")
        return
    do = step["do"]
    what = f"step {i + 1} ({do})"
    t = step.get("timeout", STEP_TIMEOUT[do])
    if not isinstance(t, (int, float)) or not 0 < t <= max(STEP_TIMEOUT[do], 3600) * 2:
        problems.append(f"{what}: timeout out of range")
    args = step.get("args", [])
    if not check_args(args, rs, what, problems):
        return
    if do == "k6.install":
        d = staged_file(step, "bundle", rs, what, problems, need_sha=False)
        if d:
            check_bundle(step, d, what, problems)
        for a in args:
            if a not in ("--verify", "--no-backup"):
                problems.append(f"{what}: only --verify and --no-backup (an update; new radios need Jeff's hands)")
    elif do in ("k6.flash", "k6.update"):
        p = staged_file(step, "image", rs, what, problems)
        if p and os.path.isfile(p):
            check_image_keys(open(p, "rb").read(), what, problems, want_keyed=do == "k6.update")
        check_commit(step, what, problems)
        if args:
            problems.append(f"{what}: takes no args")
        if do == "k6.update":
            check_tx_hz(job, kb.PAGER_HZ, what + " (the reset packet goes on 440.850)", problems)
            ic7100_limits(job, what, problems)
    elif do == "k6.upload":
        staged_file(step, "module", rs, what, problems, need_sha=bool(step.get("sha256")) or
                    not str(step.get("module", "")).endswith(".c"))
        for f in opts(args, "--freq") or [str(kb.PAGER_HZ)]:
            check_tx_hz(job, as_hz(f), what, problems)
        via = (opts(args, "--via") or ["ic7100"])[-1]
        if (opts(args, "--listen") or ["ic7100"])[-1] == "log" and (via != "pluto" or not opts(args, "--log")):
            problems.append(f"{what}: --listen log needs --via pluto and --log (the job's K6 logger file)")
        if via == "pluto":
            for g in opts(args, "--pluto-gain"):
                if float(g) > PLUTO_GAIN_MAX:
                    problems.append(f"{what}: --pluto-gain {g} is above {PLUTO_GAIN_MAX:g} dB")
            check_pluto_checkout(job, what, problems)
        ic7100_limits(job, what, problems)
    elif do == "pluto.fw":                   # images pinned by sha256 in pluto_fw.py itself
        if not args or args[0] not in PLUTO_FW_SUBS:
            problems.append(f"{what}: args[0] must be one of {', '.join(PLUTO_FW_SUBS)}")
        elif "--as" in args:
            problems.append(f"{what}: --as is the runner's to set")
        elif step.get("background"):
            problems.append(f"{what}: never in the background")
    elif do == "pluto.flash":
        if len(args) != 2 or any(a.startswith("-") for a in args):
            problems.append(f"{what}: args are IMAGE.itb BACKUPDIR (a pinned FIT and pluto.fw backup's folder)")
        elif step.get("background"):
            problems.append(f"{what}: never in the background")
    elif do == "pluto.ble":
        check_pluto_ble(job, step, what, problems)
    elif do == "ble.kiss":
        check_ble_kiss(job, step, what, problems)
    elif do == "ble.kbd":
        check_ble_kbd(job, step, what, problems)
    elif do == "ble.bms":
        check_ble_bms(job, step, what, problems)
    elif do == "bt.hf":
        check_bt_hf(job, step, what, problems)
    elif do in ("tnc.serve", "tnc.plain"):
        check_tnc(job, step, what, problems)
    elif do == "pluto":
        if not args or args[0] not in PLUTO_SUBS:
            problems.append(f"{what}: args[0] must be one of {', '.join(PLUTO_SUBS)}")
            return
        if "--as" in args:
            problems.append(f"{what}: --as is the runner's to set")
        if "--jeff-ok" in args:
            problems.append(f"{what}: --jeff-ok is the runner's to set")
        if args[0] == "parrot":
            if "--save" in args:
                problems.append(f"{what}: parrot --save is for a local run, not a job")
            for m in opts(args, "--minutes") or ["20"]:
                if float(m) > PARROT_MAX_MIN:
                    problems.append(f"{what}: parrot --minutes {m} is over {PARROT_MAX_MIN}")
            if "--hz" not in args:
                problems.append(f"{what}: parrot needs --hz (its channel, inside the job's claim)")
        if args[0] == "adv":                 # Bluetooth LE style packets (pluto_bench checks the name)
            if "--hz" not in args:
                problems.append(f"{what}: adv needs --hz (its frequency, inside the job's claim or OK)")
            for sec in opts(args, "--seconds") or ["60"]:
                if not 0 < float(sec) <= ADV_MAX_S:
                    problems.append(f"{what}: adv --seconds {sec} is over {ADV_MAX_S}")
            if "--rf-off" in args:
                problems.append(f"{what}: adv takes no --rf-off in a job")
            if not os.path.isfile(os.path.join(job_checkout(job), "tools", "pluto_ble.py")):
                problems.append(f"{what}: the checkout has no tools/pluto_ble.py")
        if args[0] == "fstv":                # fast-scan TV, 13 cm under an OK (pluto_bench checks the band)
            if "--hz" not in args:
                problems.append(f"{what}: fstv needs --hz (the picture's carrier, inside the job's OK)")
            for sec in opts(args, "--seconds") or ["60"]:
                if not 0 < float(sec) <= FSTV_MAX_S:
                    problems.append(f"{what}: fstv --seconds {sec} is over {FSTV_MAX_S}")
            if "--rf-off" in args:
                problems.append(f"{what}: fstv takes no --rf-off in a job")
            for amp in opts(args, "--amp"):
                try:
                    bad = not 0 < float(amp) <= FSTV_AMP_MAX
                except ValueError:
                    bad = True
                if bad:
                    problems.append(f"{what}: fstv --amp {amp} is not 0..{FSTV_AMP_MAX}")
            for o in opts(args, "--out"):
                if "/" in o or o.startswith("."):
                    problems.append(f"{what}: fstv --out is a plain PREFIX in the job's run folder")
            for v in opts(args, "--video"):
                if not (v.startswith(("/", "~")) and under(os.path.realpath(os.path.expanduser(v)), [os.path.realpath(work())])):
                    problems.append(f"{what}: fstv --video is a file in the job's folder (job:CLIP.npz)")
            if not os.path.isfile(os.path.join(job_checkout(job), "tools", "pluto_fstv.py")):
                problems.append(f"{what}: the checkout has no tools/pluto_fstv.py")
        if args[0] == "datv":                # digital fast-scan TV (OFDM), 13 cm under an OK (pluto_bench checks the band)
            if "--hz" not in args:
                problems.append(f"{what}: datv needs --hz (the signal's middle, inside the job's OK)")
            for sec in opts(args, "--seconds") or ["60"]:
                if not 0 < float(sec) <= FSTV_MAX_S:
                    problems.append(f"{what}: datv --seconds {sec} is over {FSTV_MAX_S}")
            if "--rf-off" in args:
                problems.append(f"{what}: datv takes no --rf-off in a job")
            for amp in opts(args, "--amp"):
                try:
                    bad = not 0 < float(amp) <= FSTV_AMP_MAX
                except ValueError:
                    bad = True
                if bad:
                    problems.append(f"{what}: datv --amp {amp} is not 0..{FSTV_AMP_MAX}")
            for o in opts(args, "--out"):
                if "/" in o or o.startswith("."):
                    problems.append(f"{what}: datv --out is a plain PREFIX in the job's run folder")
            for v in opts(args, "--video"):
                if not (v.startswith(("/", "~")) and under(os.path.realpath(os.path.expanduser(v)), [os.path.realpath(work())])):
                    problems.append(f"{what}: datv --video is a file in the job's folder (job:CLIP.npz)")
            if not os.path.isfile(os.path.join(job_checkout(job), "tools", "pluto_datv.py")):
                problems.append(f"{what}: the checkout has no tools/pluto_datv.py")
        if args[0] == "chan":                # receive only; the binary's hash is checked by pluto_bench
            for sec in opts(args, "--seconds") or ["60"]:
                if float(sec) > CHAN_MAX_S:
                    problems.append(f"{what}: chan --seconds {sec} is over {CHAN_MAX_S}")
        if args[0] == "sotto":               # the same, for tools/pluto_sotto/ (its 0 is "until Ctrl-C")
            for sec in opts(args, "--seconds") or ["600"]:
                if not 0 < float(sec) <= CHAN_MAX_S:
                    problems.append(f"{what}: sotto --seconds {sec} is not 1..{CHAN_MAX_S}")
        if args[0] == "cue":
            if "--hz" not in args or "--listen-hz" not in args:
                problems.append(f"{what}: cue needs --hz and --listen-hz (inside the job's claim)")
            for f in opts(args, "--listen-hz"):
                check_tx_hz(job, as_hz(f), what, problems)
            for ws in opts(args, "--wait-s") or ["900"]:
                if float(ws) > CUE_MAX_S:
                    problems.append(f"{what}: cue --wait-s {ws} is over {CUE_MAX_S}")
            # --repeat N --gap-s G: the WAV N times after the call (each up to CUE_SEND_S with its
            # ID), all inside the step's time with the wait
            try:
                rep = int((opts(args, "--repeat") or ["1"])[-1])
                gap = float((opts(args, "--gap-s") or ["20"])[-1])
                ws = float((opts(args, "--wait-s") or ["900"])[-1])
            except ValueError:
                problems.append(f"{what}: cue --repeat is whole, --gap-s and --wait-s numbers")
            else:
                if not 1 <= rep <= CUE_REPEAT_MAX or not 0 <= gap <= CUE_GAP_MAX_S:
                    problems.append(f"{what}: cue --repeat 1..{CUE_REPEAT_MAX}, --gap-s 0..{CUE_GAP_MAX_S}")
                elif ws + rep * CUE_SEND_S + (rep - 1) * gap > STEP_TIMEOUT["pluto"] - 40:
                    problems.append(f"{what}: cue --wait-s plus {rep} sends of up to {CUE_SEND_S} s and their gaps"
                                    f" is over the step's {STEP_TIMEOUT['pluto']} s")
        if args[0] == "tnc":                 # the far end of a link through a Mini (tools/pluto_minilink.py)
            for k, lim in (("--kiss-port", TNC_KISS_PORTS), ("--cmd-port", TNC_CMD_PORTS)):
                v = opts(args, k)
                if len(v) != 1 or not v[0].isdigit() or not lim[0] <= int(v[0]) <= lim[1]:
                    problems.append(f"{what}: tnc {k} must be given once, {lim[0]}..{lim[1]} (the bench's own ports;"
                                    " never Ragtime's own 8100 and 8300)")
            for m in opts(args, "--minutes") or ["10"]:
                if float(m) > PARROT_MAX_MIN:
                    problems.append(f"{what}: tnc --minutes {m} is over {PARROT_MAX_MIN}")
            for o in opts(args, "--out"):
                if "/" in o or o.startswith(".") or not o.endswith(".json"):
                    problems.append(f"{what}: tnc --out is a plain NAME.json in the job's run folder")
            if "--rf-off" in args or "--rate" in args:
                problems.append(f"{what}: tnc takes no --rf-off or --rate in a job")
            if not os.path.isfile(os.path.join(job_checkout(job), "tools", "pluto_minilink.py")):
                problems.append(f"{what}: the checkout has no tools/pluto_minilink.py (main from 2026-12-08)")
        if args[0] == "relay":               # 70 cm out, a repeater's output in (pluto_bench checks the band)
            check_relay(job, args, what, problems)
        if step.get("background") and args[0] not in ("rx", "tnc"):
            problems.append(f"{what}: only a Pluto rx (receive) or tnc (the link's modem) may run in the background")
        if args[0] in PLUTO_TX:
            for f in opts(args, "--hz") or [str(kb.PAGER_HZ)]:
                check_tx_hz(job, as_hz(f), what, problems)
            for o in opts(args, "--offset-hz"):
                if abs(float(o)) > 50_000:
                    problems.append(f"{what}: --offset-hz {o} is over 50 kHz")
            gains = [float(g) for g in opts(args, "--gain")]
            for gs in opts(args, "--gains"):
                gains += [float(g) for g in gs.split(",") if g.strip()]
            top = PLUTO_GAIN_MAX
            hzs = [as_hz(f) for f in opts(args, "--hz")]
            jo = jeff_ok_table(job) if hzs and not any(kb.in_band(h) for h in hzs) else None
            if jo is not None and hasattr(jo, "gain_cap"):   # an OK outside 70 cm may raise it for its job
                top = jo.gain_cap(job.get("id"), PLUTO_GAIN_MAX)
            if jo is not None and hasattr(jo, "channel_gain_cap"):   # a standing channel's own cap
                top = max(top, min(jo.channel_gain_cap(h, PLUTO_GAIN_MAX) for h in hzs))
            for g in gains:
                if g > top:
                    problems.append(f"{what}: gain {g:g} dB is above {top:g} dB")
        check_pluto_checkout(job, what, problems)
    elif do == "sim.soapyfang":
        check_soapyfang(args, what, problems)
        if step.get("background"):
            problems.append(f"{what}: never in the background (it holds the Pluto for its minutes)")
    elif do == "ic7100":
        if not args or args[0] not in IC7100_SUBS:
            problems.append(f"{what}: args[0] must be one of {', '.join(IC7100_SUBS)}")
            return
        if "--no-id" in args or "--as" in args or "--jeff-ok" in args:
            problems.append(f"{what}: no --no-id, --as or --jeff-ok")
        if args[0] == "send":
            if len(args) < 2 or not under(args[1], rs) or not os.path.isfile(os.path.expanduser(args[1])):
                problems.append(f"{what}: send needs a staged WAV under ~/blowfang-work")
            fs = opts(args, "--freq")
            if not fs:
                problems.append(f"{what}: send needs --freq HZ (the rig must read it)")
            for m in opts(args, "--max-s"):
                if float(m) > 180:
                    problems.append(f"{what}: --max-s {m} is over 180")
        else:
            fs = opts(args, "--freq") or ([str(kb.PAGER_HZ)] if args[0] == "stop" else [])
        for f in fs:
            check_tx_hz(job, as_hz(f), what, problems, rig="ic7100")
        ic7100_limits(job, what, problems)
    elif do == "ic7100.tune":
        hz = step.get("hz")
        if not isinstance(hz, int):
            problems.append(f"{what}: needs hz (int)")
        else:
            check_tx_hz(job, hz, what, problems, rig="ic7100")
        if step.get("mode", "PKTFM") not in ("PKTFM", "FM") + ic7100_ok_modes(job, hz):
            problems.append(f"{what}: mode PKTFM or FM only (or the mode of Jeff's OK for this job and hz)")
        ic7100_limits(job, what, problems, keys=False)
    elif do == "ic7100.power0":
        pass
    elif do == "ic7100.af":
        lv = step.get("level")
        if lv != "restore" and not (isinstance(lv, (int, float)) and 0 <= lv <= IC7100_AF_MAX):
            problems.append(f"{what}: level 0..{IC7100_AF_MAX:g}, or \"restore\" (the level before the job's first ic7100.af)")
    elif do == "ic7100.rec":
        sec = step.get("seconds")
        if isinstance(sec, bool) or not isinstance(sec, (int, float)) or not 0 < sec <= IC7100_REC_MAX_S:
            problems.append(f"{what}: seconds 1..{IC7100_REC_MAX_S}")
        f = step.get("file")
        if not isinstance(f, str) or not re.fullmatch(r"[A-Za-z0-9_.-]+\.wav", f) or f.startswith("."):
            problems.append(f"{what}: file is a plain NAME.wav in the job's run folder")
        if args:
            problems.append(f"{what}: takes no args")
        if step.get("no_operator") is not True:
            problems.append(f"{what}: a take where someone talks or keys by hand uses voice.take (the level"
                            " trigger and the Pluto's ident, Jeff 2026-12-25); a plain recording says"
                            " \"no_operator\": true")
    elif do == "voice.take":
        check_voice_take(job, i, step, rs, what, problems)
    elif do == "ic7100.tot":
        m = step.get("minutes")
        if isinstance(m, bool) or m not in IC7100_TOT_MINUTES:
            problems.append(f"{what}: minutes one of {', '.join(map(str, IC7100_TOT_MINUTES))} (0 = off), "
                            "or \"read\"")
    if "radio" in step and do in KDH_STEPS:
        if step["radio"] not in KDH_RADIOS:
            problems.append(f"{what}: radio: one of {', '.join(KDH_RADIOS)} (the KDH bootloader's radios)")
    elif "radio" in step and do not in ("mod.run", "mod.air", "radio.identify") \
            and (do not in CABLE_PICK or step["radio"] not in CABLE_ENV):
        problems.append(f"{what}: radio ({', '.join(CABLE_ENV)}) only on {' and '.join(CABLE_PICK)}")
    if do == "logger":
        s = step.get("seconds")
        if not isinstance(s, (int, float)) or not 0 < s <= LOGGER_MAX_S:
            problems.append(f"{what}: seconds 1..{LOGGER_MAX_S}")
        f = step.get("file", "k6.log")
        if not isinstance(f, str) or "/" in f or f.startswith("."):
            problems.append(f"{what}: file is a plain name in the job's run folder")
    elif do == "arm":
        f = step.get("file", "k6.log")
        if not isinstance(f, str) or "/" in f or f.startswith("."):
            problems.append(f"{what}: file is a plain name in the job's run folder")
        s = step.get("seconds", ARM_MAX_S)
        if not isinstance(s, (int, float)) or not 10 <= s <= ARM_MAX_S:
            problems.append(f"{what}: seconds 10..{ARM_MAX_S} (the longest wait for the go)")
        r = step.get("ready_s", ARM_READY_S)
        if not isinstance(r, (int, float)) or not 10 <= r <= ARM_READY_S:
            problems.append(f"{what}: ready_s 10..{ARM_READY_S}")
        if step.get("until", "go") not in ("ready", "go"):
            problems.append(f"{what}: until is ready or go")
    elif do == "wait":
        if "pattern" in step:
            f = step.get("file", "k6.log")
            if not isinstance(f, str) or "/" in f:
                problems.append(f"{what}: file is a plain name in the job's run folder")
            try:
                re.compile(step["pattern"])
            except (re.error, TypeError):
                problems.append(f"{what}: pattern is not a regex")
        s = step.get("seconds", 0)
        if not isinstance(s, (int, float)) or not 0 <= s <= WAIT_MAX_S:
            problems.append(f"{what}: seconds 0..{WAIT_MAX_S}")
    elif do == "decode":
        check_decode(job, step, what, problems)
    elif do == "uv380.cmd":
        if not args:
            problems.append(f"{what}: args: the commands, such as [\"listen 0\", \"power 0\", \"zero 2\"]")
        for c in args:
            check_uv380_cmd(job, c, what, problems)
    elif do == "uv380.send":
        if args:
            problems.append(f"{what}: takes no args (the runner sends the checkout's txreq.c)")
        if not os.path.isfile(os.path.join(job_sources(job), *UV380_SEND_MODULE)):
            problems.append(f"{what}: the checkout has no {'/'.join(UV380_SEND_MODULE)}")
    elif do == "uv380.m17":
        if len(args) != 1 or args[0] not in UV380_M17_PLANS:
            problems.append(f"{what}: args: one plan, {' or '.join(UV380_M17_PLANS)} (the checkout's"
                            " c6m17tx_PLAN.c)")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv380_m17_module(args[0]))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv380_m17_module(args[0]))}")
    elif do == "uv380.ysf":
        if len(args) != 1 or not isinstance(args[0], str) or args[0] not in UV380_YSF_PLANS:
            problems.append(f"{what}: args: one plan, {' or '.join(UV380_YSF_PLANS)} (the checkout's"
                            " c6ysftx_PLAN.c)")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv380_ysf_module(args[0]))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv380_ysf_module(args[0]))}")
    elif do == "uv380.voice":
        if len(args) != 1 or not isinstance(args[0], str) or args[0] not in UV380_VOICE_PLANS:
            problems.append(f"{what}: args: one plan, {', '.join(UV380_VOICE_PLANS)} (the checkout's"
                            " c6vcheck.c / c6dvtx*.c)")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv380_voice_module(args[0]))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv380_voice_module(args[0]))}")
    elif do == "uv380.sotto":
        if not (1 <= len(args) <= 2 and args[0] in UV380_SOTTO_AIRS and args[1:] in ([], ["dry"])):
            problems.append(f"{what}: args: one of {', '.join(UV380_SOTTO_AIRS)}, then \"dry\" or nothing"
                            " (the checkout's c6sotto_AIR[_dry].c)")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv380_sotto_module(args))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv380_sotto_module(args))}")
    elif do == "uv380.air":
        if not (args and args[0] in UV380_AIR_AIRS and args[1:] in UV380_AIR_EXTRAS):
            problems.append(f"{what}: args: one of {', '.join(UV380_AIR_AIRS)}, then \"test\","
                            " \"dry\", both (in that order) or nothing")
    elif do == "uv380.rx":
        if len(args) != 1 or not isinstance(args[0], str) or args[0] not in UV380_RX_PLANS:
            problems.append(f"{what}: args: one plan, {', '.join(UV380_RX_PLANS)} (the checkout's"
                            " receive-only c6fmtap.c, c6fmtap_1c.c, c6phyrx.c, ...)")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv380_rx_module(args[0]))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv380_rx_module(args[0]))}")
    elif do == "uv21.mod":
        if not (args and all(isinstance(a, str) for a in args) and UV21_MOD_RE.match(args[0])):
            problems.append(f"{what}: args: a module's name in radios/uv21/mod (regsweep for"
                            " regsweep.c), then NAME=number settings")
        elif not os.path.isfile(os.path.join(job_sources(job), *uv21_module(args[0]))):
            problems.append(f"{what}: the checkout has no {'/'.join(uv21_module(args[0]))}")
        else:
            if len(args) - 1 > UV21_MOD_DEFINES:
                problems.append(f"{what}: {UV21_MOD_DEFINES} settings at most")
            for d in args[1:]:
                if not UV21_MOD_DEFINE.fullmatch(d):
                    problems.append(f"{what}: {d!r}: NAME=number or NAME=n1,n2,... (hex or decimal)")
        if step.get("background") and args[:1] != [] and args[0] not in UV21_RX_BG:
            problems.append(f"{what}: only a receive-only module ({', '.join(UV21_RX_BG)}) may run in"
                            " the background")
    elif do == "mod.air" and step.get("radio") not in MOD_AIR_RADIOS:
        problems.append(f"{what}: radio must be one of {', '.join(MOD_AIR_RADIOS)} (the K6: k6.upload; "
                        "the UV-380: uv380.air)")
    elif do == "mod.air" and '"air"' not in open(os.path.join(job_checkout(job), "modem", "uv21mod.py")).read():
        problems.append(f"{what}: the checkout's modem/uv21mod.py has no air command (before 2026-11-30)")
    elif do in ("mod.run", "mod.air"):
        r = step.get("radio")
        if r not in MOD_RUN_RADIOS:
            problems.append(f"{what}: radio must be one of {', '.join(MOD_RUN_RADIOS)}")
        elif r not in MOD_RUN_DIRS:
            problems.append(f"{what}: the {r} image has no RAM module loader yet")
        elif not (args and all(isinstance(a, str) for a in args) and UV21_MOD_RE.match(args[0])):
            problems.append(f"{what}: args: a module's name in {'/'.join(MOD_RUN_DIRS[r])} (hello for"
                            " hello.c), then NAME=number settings")
        elif not os.path.isfile(os.path.join(job_sources(job), *mod_run_module(step))):
            problems.append(f"{what}: the checkout has no {'/'.join(mod_run_module(step))}")
        else:
            if r == "uv380" and args[0] + ".c" not in MOD_RUN_UV380:
                problems.append(f"{what}: on the UV-380 only a module that never keys: "
                                f"{', '.join(m[:-2] for m in MOD_RUN_UV380)} (the uv380.* send steps key it)")
            if len(args) > 1 and r not in MOD_RUN_DEFINES:
                problems.append(f"{what}: the {r} module build takes no NAME=number settings")
            if len(args) - 1 > UV21_MOD_DEFINES:
                problems.append(f"{what}: {UV21_MOD_DEFINES} settings at most")
            for d in args[1:]:
                if not UV21_MOD_DEFINE.fullmatch(d):
                    problems.append(f"{what}: {d!r}: NAME=number or NAME=n1,n2,... (hex or decimal)")
            sec = step.get("seconds", MOD_RUN_S[r])
            if do == "mod.air":
                if "seconds" in step or step.get("background"):
                    problems.append(f"{what}: builds the WAV only: no seconds, never in the background")
            elif not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 1 <= sec <= MOD_RUN_MAX_S[r]:
                problems.append(f"{what}: seconds 1-{MOD_RUN_MAX_S[r]} (how long to wait for the module's return)")
            elif not step.get("background") and isinstance(t, (int, float)) and t < sec + 30 and sec > MOD_RUN_S[r]:
                problems.append(f"{what}: timeout must cover seconds plus 30 s")
            if "install" in step:      # k6 only: kept in a library slot over the cable, not run
                n = step["install"]
                if r != "k6" or do != "mod.run":
                    problems.append(f"{what}: install is the K6's (a library slot over its cable)")
                elif not isinstance(n, int) or isinstance(n, bool) or n not in K6_MODULE_SLOTS:
                    problems.append(f"{what}: install: a module slot, 0-8 or 16-31 (9-15 hold pages and decks)")
                elif step.get("background"):
                    problems.append(f"{what}: an install never runs in the background")
                elif not k6_install_checks_slot(job_checkout(job)):
                    problems.append(f"{what}: the checkout's k6_install.py installs without looking at what the slot"
                                    " holds (before 2026-12-28): merge main into it")
            if "replaces" in step:     # what the slot holds now; k6_install.py stops if it isn't that
                if "install" not in step:
                    problems.append(f"{what}: replaces is an install's (what its slot holds now)")
                elif not isinstance(step["replaces"], str) or not K6_REPLACES_RE.fullmatch(step["replaces"]):
                    problems.append(f"{what}: replaces: the slot's module by name, 1-12 characters as the K6's MENU"
                                    " shows it, or empty, unnamed or bad")
            if "quiet_on" in step:     # k6 only: PIG QUIET on the cable once a line matches (pigalarm.c)
                q = step["quiet_on"]
                if r != "k6" or do != "mod.run" or "install" in step:
                    problems.append(f"{what}: quiet_on is a running K6 module's (k6_install.py --quiet-on)")
                elif not isinstance(q, str) or not 1 <= len(q) <= 60:
                    problems.append(f"{what}: quiet_on: a regex of 1-60 characters for the module's line")
                else:
                    try:
                        re.compile(q)
                    except re.error:
                        problems.append(f"{what}: quiet_on: not a regex")
            if step.get("background") and not mod_run_bg(step):
                problems.append(f"{what}: only a receive-only module ({', '.join(UV21_RX_BG)}) may run in"
                                " the background on the UV-21")
    elif do == "uv21.tts":               # Sotto-Micro in the image says HZ (`um t`): speaker only, no RF
        if not (len(args) == 1 and isinstance(args[0], str) and args[0].isdigit()
                and 1_000_000 <= int(args[0]) <= 999_999_999) or step.get("background"):
            problems.append(f"{what}: args: HZ (1-999 MHz, decimal), the frequency it says; never in the background")
    elif do == "uv21.sotto":             # [S12] the port's own sotto 1200 receiver: it only listens
        if not (len(args) == 2 and all(isinstance(a, str) and a.isdigit() for a in args)
                and 136_000_000 <= int(args[0]) <= 520_000_000 and 0 <= int(args[1]) <= 600):
            problems.append(f"{what}: args: HZ (136-520 MHz) and SECONDS (1-600, or 0: armed, no timeout), decimal")
    elif do == "serial.list":
        if args or step.get("background"):
            problems.append(f"{what}: takes no args, never in the background")
    elif do == "serial.identify":
        if step.get("background") or not identify_args_ok(args):
            problems.append(f"{what}: only --save, --assign RADIO=PORT and --reassign ({', '.join(ASSIGN_RADIOS)}; PORT a"
                            " by-path or by-id name from serial.list), never in the background")
        sec = step.get("seconds", IDENTIFY_S)
        if not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 5 <= sec <= IDENTIFY_MAX_S:
            problems.append(f"{what}: seconds 5..{IDENTIFY_MAX_S}")
    elif do == "rt950.listen":
        if not USB_IDS_RE.fullmatch(str(step.get("cable", ""))):
            problems.append(f"{what}: cable: the programming cable's USB ids, such as 1a86:7523")
        sec = step.get("seconds", 30)
        if not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 5 <= sec <= RT950_LISTEN_MAX_S:
            problems.append(f"{what}: seconds 5..{RT950_LISTEN_MAX_S}")
        if args:
            problems.append(f"{what}: takes no args")     # (background is fine: it only reads)
    elif do == "rt950.keys":
        if not USB_IDS_RE.fullmatch(str(step.get("cable", ""))):
            problems.append(f"{what}: cable: the programming cable's USB ids, such as 1a86:7523")
        keys = step.get("keys")
        if not isinstance(keys, list) or not 1 <= len(keys) <= RT950_KEYS_MAX \
                or not all(isinstance(k, str) and RT950_KEY_RE.fullmatch(k) for k in keys):
            problems.append(f"{what}: keys: 1..{RT950_KEYS_MAX} of SURF's, k<c> a tap or l<c> held"
                            " (c one of 0-9 * # W X M N U D A B R S), or the glue's pokes"
                            " (p?, pE121, r167, t0, s10, w11303BE)")
        gap = step.get("gap_s", 5)
        sec = step.get("seconds", 60)
        if not isinstance(gap, (int, float)) or isinstance(gap, bool) or not 0.5 <= gap <= 60:
            problems.append(f"{what}: gap_s 0.5..60")
        elif not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 5 <= sec <= RT950_LISTEN_MAX_S:
            problems.append(f"{what}: seconds 5..{RT950_LISTEN_MAX_S}")
        elif isinstance(keys, list) and gap * len(keys) > sec:
            problems.append(f"{what}: seconds must cover every key (gap_s x keys)")
        if args or step.get("background"):
            problems.append(f"{what}: takes no args, never in the background")
    elif do == "rt950.files":
        if args or step.get("background"):
            problems.append(f"{what}: takes no args, never in the background")
    elif do == "rt950.flash":
        if not RT950_IMAGE_RE.fullmatch(str(step.get("image", ""))):
            problems.append(f"{what}: image: stock/NAME.BTF or ci-image/NAME.BTF (under ~/blowfang-work/rt950)")
        if not HEX_RE.match(str(step.get("sha256", ""))):
            problems.append(f"{what}: sha256: the image's, 64 lower-case hex")
        if not USB_IDS_RE.fullmatch(str(step.get("cable", ""))):
            problems.append(f"{what}: cable: the programming cable's USB ids, such as 1a86:7523")
        if args not in ([], ["--ptt"]) or step.get("background"):
            problems.append(f"{what}: only --ptt, never in the background")
        if "recovery" in step and not (isinstance(step["recovery"], str) and 0 < len(step["recovery"].strip()) <= 200):
            problems.append(f"{what}: recovery: why the radio can't print its battery first (1-200 characters)")
        if "wait_s" in step:
            w = step["wait_s"]
            if not isinstance(w, int) or isinstance(w, bool) or not RT950_WAIT_MIN_S <= w <= RT950_WAIT_MAX_S:
                problems.append(f"{what}: wait_s: whole seconds {RT950_WAIT_MIN_S}..{RT950_WAIT_MAX_S}")
            elif args != ["--ptt"]:
                problems.append(f"{what}: wait_s only with --ptt (it waits for the side-key bootloader)")
            elif step.get("timeout", STEP_TIMEOUT[do]) < w + RT950_UPLOAD_S:
                problems.append(f"{what}: timeout must cover wait_s plus {RT950_UPLOAD_S} s for the upload")
    elif do in ("mini.identify", "mini.diag", "mini.flash", "mini.system"):
        check_mini_step(step, what, problems)
    elif do == "mini.saver":
        check_mini_saver(step, what, problems)
    elif do == "mini.resident":
        check_mini_resident(job, step, what, problems)
    elif do == "k6.resident":
        check_k6_resident(job, step, what, problems)
    elif do == "radio.identify":
        check_identify(step, what, problems)
    elif do == "mini.stage":
        check_mini_stage(step, what, problems)
    elif do == "mini.next":
        check_mini_next(job, step, what, problems)
    elif do in ESP32_STEPS:
        check_esp32(job, step, rs, what, problems)
    elif do == "rt950.compare":
        if not ID_RE.match(str(step.get("backup", ""))):
            problems.append(f"{what}: backup: the id of an earlier rt950.read job")
        if "against" in step and not ID_RE.match(str(step["against"])):
            problems.append(f"{what}: against: another rt950.read job's id (left out: Stage A)")
        if args not in ([], ["--keys"]) or step.get("background"):
            problems.append(f"{what}: only --keys, never in the background")
    elif do in ("rt950.info", "rt950.read"):
        if not USB_IDS_RE.fullmatch(str(step.get("cable", ""))):
            problems.append(f"{what}: cable: the programming cable's USB ids, such as 1a86:7523 (serial.list shows them)")
        check_rt950_args(do, args, what, problems)
        if step.get("background"):
            problems.append(f"{what}: never in the background")
    elif do == "kplug.read":
        check_kplug_args(args, what, problems)
        if step.get("background"):
            problems.append(f"{what}: never in the background")
    elif do in ("kdh.probe", "kdh.dump", "kdh.console", "kdh.identify"):
        check_kdh_args(do, args, what, problems)
        if step.get("background") and not kdh_console_bg(step):
            problems.append(f"{what}: never in the background (only a kdh.console that sends nothing)")
    elif do == "kdh.flash":
        p = staged_file(step, "image", rs, what, problems)
        kr = step.get("radio", "uv21")
        app_max = KDH_RADIOS.get(kr, KDH_APP_MAX)
        if kr in KDH_IDENTIFY:            # no flash to a radio that hasn't said who it is
            why = step.get("recovery")
            before = [s for s in job["steps"][:i] if isinstance(s, dict)]
            if why is not None:
                if not (isinstance(why, str) and 0 < len(why.strip()) <= 200):
                    problems.append(f"{what}: recovery: why this radio can't be identified now, in a line")
            elif not any(s.get("do") == "kdh.identify" and s.get("radio", "uv21") == kr for s in before):
                problems.append(f"{what}: a {kr} flash needs a kdh.identify step for the {kr} before it in the"
                                " job (the radio must say who it is first), or \"recovery\": \"why\" for one"
                                " stuck in its bootloader")
            if not (isinstance(step.get("battery"), str) and 0 < len(step["battery"].strip()) <= 200):
                problems.append(f"{what}: battery: the {kr} can't tell its battery over the cable, so the step"
                                " carries what was seen (\"battery\": \"Jeff: full, on the charger\")")
        elif "recovery" in step:
            problems.append(f"{what}: recovery only on a radio that must be identified ({', '.join(KDH_IDENTIFY)})")
        if p and os.path.isfile(p) and not 0 < os.path.getsize(p) <= app_max:
            problems.append(f"{what}: image {p}: 1..{app_max} bytes (the app area)")
        check_commit(step, what, problems)
        check_kdh_args(do, args, what, problems)
        if step.get("background"):
            problems.append(f"{what}: never in the background")
    elif do == "uv380.flash":
        staged_file(step, "image", rs, what, problems)
        staged_file(step, "radio_tool", rs, what, problems, need_sha=False)
        check_commit(step, what, problems)
        if args:
            problems.append(f"{what}: takes no args")


# ---- the UV-5R Mini: the vendored GPL firmware's own tools on the Mini's cable ----
MINI_N39_SHA256 = "3de41f7a594b1bf2f16f2228809e387bcb3042cb0b9c0e5731f85402835db5fa"
MINI_STOCK_SHA256 = "054bddccd181b615b6f367179fada95f67b4f1b8611153e4f3d2836b86222772"
MINI_PINNED = {"n39": MINI_N39_SHA256,       # UV-5R_MINI_RADIO_MOD 743e0c1 firmware/mini-native-n39.ufw
               "stock": MINI_STOCK_SHA256}   # stock NRFB V0.05
MINI_KINDS = ("n39", "stock", "trial")
MINI_IMAGE_RE = re.compile(r"images/[A-Za-z0-9][A-Za-z0-9._-]{0,63}\.ufw")
MINI_N39_FILE = "images/mini-native-n39.ufw"
MINI_WAIT_MIN_S = 30
MINI_WAIT_MAX_S = 2400            # 40 min, as the other armed waits
MINI_FLASH_S = 420                # what an update needs once the radio answers (about 4 min)
MINI_PING_S = 4                   # one identify pass: 2 s of listening, then pings for this long


def mini_dir(*parts):
    return os.path.join(work(), "uv5rmini", *parts)


def mini_image_path(image):
    if image == "stock":
        return os.path.join(work(), "private", "uv5rmini", "stock-nrfb-v0.05.ufw")
    return mini_dir(*image.split("/"))


MINI_ASKS = (
    "id",
    "update",
    "watch",
    "grab",
    "tune",
    "rx",
    "mod",
    "stop",
    "store",
    "apps",
    "app",
)
MINI_APP_NAME_RE = re.compile(r"[A-Za-z0-9]{1,10}")
MINI_WATCH_MAX_S = 2400            # as the armed waits: the person may be a while getting to the radio
MINI_MOD_MAX_S = 2400              # a RAM module's run, at most: as the armed waits (a module that waits for a
#                                   person, as the keyboard host does for a keyboard, is read for its whole run)
# what a module step may expect: it returns, the watchdog ends it, or it is still running after its
# seconds and is left so (SURF as the radio's screen): a later job's "stop" ends that one
MINI_MOD_ENDS = ("end", "hung", "running")
MINI_HZ = (18_000_000, 660_000_000)   # where the Mini's system image tunes (receive only)


def check_mini_step(step, what, problems):
    do = step["do"]
    # a RAM module that is expected to return may run in the background while a Pluto send comes
    # (a level test): the system image cannot key the radio, whatever the module does
    mod_bg = do == "mini.system" and step.get("ask") == "mod" and step.get("expect", "end") == "end"
    if step.get("args"):
        problems.append(f"{what}: takes no args")
    if step.get("background") and not mod_bg:
        problems.append(f"{what}: never in the background (only a mini.system module that is expected to end)")
    if do == "mini.diag":
        return
    if do == "mini.system":
        if step.get("ask") not in MINI_ASKS:
            problems.append(f"{what}: ask: \"id\" (the image's report line), \"update\" (restart into the"
                            " update core), \"watch\" (the key changes for \"seconds\"), \"grab\" (the screen),"
                            " \"tune\" (receive on \"hz\"), \"rx\" (the level there), \"mod\" (run a RAM"
                            " \"module\"), \"stop\" (end the module that runs), \"store\" (keep a \"module\" as app"
                            " \"slot\" under \"name\", image 10), \"apps\" (list them) or \"app\" (run app \"slot\")")
        elif step["ask"] in ("store", "app"):
            slot = step.get("slot")
            if not isinstance(slot, int) or isinstance(slot, bool) or not 1 <= slot <= 7:
                problems.append(f"{what}: slot: the app's place, 1..7")
            if step["ask"] == "store":
                if not MINI_APP_NAME_RE.fullmatch(str(step.get("name", ""))):
                    problems.append(f"{what}: name: what the launcher shows, A-Z 0-9, 1..10 characters")
                if not (isinstance(step.get("module"), str) and step["module"].strip().endswith((".m5u", ".m5m"))):
                    problems.append(f"{what}: module: what radios/uv5rmini/tools/mini_mod.py build wrote (.m5u), or a"
                                    " signed .m5m")
                if not HEX_RE.match(str(step.get("sha256", ""))):
                    problems.append(f"{what}: sha256: the module file's, 64 lower-case hex")
                if ("data" in step) != ("data_sha256" in step) or ("data" in step and (
                        not isinstance(step["data"], str) or not HEX_RE.match(str(step["data_sha256"])))):
                    problems.append(f"{what}: data (a file of bytes, signed here) goes with its data_sha256")
                for k in ("seconds", "expect", "hz"):
                    if k in step:
                        problems.append(f"{what}: {k} not with ask \"store\"")
            else:
                w = step.get("seconds", 30)
                if step.get("expect", "end") not in MINI_MOD_ENDS:
                    problems.append(f"{what}: expect: \"end\", \"hung\" or \"running\"")
                if not isinstance(w, int) or isinstance(w, bool) or not 5 <= w <= MINI_MOD_MAX_S:
                    problems.append(f"{what}: seconds: whole seconds 5..{MINI_MOD_MAX_S} for the app's run")
                elif step.get("timeout", STEP_TIMEOUT[do]) < w + 30:
                    problems.append(f"{what}: timeout must cover seconds plus 30 s")
                for k in ("module", "name", "data", "hz"):
                    if k in step:
                        problems.append(f"{what}: {k} not with ask \"app\"")
        elif step["ask"] == "mod":
            w = step.get("seconds", 30)
            if not (isinstance(step.get("module"), str) and step["module"].strip().endswith((".m5u", ".m5m"))):
                problems.append(f"{what}: module: what radios/uv5rmini/tools/mini_mod.py build wrote (.m5u), or a"
                                " signed .m5m")
            if not HEX_RE.match(str(step.get("sha256", ""))):
                problems.append(f"{what}: sha256: the module file's, 64 lower-case hex")
            if step.get("expect", "end") not in MINI_MOD_ENDS:
                problems.append(f"{what}: expect: \"end\" (it returns), \"hung\" (the watchdog ends it) or"
                                " \"running\" (still running after its seconds, and left running)")
            if not isinstance(w, int) or isinstance(w, bool) or not 5 <= w <= MINI_MOD_MAX_S:
                problems.append(f"{what}: seconds: whole seconds 5..{MINI_MOD_MAX_S} for the module's run")
            elif step.get("timeout", STEP_TIMEOUT[do]) < w + 30:
                problems.append(f"{what}: timeout must cover seconds plus 30 s")
        elif "module" in step or "expect" in step or "slot" in step:
            problems.append(f"{what}: module, expect and slot only with ask \"mod\", \"store\" or \"app\"")
        elif step["ask"] == "tune":
            hz = step.get("hz")
            if not isinstance(hz, int) or isinstance(hz, bool) or not MINI_HZ[0] <= hz <= MINI_HZ[1]:
                problems.append(f"{what}: hz: where to receive, {MINI_HZ[0]}..{MINI_HZ[1]} Hz")
            if "seconds" in step:
                problems.append(f"{what}: seconds only with ask \"watch\" or \"mod\"")
        elif "hz" in step:
            problems.append(f"{what}: hz only with ask \"tune\"")
        elif step["ask"] == "watch":
            w = step.get("seconds")
            if not isinstance(w, int) or isinstance(w, bool) or not 10 <= w <= MINI_WATCH_MAX_S:
                problems.append(f"{what}: seconds: whole seconds 10..{MINI_WATCH_MAX_S} to watch the keys")
            elif step.get("timeout", STEP_TIMEOUT[do]) < w + 30:
                problems.append(f"{what}: timeout must cover seconds plus 30 s")
        elif "seconds" in step:
            problems.append(f"{what}: seconds only with ask \"watch\" or \"mod\"")
        return
    if "wait_s" in step:
        w = step["wait_s"]
        if not isinstance(w, int) or isinstance(w, bool) or not MINI_WAIT_MIN_S <= w <= MINI_WAIT_MAX_S:
            problems.append(f"{what}: wait_s: whole seconds {MINI_WAIT_MIN_S}..{MINI_WAIT_MAX_S}")
        elif do == "mini.flash" and step.get("via", "update") != "update":
            problems.append(f"{what}: wait_s only with via \"update\" (it waits for the keys-held power-on)")
        elif step.get("timeout", STEP_TIMEOUT[do]) < w + (MINI_FLASH_S if do == "mini.flash" else 30):
            problems.append(f"{what}: timeout must cover wait_s plus "
                            f"{MINI_FLASH_S if do == 'mini.flash' else 30} s")
    if do == "mini.identify":
        rec = step.get("recovery")
        if rec is not None and not (isinstance(rec, str) and 0 < len(rec.strip()) <= 200):
            problems.append(f"{what}: recovery: why the Mini can only answer in its update core (1-200 characters)")
        return
    if "recovery" in step:
        problems.append(f"{what}: recovery only on mini.identify")
    kind, image, sha = step.get("kind"), str(step.get("image", "")), str(step.get("sha256", ""))
    if kind not in MINI_KINDS:
        problems.append(f"{what}: kind: one of {', '.join(MINI_KINDS)}")
    if not (image == "stock" if kind == "stock" else MINI_IMAGE_RE.fullmatch(image)):
        problems.append(f"{what}: image: images/NAME.ufw under ~/blowfang-work/uv5rmini (kind stock: \"stock\")")
    if not HEX_RE.match(sha):
        problems.append(f"{what}: sha256: the image's, 64 lower-case hex")
    elif kind in MINI_PINNED and sha != MINI_PINNED[kind]:
        problems.append(f"{what}: sha256 is not the known {kind} image's ({MINI_PINNED[kind][:12]}...)")
    elif kind == "trial" and sha in MINI_PINNED.values():
        problems.append(f"{what}: that sha256 is a pinned image's, not a trial image's")
    if kind == "trial":
        check_commit(step, what, problems)
    if step.get("via", "update") not in ("update", "n39"):
        problems.append(f"{what}: via: \"update\" (stock's update mode or the trial core) or \"n39\" (N39's listener)")
    if not (isinstance(step.get("battery"), str) and 0 < len(step["battery"].strip()) <= 200):
        problems.append(f"{what}: battery: Jeff's word on the battery, 1-200 characters (a stock Mini can't"
                        " report it over the cable, and an update must not lose power)")


def check_mini_stage(step, what, problems):
    """mini.stage: the trial core (a build's core.bin, named with its sha256 and commit) into trial
    images and their flash jobs on hamlet; sends nothing to a radio"""
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    if not (isinstance(step.get("core"), str) and step["core"].strip()):
        problems.append(f"{what}: core: the trial build's core.bin")
    if not HEX_RE.match(str(step.get("sha256", ""))):
        problems.append(f"{what}: sha256: core.bin's, 64 lower-case hex")
    check_commit(step, what, problems)
    if not (isinstance(step.get("battery"), str) and 0 < len(step["battery"].strip()) <= 200):
        problems.append(f"{what}: battery: Jeff's word on the battery, 1-200 characters (it goes into the flash jobs)")
    if "boot" in step and not isinstance(step["boot"], bool):
        problems.append(f"{what}: boot: true or false (true: trial image 5, the system image at every power-on)")


MINI_NEXT_MIN_MV = 7400           # a two-cell pack under load stays well above brown-out (bat 680 = 7.4 V)
MINI_NEXT_MV = (6800, 8600)


def check_mini_next(job, step, what, problems):
    """mini.next: needs a mini.stage step before it in the same job (its trial image is the one
    flashed); "min_mv" may raise the battery floor, never lower it under MINI_NEXT_MV[0]"""
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    for k in step:
        if k not in ("do", "min_mv", "timeout"):
            problems.append(f"{what}: {k}: mini.next takes only min_mv (and timeout)")
    mv = step.get("min_mv", MINI_NEXT_MIN_MV)
    if not isinstance(mv, int) or isinstance(mv, bool) or not MINI_NEXT_MIN_MV <= mv <= MINI_NEXT_MV[1]:
        problems.append(f"{what}: min_mv: whole millivolts {MINI_NEXT_MIN_MV}..{MINI_NEXT_MV[1]}")
    steps = [x for x in job.get("steps") or [] if isinstance(x, dict)]
    me = next((i for i, x in enumerate(steps) if x is step), len(steps))
    if not any(x.get("do") == "mini.stage" for x in steps[:me]):
        problems.append(f"{what}: needs a mini.stage step before it in the job (its trial image is flashed)")


USB_IDS_RE = re.compile(r"[0-9a-f]{4}:[0-9a-f]{4}")
RT950_OPTS = {"rt950.info": ("--addr", "--timeout"),
              "rt950.read": ("--addr", "--timeout", "--block", "--passes", "--cps-regions")}
RT950_VALUES = {"--addr": ("2", "3"), "--block": ("16", "32", "64", "128"), "--passes": ("1", "2", "3", "4")}
RT950_IDS = "1a86:7523"                      # the Radtel programming cable's CH340 (11-25)
RT950_NOT = ("067b:",)                       # the K6 / UV-21 cable's PL2303: never the CPS handshake


def check_rt950_args(do, args, what, problems):
    """rt950_backup.py info / read: its own read options only (--addr 3 reads the dump-only image,
    which the tool refuses unless the radio answers RT950-BACKUPONLY)"""
    i = 0
    while i < len(args):
        k, eq, v = args[i].partition("=")
        if k not in RT950_OPTS[do]:
            problems.append(f"{what}: '{args[i]}': only {', '.join(RT950_OPTS[do])}")
            return
        if k == "--cps-regions":
            if eq:
                problems.append(f"{what}: --cps-regions takes no value")
            i += 1
            continue
        if not eq:
            if i + 1 >= len(args):
                problems.append(f"{what}: {k} needs a value")
                return
            i, v = i + 1, args[i + 1]
        i += 1
        if k in RT950_VALUES and v not in RT950_VALUES[k]:
            problems.append(f"{what}: {k} {v}: one of {', '.join(RT950_VALUES[k])}")
        elif k == "--timeout":
            try:
                ok = 0.5 <= float(v) <= 10
            except ValueError:
                ok = False
            if not ok:
                problems.append(f"{what}: --timeout {v}: 0.5..10 s")


def usb_info(port):
    """what sysfs says about a serial port (a /dev/tty path or a /dev/serial link): its tty, USB
    ids, maker, product, serial"""
    dev = os.path.realpath(port)
    usb = os.path.realpath(f"/sys/class/tty/{os.path.basename(dev)}/device")
    info = {"by_id": os.path.basename(port) if "/by-id/" in port else None, "dev": dev, "ids": None}
    for _ in range(4):                  # interface -> device: the first folder with idVendor
        if os.path.exists(os.path.join(usb, "idVendor")):
            break
        usb = os.path.dirname(usb)
    def rd(n):
        try:
            return open(os.path.join(usb, n)).read().strip()
        except OSError:
            return None
    v, p = rd("idVendor"), rd("idProduct")
    if v and p:
        info["ids"] = f"{v}:{p}"
    info.update(manufacturer=rd("manufacturer"), product=rd("product"), serial=rd("serial"))
    return info


def masked(info):
    """a port's info with its serial number masked (results go to the inbox branch, which is public)"""
    out = dict(info)
    ser = out.pop("serial", None)
    if ser and len(ser) >= 3:
        for form in (ser, ser.replace(" ", "_")):     # udev's by-id name has _ for spaces
            for k in ("by_id", "manufacturer", "product"):
                if out.get(k):
                    out[k] = out[k].replace(form, "<serial>")
    out["has_serial"] = bool(ser)
    return out


def serial_ports():
    """every USB serial tty (ttyUSB*, ttyACM*) with its by-id and by-path names. Two adapters with
    the same USB ids and serial number (or none: the K-plug PL2303s) share one by-id name, which
    udev gives to only one of them, so a by-id glob alone misses the other; shared_id marks them"""
    links = {}
    for kind in ("by-id", "by-path"):
        for p in sorted(glob.glob(f"/dev/serial/{kind}/*")):
            links.setdefault(os.path.realpath(p), {}).setdefault(kind, p)
    devs = set(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*")) | set(links)
    out = []
    for dev in sorted(devs, key=lambda d: (re.sub(r"\d+$", "", d), int(re.search(r"(\d*)$", d).group(1) or 0))):
        x = usb_info(dev)
        ln = links.get(dev, {})
        x["by_id"] = os.path.basename(ln["by-id"]) if "by-id" in ln else None
        x["by_path"] = os.path.basename(ln["by-path"]) if "by-path" in ln else None
        out.append(x)
    for x in out:
        x["shared_id"] = sum((y["ids"], y["serial"]) == (x["ids"], x["serial"]) for y in out) > 1
    return out


def stable_link(x):
    """the name that finds this port again after a reboot: its by-id name when no other adapter
    shares it, else its by-path name (the hub port)"""
    if x.get("by_id") and x.get("serial") and not x.get("shared_id"):
        return "/dev/serial/by-id/" + x["by_id"]
    if x.get("by_path"):
        return "/dev/serial/by-path/" + x["by_path"]
    return None


def port_users(dev):
    """pids that have the tty open (the ones /proc lets us see)"""
    pids = []
    for fd_dir in glob.glob("/proc/[0-9]*/fd"):
        try:
            for fd in os.listdir(fd_dir):
                if os.path.realpath(os.path.join(fd_dir, fd)) == dev:
                    pids.append(int(fd_dir.split("/")[2]))
                    break
        except OSError:
            continue
    return pids


def rt950_cable(ids):
    """the RT-950 Pro's programming cable: the one port with the USB ids the job names (or
    $RT950_CABLE), never the K6's or the UV-21's cable, the IC-7100, a ttyACM port, or a port
    someone has open. The UV-21's cable on the hub is a CH340 like the Radtel cable (11-27), so the
    radios' own cables (cables.json) are left out before counting"""
    if os.environ.get("RT950_CABLE"):
        hits = [usb_info(os.environ["RT950_CABLE"])]
    else:
        taken = set()
        for radio in CABLE_ENV:
            with contextlib.suppress(Refused):
                taken.add(os.path.realpath(radio_cable(radio)))
        hits = [x for x in serial_ports() if x["ids"] == ids and x["dev"] not in taken]
    if len({x["dev"] for x in hits}) != 1:
        raise Refused(f"the RT-950 cable: {len(hits)} ports with USB ids {ids} (want one; serial.list"
                      " shows them, RT950_CABLE in the unit overrides)")
    x = hits[0]
    name = " ".join(str(x.get(k) or "") for k in ("by_id", "manufacturer", "product", "serial")).lower()
    if os.path.basename(x["dev"]).startswith("ttyACM"):
        raise Refused(f"the RT-950 cable: {x['dev']} is a ttyACM port (the Pluto, the UV-380), not a cable")
    if (x["ids"] or "").startswith(RT950_NOT) or "prolific" in name or "pl2303" in name:
        raise Refused("the RT-950 cable: that is the K6 cable (PL2303); the CPS handshake never goes there")
    for radio in CABLE_ENV:
        with contextlib.suppress(Refused):
            if os.path.realpath(radio_cable(radio)) == x["dev"]:
                raise Refused(f"the RT-950 cable: that is {CABLE_NAME[radio]}")
    if "ic-7100" in name or "icom" in name:
        raise Refused("the RT-950 cable: that is the IC-7100's port")
    users = port_users(x["dev"])
    if users:
        raise Refused(f"the RT-950 cable: {x['dev']} is open (pid {', '.join(map(str, users))}): not a free cable")
    return x["dev"]


ESP32_STEPS = (
    "esp32.identify",
    "esp32.console",
    "esp32.backup",
    "esp32.flash",
)


def check_esp32(job, step, rs, what, problems):
    """an esp32.* step: the board by its USB ids (never a device path), no args, never in the
    background; a flash names a staged image with its sha256, or "restore": an earlier backup job"""
    do = step["do"]
    ids = str(step.get("usb", ""))
    if not USB_IDS_RE.fullmatch(ids):
        problems.append(f"{what}: usb: the board's USB serial ids, such as 1a86:55d3 (serial.list shows them)")
    elif ids.startswith(ESP32_NOT_IDS):
        problems.append(f"{what}: usb {ids} is a radio's cable, the Pluto, the UV-380 or the IC-7100, not an ESP32 board")
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    if do == "esp32.console":
        sec = step.get("seconds", 20)
        if not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 1 <= sec <= ESP32_CONSOLE_MAX_S:
            problems.append(f"{what}: seconds 1..{ESP32_CONSOLE_MAX_S}")
        if "reset" in step and not isinstance(step["reset"], bool):
            problems.append(f"{what}: reset: true (default: the boot log) or false (read only)")
        if "send" in step:
            snd = step["send"]
            if not (isinstance(snd, list) and 1 <= len(snd) <= ESP32_SEND_MAX
                    and all(isinstance(x, str) and ESP32_SEND_RE.fullmatch(x) for x in snd)):
                problems.append(f"{what}: send: 1..{ESP32_SEND_MAX} lines of plain text (letters, digits, spaces,"
                                " = . , _ : + -), 48 characters at most")
            after = step.get("send_after", 2)
            if not isinstance(after, (int, float)) or isinstance(after, bool) or not 0 <= after < (sec if isinstance(sec, (int, float)) else 0):
                problems.append(f"{what}: send_after: seconds into the step, under seconds")
    if do in ("esp32.backup", "esp32.flash") and step.get("baud", 921600) not in ESP32_BAUDS:
        problems.append(f"{what}: baud one of {', '.join(map(str, ESP32_BAUDS))}")
    if do == "esp32.flash":
        if ("image" in step) == ("restore" in step):
            problems.append(f"{what}: image (a merged image, with sha256) or restore (an esp32.backup job's id), one of them")
        elif "restore" in step:
            if not ID_RE.match(str(step["restore"])):
                problems.append(f"{what}: restore: the id of an earlier esp32.backup job")
        else:
            p = staged_file(step, "image", rs, what, problems)
            if p and os.path.isfile(p) and os.path.getsize(p) > ESP32_IMAGE_MAX:
                problems.append(f"{what}: the image is larger than the board's {ESP32_IMAGE_MAX >> 20} MB flash")


def esp32_port(ids):
    """the ESP32 board's USB serial port: the one port with the job's USB ids (or $ESP32_PORT),
    never a radio's cable (cables.json), ttyUSB2, the Pluto's console, the UV-380, the IC-7100,
    or a port someone has open"""
    if os.environ.get("ESP32_PORT"):
        hits = [usb_info(os.environ["ESP32_PORT"])]
    else:
        hits = [x for x in serial_ports() if x["ids"] == ids]
    if len({x["dev"] for x in hits}) != 1:
        raise Refused(f"the ESP32 board: {len(hits)} ports with USB ids {ids} (want one; serial.list"
                      " shows them, ESP32_PORT in the unit overrides)")
    x = hits[0]
    if os.path.basename(x["dev"]) == "ttyUSB2":
        raise Refused("the ESP32 board: never ttyUSB2")
    if (x["ids"] or "").startswith(ESP32_NOT_IDS):
        raise Refused(f"the ESP32 board: {x['dev']} ({x['ids']}) is a radio's cable, the Pluto, the UV-380 or the IC-7100")
    for radio in CABLE_ENV:
        with contextlib.suppress(Refused):
            if os.path.realpath(radio_cable(radio)) == x["dev"]:
                raise Refused(f"the ESP32 board: that is {CABLE_NAME[radio]}")
    users = port_users(x["dev"])
    if users:
        raise Refused(f"the ESP32 board: {x['dev']} is open (pid {', '.join(map(str, users))})")
    return x["dev"]


def esp32_private(job_id):
    return os.path.join(work(), "private", "esp32", job_id)


def esp32_state():
    return os.path.join(work(), "state", "esp32-backups.json")


def esp32_command(job, step, rd):
    """bench_esp32.py from the checkout; the backups stay in private/esp32/JOB on hamlet"""
    co = job_checkout(job)
    do = step["do"].split(".")[1]
    argv = [py(), os.path.join(co, "tools", "bench_esp32.py"), do, "--port", esp32_port(step["usb"]), "--out", rd]
    if do == "console":
        argv += ["--seconds", f"{step.get('seconds', 20):g}"] + ([] if step.get("reset", True) else ["--no-reset"])
        for line in step.get("send", []):
            argv += ["--send", line]
        if step.get("send"):
            argv += ["--send-after", f"{step.get('send_after', 2):g}"]
    if do in ("backup", "flash"):
        argv += ["--state", esp32_state(), "--baud", str(step.get("baud", 921600))]
    if do == "backup":
        argv += ["--private", esp32_private(job["id"])]
    if do == "flash":
        if "restore" in step:
            argv += ["--restore", step["restore"]]
        else:
            argv += ["--image", os.path.realpath(os.path.expanduser(step["image"])), "--sha256", step["sha256"]]
    return argv


RT950_IMAGE_RE = re.compile(r"(stock|ci-image)/[A-Za-z0-9][A-Za-z0-9._-]{0,100}\.BTF")


def rt950_dir(*p):
    """~/blowfang-work/rt950: jm's checkout (jm/), Radtel's .BTF (stock/), the dump-only image (ci-image/)"""
    return os.path.join(work(), "rt950", *p)


def rt950_btfs(sub):
    return sorted(glob.glob(rt950_dir(sub, "*.BTF")))


def rt950_verify(ctx, path, env):
    """jm's firmware_upload.py verify on one .BTF -> rc"""
    tool = rt950_dir("jm", "tools", "firmware_upload.py")
    if not os.path.isfile(tool):
        raise Refused(f"no {tool}: jm's checkout is missing")
    rc, why = run_proc(ctx, [py(), tool, "verify", path], rt950_dir("jm"), 60, env)
    return 1 if why else rc


def rt950_files_step(ctx, env):
    files = []
    for sub in ("stock", "ci-image"):
        for f in rt950_btfs(sub):
            e = {"file": f"{sub}/{os.path.basename(f)}", "bytes": os.path.getsize(f), "sha256": sha256(f)}
            if sub == "stock":
                e["verify_rc"] = rt950_verify(ctx, f, env)
            ctx.say(f"{e['file']} {e['bytes']} B sha256 {e['sha256']}" +
                    (f" verify rc={e['verify_rc']}" if "verify_rc" in e else ""))
            files.append(e)
    put_json(os.path.join(ctx.rd, "rt950-files.json"), files)
    if not files:
        ctx.say("no .BTF in stock/ or ci-image/")
    return 0, None


def rt950_flash_step(ctx, step, env, timeout):
    path = rt950_dir(step["image"])
    if not os.path.isfile(path):
        raise Refused(f"no {path}")
    if sha256(path) != step["sha256"]:
        raise Refused(f"{step['image']}: sha256 {sha256(path)}, not the job's {step['sha256']}")
    if step["image"].startswith("stock/"):
        if rt950_verify(ctx, path, env):
            raise Refused(f"{step['image']} fails firmware_upload.py verify")
    else:                               # the dump-only image: only with a way back to stock
        back = [f for f in rt950_btfs("stock") if rt950_verify(ctx, f, env) == 0]
        if not back:
            raise Refused("no stock .BTF in ~/blowfang-work/rt950/stock passes verify: no way back to stock")
        ctx.say(f"the way back: {os.path.basename(back[0])}")
    port = rt950_cable(step["cable"])
    if "wait_s" in step:
        t0 = time.monotonic()
        why = rt950_wait_boot(ctx, port, step["wait_s"], env)
        if why:
            return 1, why
        timeout -= time.monotonic() - t0
    argv = [py(), rt950_dir("jm", "tools", "firmware_upload.py"), "upload", port, path] \
        + list(step.get("args", []))
    return run_proc(ctx, argv, rt950_dir("jm"), timeout, env)


def mini_tool(ctx, name):
    return os.path.join(job_checkout(ctx.job), "radios", "uv5rmini", "fw", "tools", name)


def mini_run(ctx, argv, timeout, env, out):
    """one of the vendored Mini tools, run in the job's folder (the flasher keeps its own log
    beside it), its output kept in `out` and copied into the job's log; (rc, why, text)"""
    path = os.path.join(ctx.rd, out)
    ctx.say("$ " + " ".join(argv))
    with open(path, "ab") as f:
        start = f.tell()
        p = subprocess.Popen(argv, cwd=ctx.rd, env=env, stdin=subprocess.DEVNULL, stdout=f,
                             stderr=subprocess.STDOUT, start_new_session=True)
        end = time.monotonic() + timeout
        why = None
        while p.poll() is None:
            if ctx.cancelled():
                why = "cancelled"
            elif time.monotonic() > end:
                why = f"timeout {timeout:.0f} s"
            if why:
                ctx.say(f"stopping ({why}): SIGTERM to the step's process group")
                stop_group(p)
                break
            time.sleep(0.2)
    with open(path, "rb") as f:
        f.seek(start)
        text = f.read().decode(errors="replace")
    for line in text.splitlines()[-40:]:
        ctx.say("  " + line)
    return p.returncode, why, text


def mini_n39_answers(ctx, port, env):
    """N39's telemetry (the one request mini_native_diag.py sends): its JSON as a dict when the
    public build is running, else None (stock, update mode, the trial core, or no radio)"""
    rc, why, text = mini_run(ctx, [py(), mini_tool(ctx, "mini_native_diag.py"), port], 30, env, "mini-diag.out")
    if why or rc:
        return None
    try:
        return json.loads(text[text.index("{"):text.rindex("}") + 1])
    except ValueError:
        return {}


def n39_identity(d):
    """N39's telemetry as an identification ("magic M build B rf_chip R"), or None when the answer
    lacks them (an unparsed answer comes back as {}: something answered, but it did not say what)"""
    if isinstance(d, dict) and all(d.get(k) not in (None, "", 0, "0x0") for k in ("magic", "build", "rf_chip")):
        return f"magic {d['magic']} build {d['build']} rf_chip {d['rf_chip']}"
    return None


def mini_update_mode(ctx, port, env, wait_s=None):
    """None when a radio in update mode answers pings on the Mini's cable while N39's telemetry is
    silent, else why not. With wait_s it keeps trying (the armed wait: the go is Jeff's power-on
    with PTT-A and = held)"""
    end = time.monotonic() + (wait_s or 0)
    if wait_s:
        ctx.say(f"ARMED: waiting up to {wait_s} s for a Mini in update mode on {port}"
                " (switch it off, hold PTT-A and =, switch it on)")
    n = 0
    while True:
        if ctx.cancelled():
            return "cancelled while waiting for update mode"
        n += 1
        last = "no answer to the pings"
        if mini_n39_answers(ctx, port, env) is not None:
            last = "N39 is running and answers by itself: not in update mode"
        else:
            rc, why, text = mini_run(ctx, [py(), mini_tool(ctx, "mini_fw_update.py"), port, "identify",
                                           str(MINI_PING_S)], 60, env, "mini-identify.out")
            if why:
                return why
            if "PONG: application answered" in text:
                ctx.say(f"a Mini in update mode answered (try {n})")
                return None
            if "radio talked first" in text:
                last = "the radio talked first (a loader in the middle of an update?)"
        if time.monotonic() >= end:
            return f"{last} ({n} tries): nothing was sent that a radio acts on"
        time.sleep(1.0)


def mini_mod_argv(ctx, step):
    """mini_system.py's command for a RAM module step. Nothing is flashed. The file is the job's;
    the tool signs it with the module key the radio's image was keyed with when it was staged."""
    tool = os.path.join(job_checkout(ctx.job), "radios", "uv5rmini", "tools", "mini_system.py")
    mod = os.path.expanduser(step["module"])
    if not os.path.isfile(mod):
        raise Refused(f"no {mod}")
    if sha256(mod) != step["sha256"]:
        raise Refused(f"{step['module']}: sha256 {sha256(mod)}, not the job's {step['sha256']}")
    argv = [py(), tool, radio_cable("uv5rmini"), "mod", mod, str(step.get("seconds", 30))]
    # "stay": a module still running after its seconds is left running, and that is the pass
    return argv + ["stay"] if step.get("expect") == "running" else argv


def mini_mod_bg(ctx, step, env):
    """a RAM module in the background: the same command in a child, its lines (each with the time
    it came) in mini-system.out; the job waits for it before it ends"""
    argv = mini_mod_argv(ctx, step)
    ctx.say("$ (background) " + " ".join(argv))
    return subprocess.Popen(argv, cwd=ctx.rd, env=env, stdin=subprocess.DEVNULL,
                            stdout=open(os.path.join(ctx.rd, "mini-system.out"), "a"),
                            stderr=subprocess.STDOUT, start_new_session=True)


def mini_step(ctx, step, env, timeout):
    port = radio_cable("uv5rmini")
    do = step["do"]
    if do == "mini.diag":
        d = mini_n39_answers(ctx, port, env)
        if d is None:
            return 1, "no telemetry answer: N39 is not running on that cable"
        ev = n39_identity(d)
        if not ev:
            return 1, "N39's telemetry came back without its magic, build and RF chip: not an identification"
        identified(ctx, "uv5rmini", "N39's telemetry", ev, port)
        return 0, None
    if do == "mini.identify":
        why = mini_update_mode(ctx, port, env, step.get("wait_s"))
        if why:
            return 1, why
        if step.get("recovery"):          # the update core's pong names no model: a recovery only
            identified(ctx, "uv5rmini", f"the update core's pong (recovery: {step['recovery'].strip()})",
                       "PONG: application answered", port)
        return 0, None
    if do == "mini.system":
        tool = os.path.join(job_checkout(ctx.job), "radios", "uv5rmini", "tools", "mini_system.py")
        argv = [py(), tool, port, step["ask"]]
        if step["ask"] == "tune":
            argv.append(str(step["hz"]))
        if step["ask"] == "mod":
            argv = mini_mod_argv(ctx, step)
            want = {"end": "MODULE END", "hung": "MODULE HUNG",
                    "running": "MODULE RUNNING"}[step.get("expect", "end")]
            # the upload takes its time too: about half a second for each line of 96 bytes
            up = os.path.getsize(os.path.expanduser(step["module"])) // 96 * 0.5
            rc, why, text = mini_run(ctx, argv, step.get("seconds", 30) + 20 + up, env, "mini-system.out")
            if why:
                return 1, why
            if want in text:
                return 0, None
            got = re.findall(r"^(MODULE (?:END|HUNG|RUNNING|REFUSED)[^\n]*|NO MODULE[^\n]*)", text, re.M)
            return 1, (got[-1] if got else "no BLOWFANG system image answered on that cable")
        if step["ask"] == "store":
            # (image 10) the module, and its data signed as M5D, kept in the settings flash's upper
            # megabyte as app "slot": the only step that writes there, and only there
            files = [(step["module"], step["sha256"])] + ([(step["data"], step["data_sha256"])] if "data" in step else [])
            for f, want in files:
                f = os.path.expanduser(f)
                if not os.path.isfile(f):
                    raise Refused(f"no {f}")
                if sha256(f) != want:
                    raise Refused(f"{f}: sha256 {sha256(f)}, not the job's {want}")
            argv += [str(step["slot"]), step["name"]] + [os.path.expanduser(f) for f, _ in files]
            up = sum(os.path.getsize(os.path.expanduser(f)) for f, _ in files) // 96 * 0.5
            rc, why, text = mini_run(ctx, argv, 60 + up, env, "mini-system.out")
            if why:
                return 1, why
            if rc == 0 and "APP KEPT" in text:
                return 0, None
            got = re.findall(r"^(APP NOT KEPT[^\n]*|NO APP[^\n]*)", text, re.M)
            return 1, (got[-1] if got else "no image 10 answered on that cable")
        if step["ask"] == "app":
            argv += [str(step["slot"]), str(step.get("seconds", 30))]
            if step.get("expect") == "running":
                argv.append("stay")
            want = {"end": "MODULE END", "hung": "MODULE HUNG", "running": "MODULE RUNNING"}[step.get("expect", "end")]
            rc, why, text = mini_run(ctx, argv, step.get("seconds", 30) + 20, env, "mini-system.out")
            if why:
                return 1, why
            if want in text:
                return 0, None
            got = re.findall(r"^(MODULE (?:END|HUNG|RUNNING)[^\n]*|APP NOT RUN[^\n]*)", text, re.M)
            return 1, (got[-1] if got else "no image 10 answered on that cable")
        if step["ask"] == "stop":
            # BFMX: the module that runs gets the word at its next poll and returns; the image is back
            rc, why, text = mini_run(ctx, argv, 40, env, "mini-system.out")
            if why:
                return 1, why
            if rc == 0 and "MODULE END" in text:
                return 0, None
            got = re.findall(r"^(MODULE HUNG[^\n]*|NO MODULE[^\n]*)", text, re.M)
            return 1, (got[-1] if got else "nothing answered the stop on that cable")
        if step["ask"] == "watch":
            ctx.say(f"ARMED: watching the Mini's keys for up to {step['seconds']} s: every press and release is"
                    " written down (the radio's screen shows the key that is down); both PTTs together end it")
            argv.append(str(step["seconds"]))
        rc, why, text = mini_run(ctx, argv, step.get("seconds", 20) + 20, env, "mini-system.out")
        if why:
            return 1, why
        marks = {"id": "REPORT", "update": "RESTART", "watch": "WATCHED", "grab": "GRABBED", "tune": "TUNED",
                 "rx": "LEVEL", "apps": "APPS"}
        if rc == 0 and marks[step["ask"]] in text:
            if step["ask"] == "id":
                m = MINI_REPORT_RE.search(text)
                if not m:
                    return 1, "the report names no BK4819/BK4829 (rf=): not an identification"
                identified(ctx, "uv5rmini", "the BLOWFANG system image's report", m.group(0), port)
            return 0, None
        if "NOT TUNED" in text:
            return 1, "the image did not tune there (its report is in mini-system.out)"
        if "BROKEN GRAB" in text:
            return 1, "the screen grab came back broken (its lines are in mini-system.out)"
        return 1, "no BLOWFANG system image answered on that cable"
    path = mini_image_path(step["image"])
    if not os.path.isfile(path):
        raise Refused(f"no {path}")
    if sha256(path) != step["sha256"]:
        raise Refused(f"{step['image']}: sha256 {sha256(path)}, not the job's {step['sha256']}")
    if step["kind"] == "trial":
        base = mini_dir(*MINI_N39_FILE.split("/"))
        if not os.path.isfile(base) or sha256(base) != MINI_N39_SHA256:
            raise Refused(f"no {base} with the public N39 build's sha256: a trial image is checked against it")
        tool = os.path.join(job_checkout(ctx.job), "radios", "uv5rmini", "tools", "mini_image.py")
        rc, why, text = mini_run(ctx, [py(), tool, "check-trial", base, path], 120, env, "mini-check.out")
        if rc or why:
            raise Refused(f"{step['image']} is not N39 with one trial blob (mini_image.py check-trial)")
    stock = mini_image_path("stock")
    back = os.path.isfile(stock) and sha256(stock) == MINI_STOCK_SHA256
    ctx.say(f"the battery, by the job: {step['battery'].strip()}")
    ctx.say("the way back to stock: " + (stock if back else f"NOT on hamlet ({stock} with the stock V0.05 sha256)"))
    t0 = time.monotonic()
    if step.get("via", "update") == "n39":
        d = mini_n39_answers(ctx, port, env)
        if d is None or not n39_identity(d):
            return 1, "N39's telemetry does not answer (with its magic, build and RF chip): its listener is not there"
        if d.get("tx_keyed"):
            return 1, "N39 reports the transmitter keyed: no update while it transmits"
    else:
        why = mini_update_mode(ctx, port, env, step.get("wait_s"))
        if why:
            return 1, why
    timeout -= time.monotonic() - t0
    rc, why, text = mini_run(ctx, [py(), mini_tool(ctx, "mini_fw_update.py"), port, "flash", path, step["sha256"]],
                             timeout, env, "mini-flash.out")
    if why:
        return 1, why
    res = re.findall(r"RESULT (0x[0-9a-f]{2}) in (\w+)", text)
    if res and res[-1] == ("0x00", "loader"):
        return 0, None
    if res:
        return 1, f"the update ended with result {res[-1][0]} in the {res[-1][1]}"
    return 1, f"no result from the radio (flasher exit {rc}): see mini-flash.out"


def mini_stage_step(ctx, step, env, timeout):
    """mini.stage: radios/uv5rmini/tools/stage_trial.py from the job's checkout. It fetches the
    pinned N39 image if hamlet has none, builds the two trial images under
    ~/blowfang-work/uv5rmini/images and writes the flash jobs under
    ~/blowfang-work/runs/mini-trial-COMMIT (each a local submit, on Jeff's go); "boot": true
    stamps the odd image 5 (image 10 on: the system image at every power-on)"""
    core = os.path.expanduser(step["core"])
    if not os.path.isfile(core):
        raise Refused(f"no {core}")
    if sha256(core) != step["sha256"]:
        raise Refused(f"{step['core']}: sha256 {sha256(core)}, not the job's {step['sha256']}")
    co = job_checkout(ctx.job)
    tool = os.path.join(co, "radios", "uv5rmini", "tools", "stage_trial.py")
    rc, why, text = mini_run(ctx, [py(), tool, "--core", core, "--commit", step["commit"],
                                   "--battery", step["battery"].strip(), "--work", work(), "--checkout", co]
                             + (["--boot"] if step.get("boot") else []),
                             timeout, env, "mini-stage.out")
    if why:
        return 1, why
    if rc:
        return 1, f"stage_trial.py ended with {rc}: see mini-stage.out"
    # what mini.next flashes: trial image 1 (5 with "boot"), keyed (stage_trial refuses to stage
    # an image that takes modules without the key, unless --unkeyed, which the runner never passes)
    want = "trial5-" if step.get("boot") else "trial1-"
    made = re.findall(r"^images/(" + want + r"[0-9a-f]+\.ufw): \d+ bytes sha256 ([0-9a-f]{64})", text, re.M)
    ctx.mini_staged = made[-1] if made and "NOT KEYED" not in text else None
    if ctx.mini_staged:
        ctx.mini_staged_commit = step["commit"]
    return 0, None


def mini_next_step(ctx, step, env, timeout):
    """mini.next: the image the job's mini.stage made, onto a Mini that runs a system image now,
    with no hands: report (BFSY, the RF chip, the battery in mV), BFUP, the update, the report"""
    staged = getattr(ctx, "mini_staged", None)
    if not staged:
        return 1, "no keyed trial image from a mini.stage step in this job"
    port = radio_cable("uv5rmini")
    tool = os.path.join(job_checkout(ctx.job), "radios", "uv5rmini", "tools", "mini_system.py")
    rc, why, text = mini_run(ctx, [py(), tool, port, "id"], 40, env, "mini-system.out")
    if why:
        return 1, why
    m = MINI_REPORT_RE.search(text)
    if not m:
        return 1, "no BLOWFANG system image report (BFSY, rf=): mini.next is for a radio that runs one"
    mv = re.search(r"\bmv=(\d+)", m.group(0))
    floor = step.get("min_mv", MINI_NEXT_MIN_MV)
    if not mv:
        return 1, "the report gives no battery (mv=): no flash without a battery reading"
    if not MINI_NEXT_MV[0] <= int(mv.group(1)) <= MINI_NEXT_MV[1] or int(mv.group(1)) < floor:
        return 1, f"battery {mv.group(1)} mV, under {floor} mV (or not a sane reading): no flash"
    identified(ctx, "uv5rmini", "the BLOWFANG system image's report", m.group(0), port)
    ctx.say(f"mini.next: battery {mv.group(1)} mV (floor {floor}); flashing images/{staged[0]}")
    t0 = time.monotonic()
    rc, why = mini_step(ctx, {"do": "mini.system", "ask": "update"}, env, 40)
    if rc:
        return rc, why
    rc, why = mini_step(ctx, {"do": "mini.flash", "kind": "trial", "image": f"images/{staged[0]}",
                              "sha256": staged[1], "commit": ctx.mini_staged_commit,
                              "battery": f"{mv.group(1)} mV measured by mini.next", "wait_s": 60},
                        env, min(660, timeout - (time.monotonic() - t0) - 60))
    if rc:
        return rc, why
    time.sleep(15)
    rc, why, text = mini_run(ctx, [py(), tool, port, "id"], 40, env, "mini-system.out")
    m = MINI_REPORT_RE.search(text or "")
    if why or not m:
        return 1, why or "the new image did not report (BFSY): the radio is in the update core; recover with mini.next again"
    ctx.say(f"mini.next: the new image reports: {m.group(0)}")
    return 0, None


def rt950_keys_io(port, keys, gap, seconds):
    """rt950.keys: the RT-950 cable opened read-write, raw 115200; one SURF key line ("kN\\n") every
    gap seconds, the first after one gap, while everything the radio says is kept; its bytes, or
    the OSError that stopped it. Only lines RT950_KEY_RE allows go out: no CPS handshake, no
    update handshake (those need letters these lines can't spell)"""
    import select
    import termios
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    got = b""
    try:
        t = termios.tcgetattr(fd)
        t[0], t[1], t[3] = 0, 0, 0
        t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
        t[4] = t[5] = termios.B115200
        t[6][termios.VMIN], t[6][termios.VTIME] = 0, 0
        termios.tcsetattr(fd, termios.TCSANOW, t)
        termios.tcflush(fd, termios.TCIOFLUSH)
        t0 = time.monotonic()
        todo = list(keys)
        nxt = t0 + gap
        while time.monotonic() < t0 + seconds:
            if todo and time.monotonic() >= nxt:
                k = todo.pop(0)
                assert RT950_KEY_RE.fullmatch(k)
                os.write(fd, (k + "\n").encode("ascii"))
                got += f"\n# key {k} at {time.monotonic() - t0:.1f} s\n".encode()
                nxt += gap
            r, _, _ = select.select([fd], [], [], 0.2)
            if r:
                try:
                    got += os.read(fd, 4096)
                except BlockingIOError:
                    pass
    except OSError as e:
        return e
    finally:
        os.close(fd)
    return got


def rt950_listen_step(ctx, step):
    """rt950.listen: the RT-950's cable opened read-only (nothing reaches the radio) for `seconds`;
    what SURF says there goes to rt950-serial.txt, and its last battery and diag lines into the
    job's log (the 10-minute battery check, Jeff 2026-11-30). rt950.keys is the same with SURF's
    keys sent over the cable meanwhile (rt950_keys_io)"""
    port = rt950_cable(step["cable"])
    seconds = float(step.get("seconds", 30 if step["do"] == "rt950.listen" else 60))
    if step["do"] == "rt950.keys":
        ctx.say(f"keys {' '.join(step['keys'])} every {step.get('gap_s', 5)} s, {seconds:g} s on {port}")
        d = rt950_keys_io(port, step["keys"], float(step.get("gap_s", 5)), seconds)
    else:
        ctx.say(f"listening read-only for {seconds:g} s on {port}")
        d = listen_ro([port], seconds).get(port, b"")
    if isinstance(d, Exception):
        return 1, f"{port}: {d}"
    text = d.decode("ascii", errors="replace").replace("\r", "")
    with open(os.path.join(ctx.rd, "rt950-serial.txt"), "w") as f:
        f.write(text)
    lines = [x.strip() for x in text.split("\n") if x.strip()]
    bat = [x for x in lines if x.startswith("bat ")]
    dg = [x for x in lines if x.startswith("diag ")]
    ctx.say(f"heard {len(d)} bytes, {len(lines)} lines ({len(bat)} bat, {len(dg)} diag)")
    for x in bat[-1:] + dg[-1:]:
        ctx.say("  " + x)
    if not bat:
        return 1, "no battery line (is the radio on, in SURF, with an image that reports it?)"
    return 0, None


def rt950_listen_bg(ctx, step, env):
    """rt950.listen in the background: the same read-only listen in a child (bench_runner.py
    rt950-listen), so a Pluto send can come meanwhile (a known carrier against SURF's levels); the
    job waits for it at its end, and its bytes go to rt950-serial.txt as in the foreground"""
    port = rt950_cable(step["cable"])
    seconds = float(step.get("seconds", 30))
    out = os.path.join(ctx.rd, "rt950-serial.txt")
    argv = [py(), os.path.abspath(__file__), "rt950-listen", port, f"{seconds:g}", out]
    ctx.say(f"$ (background) listening read-only for {seconds:g} s on {port}")
    return subprocess.Popen(argv, cwd=os.path.dirname(os.path.abspath(__file__)), env=env,
                            stdin=subprocess.DEVNULL,
                            stdout=open(os.path.join(ctx.rd, "rt950.listen.out"), "a"),
                            stderr=subprocess.STDOUT, start_new_session=True)


def cmd_rt950_listen(a):
    """the background rt950.listen's child: read-only, the bytes to a.out; exit 1 with no battery line"""
    d = listen_ro([a.port], a.seconds).get(a.port, b"")
    if isinstance(d, Exception):
        print(f"{a.port}: {d}")
        return 1
    text = d.decode("ascii", errors="replace").replace("\r", "")
    with open(a.out, "w") as f:
        f.write(text)
    lines = [x.strip() for x in text.split("\n") if x.strip()]
    bat = [x for x in lines if x.startswith("bat ")]
    dg = [x for x in lines if x.startswith("diag ")]
    print(f"heard {len(d)} bytes, {len(lines)} lines ({len(bat)} bat, {len(dg)} diag)")
    for x in bat[-1:] + dg[-1:]:
        print("  " + x)
    return 0 if bat else 1


RT950_WAIT_MIN_S = 60
RT950_WAIT_MAX_S = 2400            # 40 min, as the K6 keygo waits
RT950_UPLOAD_S = 300               # what an upload needs after the bootloader answers (61 blocks: ~11 s)
RT950_PROBE_EVERY_S = 2.0
# one bootloader probe (cmd 0x42, a single framed packet, the upload's own first command): exit 0
# when the side-key bootloader answers, 3 when nothing does
RT950_PROBE = ("import sys; sys.path.insert(0, 'tools'); from firmware_upload import FirmwareUploader as U\n"
               "u = U(sys.argv[1]); u.open()\n"
               "try: ok = u.probe(flood=False)\n"
               "finally: u.close()\n"
               "sys.exit(0 if ok else 3)")


def rt950_wait_boot(ctx, port, wait_s, env):
    """the armed flash: probe the cable every 2 s until the side-key bootloader answers, so the go
    is Jeff's one action (bottom two side keys held at power-on) and the upload follows at once;
    None when it answered, else why not"""
    ctx.say(f"ARMED: waiting up to {wait_s} s for the RT-950's bootloader on {port}"
            " (power on with the bottom two side keys held)")
    end = time.monotonic() + wait_s
    n = 0
    while time.monotonic() < end:
        if ctx.cancelled():
            return "cancelled while waiting for the bootloader"
        n += 1
        try:
            p = subprocess.run([py(), "-c", RT950_PROBE, port], cwd=rt950_dir("jm"), env=env,
                               stdin=subprocess.DEVNULL, capture_output=True, timeout=10)
            rc = p.returncode
        except subprocess.TimeoutExpired:
            rc = None
        if rc == 0:
            ctx.say(f"the bootloader answered (probe {n}): uploading")
            return None
        if rc not in (3, None):
            ctx.say(f"probe {n} exit {rc}: " + (p.stdout + p.stderr).decode(errors="replace").strip()[-300:])
        time.sleep(RT950_PROBE_EVERY_S)
    return f"no bootloader answer in {wait_s} s ({n} probes): nothing was sent"


def rt950_stage_a():
    """Stage A's 64 KB, read over Bluetooth on 2026-11-16 (docs/rt950-backup.md)"""
    return os.path.join(work(), "rt950", "runs", "rt950-backup-20261117", "stageA", "cps64k.bin")


def rt950_private(job_id):
    """where an RT-950 backup's bytes stay (Radtel's data and the radio's calibration: never git)"""
    return os.path.join(work(), "private", "rt950", job_id)


def mapped_radio(x, m=None):
    """which radio cables.json keys to this port (None: none)"""
    for radio, e in (cable_map() if m is None else m).items():
        if os.path.exists(e["link"]) and os.path.realpath(e["link"]) == x["dev"]:
            return radio
    return None


def port_line(x, m):
    r = mapped_radio(x, m)
    return (f"port {x['dev']} ids {x['ids']} {x.get('manufacturer') or ''} / {x.get('product') or ''}"
            f" by-id {x.get('by_id') or '-'} by-path {x.get('by_path') or '-'}"
            + (" (SHARES its by-id name with another adapter: same ids, same or no serial)" if x.get("shared_id") else "")
            + (f" = {CABLE_NAME[r]} (cables.json)" if r else ""))


def serial_list_step(ctx):
    m = cable_map()
    ports = []
    for x in serial_ports():
        y = masked(x)
        y["cable_for"] = mapped_radio(x, m)
        ports.append(y)
        ctx.say(port_line(y, m))
    put_json(os.path.join(ctx.rd, "ports.json"), ports)
    if not ports:
        ctx.say("no USB serial ports")
    return 0, None


IDENTIFY_S = 25                   # serial.identify: the UV-21 image's alive line comes every 10 s
IDENTIFY_MAX_S = 60
IDENTIFY_CAP = 65536              # bytes kept per port while listening
ROLE_BY_IDS = {"0456:b673": "the Pluto's console", "0483:5740": "the UV-380 (OpenRTX)",
               ICOM_IDS: "the IC-7100 (its CP2102 pair)", "1a86:7523": "a CH340 (the RT-950's Radtel cable is one)"}


def listen_ro(devs, seconds):
    """listen on each port for `seconds`, opened read-only (O_RDONLY: nothing can be written to
    the radio, so no PTT, no handshake), raw 115200 8N1 as both images report; {dev: bytes or the
    OSError that stopped the open}"""
    import select
    import termios
    fds, got = {}, {}
    for d in devs:
        try:
            fd = os.open(d, os.O_RDONLY | os.O_NOCTTY | os.O_NONBLOCK)
        except OSError as e:
            got[d] = e
            continue
        try:
            t = termios.tcgetattr(fd)
            t[0], t[1], t[3] = 0, 0, 0                       # raw: no input or line processing
            t[2] = termios.CS8 | termios.CREAD | termios.CLOCAL
            t[4] = t[5] = termios.B115200
            t[6][termios.VMIN], t[6][termios.VTIME] = 0, 0
            termios.tcsetattr(fd, termios.TCSANOW, t)
            termios.tcflush(fd, termios.TCIFLUSH)
        except termios.error as e:
            os.close(fd)
            got[d] = OSError(str(e))
            continue
        fds[fd], got[d] = d, b""
    end = time.monotonic() + seconds
    try:
        while fds:
            left = end - time.monotonic()
            if left <= 0:
                break
            ready, _, _ = select.select(list(fds), [], [], min(left, 0.5))
            for fd in ready:
                try:
                    b = os.read(fd, 4096)
                except BlockingIOError:
                    continue
                except OSError as e:                         # unplugged while listening
                    got[fds[fd]] = e
                    os.close(fd)
                    del fds[fd]
                    continue
                if len(got[fds[fd]]) < IDENTIFY_CAP:
                    got[fds[fd]] += b
    finally:
        for fd in fds:
            os.close(fd)
    return got


def heard_radio(data):
    """what a port's bytes say: k6 (the K6 image's "K6 ..." report lines), uv21 (the UV-21
    image's "alive" line), silent, unknown, or error"""
    if isinstance(data, Exception):
        return "error"
    k6, uv = b"K6 " in data, b"alive" in data
    if k6 != uv:
        return "k6" if k6 else "uv21"
    return "silent" if not data else "unknown"


ASSIGN_RE = re.compile(r"([a-z0-9]+)=([A-Za-z0-9._:+-]+)")


def identify_args(args):
    """serial.identify's args -> (save, {radio: port name}); ValueError on anything else.
    --reassign (with --assign) is kept in the list: serial_identify_step reads it"""
    save, assign, i = False, {}, 0
    while i < len(args):
        a = args[i]
        if a == "--save" and not save:
            save = True
        elif a == "--reassign" and args.count(a) == 1 and any(x.startswith("--assign") for x in args):
            pass
        elif a.startswith("--assign"):
            k, eq, v = a.partition("=")
            if k != "--assign":
                raise ValueError(a)
            if not eq:
                i += 1
                if i >= len(args):
                    raise ValueError("--assign needs RADIO=PORT")
                v = args[i]
            m = ASSIGN_RE.fullmatch(v)
            if not m or m.group(1) not in ASSIGN_RADIOS or m.group(1) in assign:
                raise ValueError(v)
            assign[m.group(1)] = m.group(2)
        else:
            raise ValueError(a)
        i += 1
    return save, assign


def identify_args_ok(args):
    try:
        identify_args(args)
    except ValueError:
        return False
    return True


def serial_identify_step(ctx, step):
    """serial.identify: which K-plug cable is on which radio, by listening (read-only) to each
    candidate port; --save writes the answer to cables.json. --assign RADIO=PORT names the port of
    a radio that says nothing (a stock UV-5R Mini): kept only if that port was listened to, heard
    silent, and is no other radio's"""
    args = list(step.get("args", []))
    save, assign = identify_args(args)
    seconds = float(step.get("seconds", IDENTIFY_S))
    ports = serial_ports()
    old = cable_map()
    cands = []
    for x in ports:
        role = ROLE_BY_IDS.get(x["ids"])
        x["role"] = role
        if not os.path.basename(x["dev"]).startswith("ttyUSB") or x["ids"] == ICOM_IDS:
            x["heard"] = "not listened to" + (f": {role}" if role else "")
        elif port_users(x["dev"]):
            x["heard"] = "busy (a process has it open)"
        else:
            cands.append(x)
    ctx.say(f"listening read-only for {seconds:g} s on {', '.join(x['dev'] for x in cands) or 'no port'}")
    got = listen_ro([x["dev"] for x in cands], seconds)
    for x in cands:
        d = got.get(x["dev"], b"")
        x["heard"] = heard_radio(d)
        x["bytes"] = None if isinstance(d, Exception) else len(d)
        if isinstance(d, Exception):
            x["error"] = str(d)
    pick, trouble = {}, []
    for radio in CABLE_ENV:
        xs = [x for x in cands if x["heard"] == radio]
        if len(xs) == 1:
            pick[radio] = (xs[0], "heard")
        elif xs:
            trouble.append(f"{CABLE_NAME[radio]}: heard on {len(xs)} ports")
    kplug = [x for x in cands if (x["ids"] or "").startswith(KPLUG_IDS)]
    moved = []                                   # radios whose port --reassign gave to another
    for radio, name in assign.items():
        xs = [x for x in ports if name in (x.get("by_path"), x.get("by_id"))]
        x = xs[0] if len(xs) == 1 else None
        why = (f"no port named {name}" if not xs else f"{len(xs)} ports share the name {name} (use its by-path name)"
               if len(xs) > 1 else None)
        if x is not None and why is None:
            other = mapped_radio(x, old)
            taken = next((r for r, (p, _) in pick.items() if p is x), None)
            if x not in cands:
                why = f"{x['dev']} was not listened to ({x['heard']})"
            elif x["heard"] != "silent":
                why = f"{x['dev']} is not silent (heard {x['heard']}): a stock radio says nothing"
            elif taken:
                why = f"{x['dev']} is {CABLE_NAME[taken]} (heard on it now)"
            elif other and other != radio and not (other == "uv21" and "--reassign" in args):
                # --reassign: the UV-21's image says "alive" every 10 s, so its port heard silent
                # has no UV-21 on it (Jeff moved the Mini onto that cable, 2026-12-06); the K6 is
                # silent between events, so its port is never given away
                why = f"{x['dev']} is {CABLE_NAME[other]} in {cables_path()}"
        if why:
            trouble.append(f"{CABLE_NAME[radio]}: --assign {name}: {why}")
        else:
            pick[radio] = (x, "named by the job (--assign), heard silent")
            if other and other != radio:
                moved.append(other)
    if "k6" not in pick and "uv21" in pick:          # (after --assign: a named port is never the K6's)
        rest = [x for x in kplug if all(x is not p for p, _ in pick.values())]
        if len(rest) == 1 and rest[0]["heard"] == "silent":   # the K6 says nothing between events
            pick["k6"] = (rest[0], "the other PL2303 (silent; the UV-21 was heard on its own cable)")
    for x in ports:
        y = masked(x)
        r = next((r for r, (p, _) in pick.items() if p is x), None)
        ctx.say(port_line(y, old) + f": heard {x['heard']}" + (f" ({x['bytes']} bytes)" if x.get("bytes") else "")
                + (f" -> {CABLE_NAME[r]}, {pick[r][1]}" if r else ""))
    out = {"ports": [masked(x) for x in ports], "found": {}, "trouble": trouble, "saved": False}
    for r, (x, how) in pick.items():
        out["found"][r] = {"port": masked(x).get("by_id") if (stable_link(x) or "").startswith("/dev/serial/by-id/")
                           else x.get("by_path"), "dev": x["dev"], "how": how}
    for t in trouble:
        ctx.say(t)
    if save and pick and not trouble:
        m = {k: v for k, v in old.items() if k not in moved or k in pick}
        for r, (x, how) in pick.items():
            link = stable_link(x)
            if not link:
                trouble.append(f"{CABLE_NAME[r]}: {x['dev']} has no by-path or unique by-id name to save")
                continue
            m = {k: v for k, v in m.items() if v["link"] != link}
            m[r] = {"link": link, "ids": x["ids"], "how": how, "job": ctx.job["id"], "at": utcnow()}
        if not trouble:
            os.makedirs(os.path.dirname(cables_path()), exist_ok=True)
            put_json(cables_path(), m)
            out["saved"] = True
            ctx.say(f"saved {cables_path()}: " + ", ".join(f"{CABLE_NAME[r]} = {os.path.basename(e['link'])}"
                                                           if "/by-path/" in e["link"] else f"{CABLE_NAME[r]} = its by-id name"
                                                           for r, e in sorted(m.items())))
    put_json(os.path.join(ctx.rd, "identify.json"), out)
    if trouble:
        return 1, "; ".join(trouble)
    if save and not pick:
        return 1, "no radio heard on any cable: nothing saved (are they on, and on our images?)"
    return 0, None


KPLUG_OPTS = ("--ident", "--model", "--extra", "--listen-s")
# bench_kplug.py's own lists (tests/test_bench_runner.py keeps them equal); copied so the installed
# runner in $BLOWFANG_WORK/bin needs no new file beside it
KPLUG_IDENTS = ("color", "f8hppro", "gmrs5rh", "normal")
KPLUG_MODELS = ("UV-21ProV2", "UV-21ProGPS", "UV-17Pro", "UV-17ProGPS", "5RM", "UV-5RH", "GM-5RH", "UV-5R Mini",
                "UV-32")
KPLUG_EXTRA_MAX = 512


def kplug_extra(s):
    """bench_kplug's --extra: '0xB000' or '0xB000:0xC000' (END exclusive) -> how many 64-byte blocks"""
    m = re.fullmatch(r"(0x[0-9a-fA-F]{1,4})(?::(0x[0-9a-fA-F]{1,5}))?", s)
    if not m:
        raise ValueError(f"--extra {s}: 0xADDR or 0xSTART:0xEND")
    a = int(m.group(1), 16)
    b = int(m.group(2), 16) if m.group(2) else a + 0x40
    if a % 0x40 or b % 0x40 or not a < b <= 0x10000:
        raise ValueError(f"--extra {s}: 0x40-aligned, START < END <= 0x10000")
    return (b - a) // 0x40


def check_kplug_args(args, what, problems):
    """bench_kplug read's own options only, each value one of its known ones"""
    i, extra = 0, 0
    while i < len(args):
        k, _, v = args[i].partition("=")
        if k not in KPLUG_OPTS:
            problems.append(f"{what}: '{args[i]}': only {', '.join(KPLUG_OPTS)}")
            return
        if not _:
            if i + 1 >= len(args):
                problems.append(f"{what}: {k} needs a value")
                return
            i, v = i + 1, args[i + 1]
        i += 1
        if k == "--ident" and v not in KPLUG_IDENTS:
            problems.append(f"{what}: --ident {v}: one of {', '.join(KPLUG_IDENTS)}")
        elif k == "--model" and v not in KPLUG_MODELS:
            problems.append(f"{what}: --model {v}: one of {', '.join(KPLUG_MODELS)}")
        elif k == "--listen-s":
            try:
                ok = 0 <= float(v) <= 10
            except ValueError:
                ok = False
            if not ok:
                problems.append(f"{what}: --listen-s {v}: 0..10")
        elif k == "--extra":
            try:
                extra += kplug_extra(v)
            except ValueError as e:
                problems.append(f"{what}: {e}")
    if extra > KPLUG_EXTRA_MAX:
        problems.append(f"{what}: --extra asks for {extra} blocks; {KPLUG_EXTRA_MAX} at most")


KDH_APP_MAX = 0xF000                         # uv21_kdh.APP_MAX: the bootloader's app area
# the KDH bootloader's radios and their app areas (uv21_kdh.RADIOS; tests/test_bench_kdh.py keeps
# them equal): "radio" on a kdh.* step picks the cable, the app area and the private folder; no
# "radio" is the UV-21, as before the UV-32
KDH_RADIOS = {"uv21": KDH_APP_MAX, "uv32": 0x1E000}
KDH_STEPS = ("kdh.probe", "kdh.dump", "kdh.flash", "kdh.console", "kdh.identify")
# the radios no kdh.flash goes to without a kdh.identify before it in the same job
# (uv21_kdh.RADIOS[...]["identify"]; tests/test_bench_kdh.py keeps them equal)
KDH_IDENTIFY = ("uv32",)
KDH_FLAGS = {"kdh.dump": ("--extras", "--reset")}   # no value: the UV-32 dumper's 'X' and 'R'
KDH_OPTS = {"kdh.probe": ("--listen-s", "--wait-boot-s", "--boot-baud"),
            "kdh.identify": ("--listen-s",),
            "kdh.dump": ("--passes", "--timeout-s"),
            "kdh.console": ("--listen-s", "--send", "--seconds", "--baud"),
            "kdh.flash": ("--listen-after-s",)}
KDH_AFTER_MAX_S = 120                        # kdh.flash --listen-after-s: inside the step's 300 s
KDH_BAUDS = ("57600", "115200")             # uv21_kdh.BAUDS
KDH_CONSOLE_SAFE = "?irlp"                   # uv21_kdh.CONSOLE_SAFE: the bring-up image's read-only commands
KDH_CONSOLE_MAX_S = 240                      # under the step's 300 s
KDH_DUMP_MAX_S = 3000                        # under the step's 3600 s


def kdh_console_bg(step):
    """may this step read the UV-21's cable in the background (a Pluto send meanwhile)? Only a
    kdh.console told to send nothing (--send "": uv21_kdh's console only reads then; with no
    --send at all it sends its default "i")"""
    args = [str(a) for a in step.get("args") or []]
    sends = [args[i + 1] for i, a in enumerate(args[:-1]) if a == "--send"] + \
        [a[len("--send="):] for a in args if a.startswith("--send=")]
    return step.get("do") == "kdh.console" and sends == [""]


def check_kdh_args(do, args, what, problems):
    """uv21_kdh probe / dump: their own options only, in range"""
    i = 0
    while i < len(args):
        k, eq, v = args[i].partition("=")
        if args[i] in KDH_FLAGS.get(do, ()):
            i += 1
            continue
        if k not in KDH_OPTS[do]:
            problems.append(f"{what}: '{args[i]}': only {', '.join(KDH_OPTS[do] + KDH_FLAGS.get(do, ()))}")
            return
        if not eq:
            if i + 1 >= len(args):
                problems.append(f"{what}: {k} needs a value")
                return
            i, v = i + 1, args[i + 1]
        i += 1
        try:
            x = float(v)
        except ValueError:
            x = None
        if k == "--passes" and v not in ("1", "2", "3"):
            problems.append(f"{what}: --passes {v}: 1, 2 or 3")
        elif k == "--timeout-s" and not (x is not None and 60 <= x <= KDH_DUMP_MAX_S):
            problems.append(f"{what}: --timeout-s {v}: 60..{KDH_DUMP_MAX_S}")
        elif k == "--listen-s" and not (x is not None and 0 <= x <= 10):
            problems.append(f"{what}: --listen-s {v}: 0..10")
        elif k == "--wait-boot-s" and not (x is not None and 0 <= x <= 200):
            problems.append(f"{what}: --wait-boot-s {v}: 0..200")
        elif k == "--send" and not (len(v) <= 8 and set(v) <= set(KDH_CONSOLE_SAFE)):
            problems.append(f"{what}: --send {v}: 0..8 of {KDH_CONSOLE_SAFE} (\"\": only listen)")
        elif k == "--seconds" and not (x is not None and 1 <= x <= KDH_CONSOLE_MAX_S):
            problems.append(f"{what}: --seconds {v}: 1..{KDH_CONSOLE_MAX_S}")
        elif k == "--listen-after-s" and not (x is not None and 0 <= x <= KDH_AFTER_MAX_S):
            problems.append(f"{what}: --listen-after-s {v}: 0..{KDH_AFTER_MAX_S}")
        elif k in ("--boot-baud", "--baud") and v not in KDH_BAUDS:
            problems.append(f"{what}: {k} {v}: {' or '.join(KDH_BAUDS)}")


def check_pluto_ble(job, step, what, problems):
    """rx OUT.json into the run folder, one of our own addresses, known options within their limits"""
    args = step.get("args") or []
    if len(args) < 2 or args[0] != "rx":
        problems.append(f"{what}: args are rx OUT.json --addr ADDRESS [--channel 37|38|39] [--seconds S]"
                        " [--gain DB] [--by-data] [--hz F]")
        return
    out = os.path.realpath(os.path.expanduser(args[1]))
    if os.path.dirname(out) != os.path.realpath(run_dir(job["id"])) or not out.endswith(".json"):
        problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    rest, i, seen = args[2:], 0, []
    while i < len(rest):
        k = rest[i].split("=", 1)[0]
        if k not in PLUTO_BLE_OPTS or (PLUTO_BLE_OPTS[k] == 0 and "=" in rest[i]):
            problems.append(f"{what}: '{rest[i]}': only {', '.join(PLUTO_BLE_OPTS)} (no --keep: a raw capture"
                            " holds the neighbours' advertising)")
            return
        seen.append(k)
        i += 1 if PLUTO_BLE_OPTS[k] == 0 or "=" in rest[i] else 2
    if i != len(rest) or len(seen) != len(set(seen)):
        problems.append(f"{what}: every option once, each with its value")
        return
    addr = opts(args, "--addr")
    if not addr or addr[0].upper() not in PLUTO_BLE_ADDRS:
        problems.append(f"{what}: --addr: one of our own radios ({', '.join(PLUTO_BLE_ADDRS)})")

    def num(name, lo, hi, whole=False):
        for v in opts(args, name):
            try:
                x = float(v)
            except ValueError:
                x = None
            if x is None or not lo <= x <= hi or (whole and x != int(x)):
                problems.append(f"{what}: {name} {v}: {lo:g}..{hi:g}")

    for v in opts(args, "--channel"):
        if v not in ("37", "38", "39"):
            problems.append(f"{what}: --channel {v}: 37, 38 or 39 (the advertising channels)")
    num("--seconds", 1, PLUTO_BLE_MAX_S)
    num("--gain", 0, 73, whole=True)
    num("--hz", 2_400_000_000, 2_483_500_000, whole=True)   # receive only: anywhere in the 2.4 GHz band
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "pluto_ble.py")):
        problems.append(f"{what}: the checkout has no tools/pluto_ble.py (main from 2026-12-07)")


def opt_pairs(rest, table):
    """{option: value} of a step's options, or None when they are not option-value pairs of the table"""
    rest, i, got = list(rest), 0, {}
    while i < len(rest):
        k, eq, v = rest[i].partition("=")
        if not eq:
            if i + 1 >= len(rest):
                return None
            v = rest[i + 1]
        if k not in table or k in got:
            return None
        got[k] = v
        i += 1 if eq else 2
    return got


def opt_numbers(got, table, what, problems):
    """{option: number} of the options the table gives limits for; one out of them is a problem"""
    num = {}
    for k, lim in table.items():
        if lim is None or k not in got:
            continue
        try:
            x = float(got[k])
        except ValueError:
            x = None
        if x is None or not lim[0] <= x <= lim[1] or (lim[2] and x != int(x)):
            problems.append(f"{what}: {k} {got[k]}: {lim[0]:g}..{lim[1]:g}")
        else:
            num[k] = x
    return num


def ble_kiss_opts(args):
    """{option: value} of a ble.kiss step's options, or None when they are not option-value pairs"""
    return opt_pairs(args[2:], BLE_KISS_OPTS)


def tnc_opts(step):
    """a tnc step's ({option: value} or None, its table, where its options begin)"""
    args = step.get("args") or []
    table, first = (TNC_SERVE_OPTS, 1) if step["do"] == "tnc.serve" else (TNC_PLAIN_OPTS, 2)
    return opt_pairs(args[first:], table), table, first


def check_tnc(job, step, what, problems):
    """tnc.serve: one of our radios behind two of the bench's own TCP ports, for a time; tnc.plain:
    a few test frames to those ports, its result into the run folder; and the job's claim on the
    channel the radio sends them on"""
    args, serve = step.get("args") or [], step["do"] == "tnc.serve"
    got, table, first = tnc_opts(step)
    if len(args) < first or args[0] != ("serve" if serve else "plain") or got is None:
        problems.append(f"{what}: args are {'serve' if serve else 'plain OUT.json'} [{'] ['.join(k + ' V' for k in table)}],"
                        " every option once, each with its value")
        return
    rd = os.path.realpath(run_dir(job["id"]))
    if not serve:
        out = os.path.realpath(os.path.expanduser(args[1]))
        if os.path.dirname(out) != rd or not out.endswith(".json"):
            problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    num = opt_numbers(got, table, what, problems)
    for k in ("--kiss-port", "--cmd-port", "--seconds"):
        if k not in got:
            problems.append(f"{what}: {k} must be given (the bench's own ports: KISS {TNC_KISS_PORTS[0]}.."
                            f"{TNC_KISS_PORTS[1]}, commands {TNC_CMD_PORTS[0]}..{TNC_CMD_PORTS[1]}; never Ragtime's"
                            " own 8100 and 8300)")
    if serve:
        if got.get("--addr", PLUTO_BLE_ADDRS[0]).upper() not in PLUTO_BLE_ADDRS:
            problems.append(f"{what}: --addr: one of our own radios ({', '.join(PLUTO_BLE_ADDRS)})")
        o = got.get("--out")
        if o is not None and ("/" in o or o.startswith(".") or not o.endswith(".json")):
            problems.append(f"{what}: --out is a plain NAME.json in the job's run folder")
        f, pat = got.get("--start-file"), got.get("--start-pattern")
        if (f is None) != (pat is None):
            problems.append(f"{what}: --start-file and --start-pattern go together")
        if f is not None and ("/" in f or f.startswith(".") or not f):
            problems.append(f"{what}: --start-file is a plain name in the job's run folder (mini-system.out)")
        if pat is not None:
            try:
                re.compile(pat)
            except re.error:
                problems.append(f"{what}: --start-pattern is not a regex")
        need = num.get("--seconds", 0) + (num.get("--start-wait", BLE_KISS_DEFAULT_S[1]) if f else 0) + 30
    else:
        if got.get("--call", TNC_CALL) != TNC_CALL:
            problems.append(f"{what}: --call {TNC_CALL}: a test frame names its sender and goes out on the air")
        sizes = got.get("--send", "")
        if not re.fullmatch(r"(\d+(,\d+)*)?", sizes):
            problems.append(f"{what}: --send: the test frames' sizes in bytes with commas (30,255)")
        else:
            sizes = [int(x) for x in sizes.split(",") if x]
            piece = int(num.get("--frame", 40)) - 2
            if len(sizes) > TNC_SEND_MAX or any(not 20 <= n <= 255 or -(-n // piece) > 15 for n in sizes):
                problems.append(f"{what}: --send: up to {TNC_SEND_MAX} frames of 20 to 255 bytes, each 15 pieces at"
                                " most at its --frame")
        need = num.get("--seconds", 0) + 30
    if claim_hz(job) is None:
        problems.append(f"{what}: the radio sends what it is given on {kb.mhz(kb.PAGER_HZ)}: the job claims"
                        " that channel (freq_mhz), not \"bench\"")
    else:
        check_tx_hz(job, kb.PAGER_HZ, what + " (the radio sends what it is given there)", problems)
    t = step.get("timeout", STEP_TIMEOUT[step["do"]])
    if not step.get("background") and isinstance(t, (int, float)) and t < need:
        problems.append(f"{what}: timeout must cover --seconds{', --start-wait' if serve else ''} and 30 s more ({need:g} s)")
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "bench_tnc.py")):
        problems.append(f"{what}: the checkout has no tools/bench_tnc.py (main from 2026-12-08)")


def check_ble_kiss(job, step, what, problems):
    """link OUT.json into the run folder, one of our own radios, a few short frames, and the
    job's claim on the channel the radio answers them on"""
    args = step.get("args") or []
    if len(args) < 2 or args[0] != "link":
        problems.append(f"{what}: args are link OUT.json [{'] ['.join(k + ' V' for k in BLE_KISS_OPTS)}]")
        return
    out = os.path.realpath(os.path.expanduser(args[1]))
    if os.path.dirname(out) != os.path.realpath(run_dir(job["id"])) or not out.endswith(".json"):
        problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    got = ble_kiss_opts(args)
    if got is None:
        problems.append(f"{what}: only {', '.join(BLE_KISS_OPTS)}, every option once, each with its value")
        return
    if got.get("--addr", PLUTO_BLE_ADDRS[0]).upper() not in PLUTO_BLE_ADDRS:
        problems.append(f"{what}: --addr: one of our own radios ({', '.join(PLUTO_BLE_ADDRS)})")
    if got.get("--service", "kiss") not in BLE_KISS_SERVICES:
        problems.append(f"{what}: --service is one of {', '.join(BLE_KISS_SERVICES)}")
    num = opt_numbers(got, BLE_KISS_OPTS, what, problems)
    for k in ("--text", "--expect"):
        t = got.get(k)
        if t is None or (k == "--expect" and t == ""):
            continue
        try:
            full = t % BLE_KISS_OPTS["--frames"][1]
        except (TypeError, ValueError):
            full = None
        if full is None or full == t or len(full) > BLE_KISS_TEXT_MAX or not all(32 <= ord(c) < 127 for c in full):
            problems.append(f"{what}: {k} '{t}': plain text of {BLE_KISS_TEXT_MAX} characters at most with one"
                            " %d place for the frame's number (PING %02d)")
    f, pat = got.get("--start-file"), got.get("--start-pattern")
    if (f is None) != (pat is None):
        problems.append(f"{what}: --start-file and --start-pattern go together")
    if f is not None and ("/" in f or f.startswith(".") or not f):
        problems.append(f"{what}: --start-file is a plain name in the job's run folder (mini-system.out)")
    if pat is not None:
        try:
            re.compile(pat)
        except re.error:
            problems.append(f"{what}: --start-pattern is not a regex")
    if claim_hz(job) is None:
        problems.append(f"{what}: the radio sends what it is written on {kb.mhz(kb.PAGER_HZ)}: the job claims"
                        " that channel (freq_mhz), not \"bench\"")
    else:
        check_tx_hz(job, kb.PAGER_HZ, what + " (the radio sends what it is written there)", problems)
    need = num.get("--seconds", BLE_KISS_DEFAULT_S[0]) + (num.get("--start-wait", BLE_KISS_DEFAULT_S[1]) if f else 0) + 30
    t = step.get("timeout", STEP_TIMEOUT["ble.kiss"])
    if not step.get("background") and isinstance(t, (int, float)) and t < need:
        problems.append(f"{what}: timeout must cover --seconds, --start-wait and 30 s more ({need:g} s)")
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "bench_ble.py")):
        problems.append(f"{what}: the checkout has no tools/bench_ble.py (main from 2026-12-07)")


def check_ble_kbd(job, step, what, problems):
    """standin OUT.json into the run folder, --log the radio module's lines there, a short test line"""
    args = step.get("args") or []
    if len(args) < 2 or args[0] != "standin":
        problems.append(f"{what}: args are standin OUT.json --log NAME [{'] ['.join(k + ' V' for k in BLE_KBD_OPTS if k != '--log')}]")
        return
    out = os.path.realpath(os.path.expanduser(args[1]))
    if os.path.dirname(out) != os.path.realpath(run_dir(job["id"])) or not out.endswith(".json"):
        problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    got = opt_pairs(args[2:], BLE_KBD_OPTS)
    if got is None:
        problems.append(f"{what}: only {', '.join(BLE_KBD_OPTS)}, every option once, each with its value")
        return
    num = opt_numbers(got, BLE_KBD_OPTS, what, problems)
    f = got.get("--log")
    if f is None or "/" in f or f.startswith(".") or not f:
        problems.append(f"{what}: --log is a plain name in the job's run folder (mini-system.out)")
    t = got.get("--text", "AG7EW 73")
    if not t or len(t) > BLE_KBD_TEXT_MAX or not all(32 <= ord(c) < 127 for c in t):
        problems.append(f"{what}: --text: plain text of {BLE_KBD_TEXT_MAX} characters at most")
    k = got.get("--keys")
    if k is not None and ("--text" in got or not k or len(k) > BLE_KBD_KEYS_MAX or
                          not all(32 <= ord(c) < 127 for c in k)):
        problems.append(f"{what}: --keys (instead of --text): plain text of {BLE_KBD_KEYS_MAX} characters at most, "
                        "keys named as {ENTER} {UP} {DOWN}, pauses as {WAITn}")
    pat = got.get("--start-pattern")
    if pat is not None:
        try:
            re.compile(pat)
        except re.error:
            problems.append(f"{what}: --start-pattern is not a regex")
    need = num.get("--seconds", BLE_KBD_DEFAULT_S[0]) + num.get("--start-wait", BLE_KBD_DEFAULT_S[1]) + 30
    t = step.get("timeout", STEP_TIMEOUT["ble.kbd"])
    if not step.get("background") and isinstance(t, (int, float)) and t < need:
        problems.append(f"{what}: timeout must cover --seconds, --start-wait and 30 s more ({need:g} s)")
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "bench_kbd.py")):
        problems.append(f"{what}: the checkout has no tools/bench_kbd.py (main from 2026-12-08)")


def check_ble_bms(job, step, what, problems):
    """read OUT.json into the run folder, --name one of Jeff's own batteries"""
    args = step.get("args") or []
    if len(args) < 2 or args[0] != "read":
        problems.append(f"{what}: args are read OUT.json --name NAME [{'] ['.join(k + ' V' for k in BLE_BMS_OPTS if k != '--name')}]")
        return
    out = os.path.realpath(os.path.expanduser(args[1]))
    if os.path.dirname(out) != os.path.realpath(run_dir(job["id"])) or not out.endswith(".json"):
        problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    got = opt_pairs(args[2:], BLE_BMS_OPTS)
    if got is None:
        problems.append(f"{what}: only {', '.join(BLE_BMS_OPTS)}, every option once, each with its value")
        return
    num = opt_numbers(got, BLE_BMS_OPTS, what, problems)
    if got.get("--name") not in BLE_BMS_NAMES:
        problems.append(f"{what}: --name is one of Jeff's own batteries ({', '.join(BLE_BMS_NAMES)})")
    need = num.get("--scan", 30) + num.get("--listen", 5) + num.get("--reads", 3) * (num.get("--every", 5) + 3) + 60
    t = step.get("timeout", STEP_TIMEOUT["ble.bms"])
    if not step.get("background") and isinstance(t, (int, float)) and t < need:
        problems.append(f"{what}: timeout must cover the scan, the listen, the reads and 60 s more ({need:g} s)")
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "bench_bms.py")):
        problems.append(f"{what}: the checkout has no tools/bench_bms.py (main from 2026-12-16)")


def check_bt_hf(job, step, what, problems):
    """headset OUT.json into the run folder, --log the radio module's lines there"""
    args = step.get("args") or []
    if len(args) < 2 or args[0] != "headset":
        problems.append(f"{what}: args are headset OUT.json --log NAME [{'] ['.join(k + ' V' for k in BT_HF_OPTS if k != '--log')}]")
        return
    out = os.path.realpath(os.path.expanduser(args[1]))
    if os.path.dirname(out) != os.path.realpath(run_dir(job["id"])) or not out.endswith(".json"):
        problems.append(f"{what}: '{args[1]}': the output is a plain NAME.json in the job's run folder (run:NAME.json)")
    got = opt_pairs(args[2:], BT_HF_OPTS)
    if got is None:
        problems.append(f"{what}: only {', '.join(BT_HF_OPTS)}, every option once, each with its value")
        return
    num = opt_numbers(got, BT_HF_OPTS, what, problems)
    f = got.get("--log")
    if f is None or "/" in f or f.startswith(".") or not f:
        problems.append(f"{what}: --log is a plain name in the job's run folder (mini-system.out)")
    pat = got.get("--start-pattern")
    if pat is not None:
        try:
            re.compile(pat)
        except re.error:
            problems.append(f"{what}: --start-pattern is not a regex")
    need = num.get("--seconds", BT_HF_DEFAULT_S[0]) + num.get("--start-wait", BT_HF_DEFAULT_S[1]) + 30
    t = step.get("timeout", STEP_TIMEOUT["bt.hf"])
    if not step.get("background") and isinstance(t, (int, float)) and t < need:
        problems.append(f"{what}: timeout must cover --seconds, --start-wait and 30 s more ({need:g} s)")
    if not os.path.isfile(os.path.join(job_checkout(job), "tools", "bench_hfp.py")):
        problems.append(f"{what}: the checkout has no tools/bench_hfp.py (main from 2026-12-08)")


def ble_python():
    """the bench's Python that has bleak (hamlet: ~/blowfang-work/venvs/ble), else the runner's own"""
    v = os.path.join(work(), "venvs", "ble", "bin", "python")
    return v if os.path.isfile(v) else py()


def job_sotto(job):
    return os.path.realpath(os.path.expanduser(job["sotto"])) if job.get("sotto") else None


def check_decode(job, step, what, problems):
    """a known decoder, its files in the job's folder or run folder, sotto when it needs it"""
    args = step.get("args") or []
    d = DECODERS.get(args[0]) if args else None
    if d is None:
        problems.append(f"{what}: args[0] must be a decoder: {', '.join(DECODERS)}")
        return
    if len(args) - 1 != len(d["args"]):
        problems.append(f"{what}: {args[0]} takes {len(d['args'])} files ({', '.join(d['args'])})")
        return
    rd = os.path.realpath(run_dir(job["id"]))
    for kind, a in zip(d["args"], args[1:]):
        p = os.path.realpath(os.path.expanduser(a))
        if kind == "out" and os.path.dirname(p) != rd:
            problems.append(f"{what}: '{a}': an output is a plain name in the job's run folder (run:NAME)")
        elif kind == "in" and not (a.startswith(("/", "~")) and under(p, [os.path.realpath(work())])):
            problems.append(f"{what}: '{a}': an input is a file in the job's folder or run folder (job:NAME, run:NAME)")
    if step.get("background"):
        problems.append(f"{what}: a decode runs in the foreground")
    if d["repo"] == "sotto" and not (job_sotto(job) and os.path.isdir(job_sotto(job))):
        problems.append(f"{what}: {args[0]} runs from sotto: the job needs sotto_commit (inbox) or sotto"
                        " (a worktree, local)")


def decode_step(ctx, step, env, timeout):
    """build what the decoder needs, then run it (DECODERS); both inside the step's timeout"""
    d = DECODERS[step["args"][0]]
    cwd = job_checkout(ctx.job) if d["repo"] == "blowfang" else job_sotto(ctx.job)
    end = time.monotonic() + timeout
    for b in d["build"]:
        rc, why = run_proc(ctx, list(b), cwd, max(1.0, end - time.monotonic()), env)
        if rc or why:
            return rc or 1, why or f"'{' '.join(b)}' exited {rc}"
    argv = [py()] + [a.format(*step["args"][1:]) for a in d["argv"]]
    return run_proc(ctx, argv, cwd, max(1.0, end - time.monotonic()), env)


def check_uv380_cmd(job, c, what, problems):
    if not UV380_CMD_RE.match(c):
        problems.append(f"{what}: '{c}' is not a UV-380 bench command (tune, listen [0|1], power 0,"
                        " zero 1|2, phy fsk|rng|m17|ysf|dmr, emph 0|1, trim N, gain N, freq 441850|440850)")
        return
    k, _, v = c.partition(" ")
    if k == "trim" and abs(int(v)) > 8000:
        problems.append(f"{what}: '{c}': trim -8000..8000 Hz")
    elif k == "gain" and not -12 <= int(v) <= 15:
        problems.append(f"{what}: '{c}': gain -12..15 dB")
    elif k == "freq":
        if int(v) * 1000 not in UV380_SEND_HZ:
            problems.append(f"{what}: '{c}': the UV-380's channels are 441850 and 440850 kHz")
        else:
            check_tx_hz(job, int(v) * 1000, what, problems)


def check_soapyfang(args, what, problems):
    """--minutes M (required, up to SOAPYFANG_MAX_MIN), --image and --syms (a prebuilt port.bin and
    its llvm-nm listing: hamlet has no thumbv7em target), and optionally --gain 0..71 (receive),
    --center HZ (the first window, 70 MHz-6 GHz), --rate HZ (0.6-4 MS/s), --dbm-offset DB, and
    --radio uv21 (the default) or rt950 (the RT-950 SURF image: the CI artifact rt950-surf2's .bin
    and .syms)"""
    if len(args) % 2:
        problems.append(f"{what}: args are --option value pairs")
        return
    got = {}
    for k, v in zip(args[0::2], args[1::2]):
        if k not in SOAPYFANG_OPTS:
            problems.append(f"{what}: '{k}': only {', '.join(SOAPYFANG_OPTS)} (the runner sets the source,"
                            " host and port)")
            continue
        got[k] = v
    for k in ("--minutes", "--image", "--syms"):
        if k not in got:
            problems.append(f"{what}: needs {k}")
    if got.get("--radio", "uv21") not in SOAPYFANG_RADIOS:
        problems.append(f"{what}: --radio {got['--radio']}: only {' or '.join(SOAPYFANG_RADIOS)}")
    try:
        for k, lo, hi in (("--minutes", 0.1, SOAPYFANG_MAX_MIN), ("--gain", 0, 71),
                          ("--center", 70e6, 6e9), ("--rate", 6e5, 4e6), ("--dbm-offset", -200, 200)):
            if k in got and not lo <= float(got[k]) <= hi:
                problems.append(f"{what}: {k} {got[k]} is outside {lo:g}..{hi:g}")
    except ValueError as e:
        problems.append(f"{what}: {e}")
    for k in ("--image", "--syms"):
        if k in got and not os.path.isfile(os.path.expanduser(got[k])):
            problems.append(f"{what}: {k} {got[k]} does not exist")
    if "--drive" in got:
        toks = got["--drive"].split()
        bad = [t for t in toks if not SOAPYFANG_DRIVE_RE.match(t)]
        if not toks or bad:
            problems.append(f"{what}: --drive '{' '.join(bad) or got['--drive']}': steps are w<seconds>,"
                            " s<name> or a key name")
        elif sum(float(t[1:]) for t in toks if t[0] == "w" and t[1:2].isdigit()) > 60 * float(got.get("--minutes", 0) or 0):
            problems.append(f"{what}: --drive waits longer than --minutes")


def ic7100_ok_mode(job):
    """the IC-7100 entry of Jeff's OK for this job (bench_jeff_ok.py): (hz, mode), else None"""
    jo = jeff_ok_table(job)
    try:
        e = jo.entry(job.get("id"), rig="ic7100") if jo else None
    except TypeError:                                   # a copy from before rig entries
        e = None
    return (e["hz"], e["mode"]) if e else None


def ic7100_ok_modes(job, hz):
    """the extra modes ic7100.tune may set on hz: the OK'd entry's, on its own frequency"""
    ok = ic7100_ok_mode(job)
    return (ok[1],) if ok and ok[0] == hz else ()


def ic7100_limits(job, what, problems, keys=True):
    p = job.get("ic7100_power_max", 0.0)
    if not isinstance(p, (int, float)) or not 0 <= p <= IC7100_POWER_CAP:
        problems.append(f"{what}: ic7100_power_max {p} is outside 0..{IC7100_POWER_CAP}")


def check_relay(job, args, what, problems):
    """pluto_bench relay: sends on 70 cm while the Pluto hears a repeater's output (Jeff's cross-band
    repeater onto 145.750, 2026-12-15): the whole bench, a staged WAV, the sends inside the step"""
    if job.get("freq_mhz") != "bench":
        problems.append(f"{what}: relay hears a second band, so it claims the whole bench (freq_mhz \"bench\")")
    if "--hz" not in args or "--rx-hz" not in args:
        problems.append(f"{what}: relay needs --hz (its send, inside 70 cm) and --rx-hz (the repeater's output)")
    for f in opts(args, "--rx-hz"):
        if not 70_000_000 <= as_hz(f) <= 6_000_000_000:
            problems.append(f"{what}: relay --rx-hz {f} is outside 70 MHz..6 GHz")
    if "--rf-off" in args or "--rate" in args:
        problems.append(f"{what}: relay takes no --rf-off or --rate in a job")
    for o in opts(args, "--out"):
        if "/" in o or o.startswith(".") or not o.endswith(".json"):
            problems.append(f"{what}: relay --out is a plain NAME.json in the job's run folder")
    for d in opts(args, "--decode"):
        mode, _, prof = d.partition(":")
        if mode != "pigfsk" or prof not in RELAY_PROFILES:
            problems.append(f"{what}: relay --decode is pigfsk:{'|'.join(RELAY_PROFILES)}")
    gains = [g for gs in opts(args, "--gains") for g in gs.split(",") if g.strip()]
    if not 0 < len(gains) <= RELAY_GAINS_MAX:
        problems.append(f"{what}: relay --gains: 1..{RELAY_GAINS_MAX} of them")
    wav = os.path.expanduser(args[1]) if len(args) > 1 else ""
    try:
        import wave
        with wave.open(wav) as w:
            secs = w.getnframes() / w.getframerate()
    except (OSError, EOFError, wave.Error):
        problems.append(f"{what}: relay needs a staged 16-bit WAV as its first argument")
        return
    try:
        pause = float((opts(args, "--pause") or ["3"])[-1])
    except ValueError:
        pause = 1e9
    total = len(gains) * (secs + RELAY_SEND_EXTRA_S + pause)
    if secs + 8 > 180 or total > STEP_TIMEOUT["pluto"] - 60:
        problems.append(f"{what}: relay: {len(gains)} sends of {secs:.0f} s (with IDs, pauses and decodes about"
                        f" {total:.0f} s) do not fit one send of 180 s or the step's {STEP_TIMEOUT['pluto']} s")
    if not os.path.isfile(os.path.join(job_checkout(job), "modem", "pigfsk.py")):
        problems.append(f"{what}: the checkout has no modem/pigfsk.py")


def check_pluto_checkout(job, what, problems):
    co = job_checkout(job)
    kbp = os.path.join(co, "tools", "k6_bench.py")
    try:
        ok = "def note_self_ided" in open(kbp).read()
    except OSError:
        ok = False
    if not ok:
        problems.append(f"{what}: the checkout {co} predates the keeper fix (3a72067): Pluto sends would"
                        " make the keeper key the IC-7100")


def job_checkout(job):
    return os.path.realpath(os.path.expanduser(job.get("checkout") or default_checkout()))


def job_sources(job):
    """where the UV-380 and UV-21 module steps take their module source from: "sources" (a worktree, such as
    an inbox job's sources_commit) or the checkout. The tools always run from the checkout"""
    return os.path.realpath(os.path.expanduser(job["sources"])) if job.get("sources") else job_checkout(job)


def check_job(job):
    """the problems with a job (empty: it may run)"""
    problems = []
    if not isinstance(job, dict):
        return ["the job is not a JSON object"]
    if not ID_RE.match(str(job.get("id", ""))):
        problems.append("id: lower case letters, digits, . _ -, up to 64")
    if not WHO_RE.match(str(job.get("who", ""))):
        problems.append("who: one short word (the thread), the bench claim's name")
    f = job.get("freq_mhz", 440.850)
    if f != "bench":
        try:
            if not kb.in_band(as_hz(f)):
                problems.append(f"freq_mhz {f}: the claim must be a 70 cm channel (430.010-449.990) or \"bench\"")
        except (TypeError, ValueError):
            problems.append(f"freq_mhz {f!r}: MHz, such as 440.850, or \"bench\"")
    m = job.get("minutes")
    if not isinstance(m, (int, float)) or not 0 < m <= JOB_MAX_MIN:
        problems.append(f"minutes: 1..{JOB_MAX_MIN} (the claim, and the job's time limit)")
    w = job.get("wait_bench_min", 60)
    if not isinstance(w, (int, float)) or not 0 <= w <= 720:
        problems.append("wait_bench_min: 0..720")
    co = job_checkout(job)
    if not under(co, [os.path.realpath(os.path.join(work(), "worktrees")), os.path.realpath(default_checkout())]):
        problems.append(f"checkout {co}: a worktree under ~/blowfang-work/worktrees, or ~/blowfang")
    elif not (os.path.isdir(os.path.join(co, "tools")) and os.path.isdir(os.path.join(co, "modem"))):
        problems.append(f"checkout {co}: not a blowfang checkout (no tools/ and modem/)")
    if job.get("sources"):
        src = job_sources(job)
        if not under(src, [os.path.realpath(os.path.join(work(), "worktrees"))]):
            problems.append(f"sources {src}: a worktree under ~/blowfang-work/worktrees")
    if job.get("not_before"):
        try:
            parse_utc(job["not_before"])
        except (TypeError, ValueError):
            problems.append("not_before: UTC like 2026-11-17T10:00:00Z")
    r = job.get("repeat")
    if r is not None:
        try:
            ok = 10 <= float(r["every_min"]) <= 720 and parse_utc(r["until"]) - time.time() <= 86400
        except (KeyError, TypeError, ValueError):
            ok = False
        if not ok:
            problems.append("repeat: {\"every_min\": 10..720, \"until\": UTC within 24 h}")
    steps = job.get("steps")
    if not isinstance(steps, list) or not steps or len(steps) > 50:
        problems.append("steps: a list of 1..50 steps")
        return problems
    rs = roots(co)
    for i, s in enumerate(steps):
        check_step(job, i, s, rs, problems)
    check_borrow(job, problems)
    check_identified_first(steps, problems)
    check_armed_order(steps, problems)
    # a Mini module in the background holds the Mini's cable until the job ends
    held = None
    for i, s in enumerate(steps):
        if isinstance(s, dict) and str(s.get("do", "")).startswith("mini."):
            if held is not None:
                problems.append(f"step {i + 1} ({s['do']}): the Mini's cable is the background module's (step"
                                f" {held + 1}) until the job ends")
            elif s.get("background"):
                held = i
    return problems


def check_armed_order(steps, problems):
    """docs/armed-tests.md: in a job with an `arm` step, nothing the Pluto sends may come before the
    go (12-14: a video started before Jeff was told). Before the last `arm` step that waits for the
    go, a Pluto transmit step is refused unless it is the go itself ("go": true, a DTMF "1" for a
    hands-free check) or a `cue` (it sends only once it heard the radio's cue, which is the go)"""
    last = max((i for i, s in enumerate(steps) if isinstance(s, dict) and s.get("do") == "arm"
                and s.get("until", "go") == "go"), default=None)
    if last is None:
        return
    for i, s in enumerate(steps[:last]):
        if not isinstance(s, dict) or s.get("do") != "pluto" or not s.get("args"):
            continue
        sub = s["args"][0]
        if sub in PLUTO_TX and sub != "cue" and not s.get("go"):
            problems.append(f"step {i + 1} (pluto {sub}): sends before the go of step {last + 1} (arm); move it after,"
                            f" or mark the go itself (a DTMF go) with \"go\": true")


# ---- the commands a job's steps become ----

def py():
    return sys.executable or "python3"


def bench_bin():
    return os.path.join(HERE, "k6_bench.py")


def command(job, step, rd):
    """(argv, cwd, background) for one step; None for the steps the runner does itself"""
    co, who, do = job_checkout(job), job["who"], step["do"]
    args = list(step.get("args", []))
    tool = lambda n: os.path.join(co, "tools", n)
    key = key_path()
    if do == "k6.install":
        return [py(), tool("k6_install.py"), "--port", k6_cable(), "--key-file", key, "install",
                os.path.realpath(os.path.expanduser(step["bundle"]))] + args, co, False
    if do == "k6.flash":
        return [py(), tool("k6_install.py"), "--port", k6_cable(), "--key-file", key, "flash",
                os.path.realpath(os.path.expanduser(step["image"]))], co, False
    if do == "k6.update":
        trig = f"sh {os.path.join(HERE, 'k6-reset-trigger.sh')}"
        return [py(), tool("k6_update.py"), os.path.realpath(os.path.expanduser(step["image"])),
                "--port", k6_cable(), "--aura", aura_dir(), "--trigger", trig, "--window", "0.6"], co, False
    if do == "k6.upload":
        return [py(), tool("k6_upload.py"), os.path.realpath(os.path.expanduser(step["module"])),
                "--key-file", key] + args, co, False
    if do == "pluto":
        if args[0] in ("tnc", "fstv", "datv", "relay"):   # their counts and pictures go into the run folder
            args = [os.path.join(rd, a) if i and args[i - 1] == "--out" else a for i, a in enumerate(args)]
        jo = jeff_ok_table(job) if args[0] in PLUTO_TX else None
        ok = ["--jeff-ok", job["id"]] if jo and jo.entry(job.get("id")) else []
        return [py(), tool("pluto_bench.py"), "--as", who] + ok + args, co, bool(step.get("background")) and \
            args[0] in ("rx", "tnc")
    if do == "ic7100.rec":          # receive audio only: it may run beside the next steps
        return ["timeout", "-s", "INT", "--kill-after=10", str(int(step["seconds"])), "parec",
                f"--device={IC7100_REC_DEVICE}", f"--rate={IC7100_REC_RATE}", "--channels=1",
                "--format=s16le", "--file-format=wav", os.path.join(rd, step["file"])], co, \
            bool(step.get("background"))
    if do == "voice.take":          # receive audio; the Pluto's ident through pluto_bench.py cw
        return [py(), tool("bench_voicetake.py"), os.path.join(rd, step["file"]), "--seconds",
                str(int(step["seconds"])), "--idle-s", f"{step.get('idle_s', 60):g}", "--cw-hz",
                str(step["cw_hz"]), "--cw-gain", f"{step.get('cw_gain', -10):g}", "--as", who], co, False
    if do == "pluto.ble":           # receive only: it may run beside the next steps
        return [py(), tool("pluto_ble.py"), "--as", who, "rx", os.path.realpath(os.path.expanduser(args[1]))] \
            + args[2:], co, bool(step.get("background"))
    if do == "ble.kiss":            # it ends by itself (--seconds) and has BlueZ forget the radio
        rest = []
        for k, v in ble_kiss_opts(args).items():
            rest += [k, os.path.join(rd, v) if k == "--start-file" else v]
        return [ble_python(), tool("bench_ble.py"), "link", os.path.realpath(os.path.expanduser(args[1]))] \
            + rest, co, bool(step.get("background"))
    if do == "ble.kbd":             # it ends by itself (--seconds) and has BlueZ forget the radio
        rest = []
        for k, v in opt_pairs(args[2:], BLE_KBD_OPTS).items():
            rest += [k, os.path.join(rd, v) if k == "--log" else v]
        return [ble_python(), tool("bench_kbd.py"), "standin", os.path.realpath(os.path.expanduser(args[1]))] \
            + rest, co, bool(step.get("background"))
    if do == "ble.bms":             # it ends by itself (--scan, --reads) and has BlueZ forget the battery
        return [ble_python(), tool("bench_bms.py"), "read", os.path.realpath(os.path.expanduser(args[1]))] \
            + args[2:], co, bool(step.get("background"))
    if do == "bt.hf":               # it ends by itself (--seconds) and has BlueZ forget the radio
        rest = []
        for k, v in opt_pairs(args[2:], BT_HF_OPTS).items():
            rest += [k, os.path.join(rd, v) if k == "--log" else v]
        return [ble_python(), tool("bench_hfp.py"), "headset", os.path.realpath(os.path.expanduser(args[1]))] \
            + rest, co, bool(step.get("background"))
    if do == "tnc.serve":           # it ends by itself (--seconds, --leave-after) and has BlueZ forget the radio
        rest = []
        for k, v in tnc_opts(step)[0].items():
            rest += [k, os.path.join(rd, v) if k in ("--start-file", "--out") else v]
        return [ble_python(), tool("bench_tnc.py"), "serve", "--radio", "ble"] + rest, co, bool(step.get("background"))
    if do == "tnc.plain":
        rest = [x for kv in tnc_opts(step)[0].items() for x in kv]
        return [py(), tool("bench_tnc.py"), "plain", os.path.realpath(os.path.expanduser(args[1]))] + rest, co, \
            bool(step.get("background"))
    if do == "pluto.fw":
        return [py(), tool("pluto_fw.py"), "--as", who] + args, co, False
    if do == "pluto.flash":
        return [py(), tool("pluto_fw.py"), "--as", who, "flash"] + args, co, False
    if do == "ic7100":
        ok = ["--jeff-ok", job["id"]] if args[0] == "send" and ic7100_ok_mode(job) else []
        return [py(), bench_bin(), "--as", who] + args[:1] + ok + args[1:], co, False
    if do == "logger":
        log = os.path.join(rd, step.get("file", "k6.log"))
        return [py(), bench_bin(), "serial-hold", who, "--", "timeout", "-s", "INT", "--kill-after=10",
                str(int(step["seconds"])), py(), "-m", "modem.k6_harness", "listen", "--k6", step_cable(step),
                "--log", log], co, True
    if do == "logger.stop":
        return [py(), bench_bin(), "serial-release", who], co, False
    if do == "radio.identify":       # the radio's own answer, before a flash (identify_gate)
        r = step["radio"]
        argv = [py(), tool("bench_identify.py"), r, "--port", identify_port(step), "--out", rd]
        if "seconds" in step:
            argv += ["--seconds", f"{step['seconds']:g}"]
        if step.get("recovery"):
            argv += ["--recovery", step["recovery"].strip()]
            if "wait_boot_s" in step:
                argv += ["--wait-boot-s", f"{step['wait_boot_s']:g}"]
        return argv + (["--checkout", co] if r == "rt950" else []), co, False
    if do == "kplug.read":           # the codeplug (channel list) stays on hamlet, out of the run folder
        return [py(), tool("bench_kplug.py"), "read", "--port", step_cable(step), "--out", rd,
                "--private", os.path.join(work(), "private", "kplug", job["id"])] + args, co, False
    if do in ESP32_STEPS:
        return esp32_command(job, step, rd), co, False
    if do == "rt950.info":
        return [py(), os.path.join(co, "radios", "rt950", "tools", "rt950_backup.py"), "info",
                rt950_cable(step["cable"])] + args, co, False
    if do == "rt950.compare":        # counts and offsets only into the run folder
        old = os.path.join(rt950_private(step["against"]), "cps64k.bin") if step.get("against") else rt950_stage_a()
        return [py(), os.path.join(co, "radios", "rt950", "tools", "rt950_backup.py"), "compare",
                old, os.path.join(rt950_private(step["backup"]), "cps64k.bin"),
                "--json", os.path.join(rd, "compare.json")] + args, co, False
    if do == "rt950.read":           # the bytes stay on hamlet; the run folder gets the manifest
        return [py(), os.path.join(co, "radios", "rt950", "tools", "rt950_backup.py"), "read",
                rt950_cable(step["cable"]), rt950_private(job["id"]), "--summary", rd, "-v"] + args, co, False
    if do in KDH_STEPS:              # "radio": "uv32" = the UV-32's cable, app area and dump layout
        kr = step_radio(step)
        which = ["--radio", kr] if kr != "uv21" else []   # a UV-21 job runs as before the option
        identity = os.path.join(work(), "state", "identity.json")   # the last confirmed identity per radio
    if do == "kdh.identify":         # reads only: our images' banners, else the stock CPS ident
        return [py(), tool("uv21_kdh.py"), "identify", "--port", step_cable(step), "--out", rd,
                "--radio", kr, "--state", identity] + args, co, False
    if do == "kdh.probe":
        return [py(), tool("uv21_kdh.py"), "probe", "--port", step_cable(step), "--out", rd] + args, co, False
    if do == "kdh.dump":             # the radio's firmware, unique ID and SPI flash stay on hamlet
        return [py(), tool("uv21_kdh.py"), "dump", "--port", step_cable(step), "--out", rd,
                "--private", os.path.join(work(), "private", kr, job["id"])] + which + args, co, False
    if do == "kdh.console":
        return [py(), tool("uv21_kdh.py"), "console", "--port", step_cable(step), "--out", rd] + args, co, \
            bool(step.get("background")) and kdh_console_bg(step)
    if do == "kdh.flash":
        who = []
        if kr in KDH_IDENTIFY:       # the tool refuses without this run's identity, or a recovery
            who = (["--recovery", step["recovery"].strip(), "--state", identity] if step.get("recovery")
                   else ["--identity", os.path.join(rd, f"identity-{kr}.json")])
        return [py(), tool("uv21_kdh.py"), "flash", "--port", step_cable(step), "--out", rd,
                "--image", os.path.realpath(os.path.expanduser(step["image"])),
                "--sha256", step["sha256"]] + which + who + key_opt(tool("uv21_kdh.py"), key) + args, co, False
    uv21_key = key_opt(os.path.join(co, "modem", "uv21mod.py"), key)
    if do == "uv21.mod":
        defs = [x for d in args[1:] for x in ("-D", d)]
        return [py(), "-m", "modem.uv21mod", "run", uv21_cable(), os.path.join(job_sources(job), *uv21_module(args[0]))] \
            + defs + uv21_key + ["--log", os.path.join(rd, "uv21mod.log"), "--run-timeout", str(UV21_MOD_RUN_S)], co, \
            bool(step.get("background")) and args[0] in UV21_RX_BG
    if do == "mod.air":             # builds the WAV only; a pluto send step sends it
        src = os.path.join(job_sources(job), *mod_run_module(step))
        defs = [x for d in args[1:] for x in ("-D", d)]
        return [py(), "-m", "modem.uv21mod", "air", src] + defs + uv21_key \
            + ["-o", os.path.join(rd, MOD_AIR_WAV)], co, False
    if do == "mod.run":
        r, src = step["radio"], os.path.join(job_sources(job), *mod_run_module(step))
        sec = str(step.get("seconds", MOD_RUN_S[r]))
        defs = [x for d in args[1:] for x in ("-D", d)]
        bg = bool(step.get("background")) and mod_run_bg(step)
        if r == "k6":
            lib = ["--install", str(step["install"])] if "install" in step else []
            lib += ["--replaces=" + step["replaces"]] if "replaces" in step else []
            lib += ["--quiet-on", step["quiet_on"]] if "quiet_on" in step else []
            return [py(), tool("k6_install.py"), "--port", k6_cable(), "--key-file", key, "run", src] + defs + lib \
                + ["--log", os.path.join(rd, "k6mod.log"), "--seconds", sec], co, bg
        if r == "uv21":
            return [py(), "-m", "modem.uv21mod", "run", uv21_cable(), src] + defs + uv21_key \
                + ["--log", os.path.join(rd, "uv21mod.log"), "--run-timeout", sec], co, bg
        return [py(), tool("uv380_i2sprobe.py"), "mod", uv380_port(), src, "--key-file", key,
                "--log", os.path.join(rd, "uv380.log"), "--run-timeout", sec], co, bg
    if do == "uv21.tts":
        return [py(), "-m", "modem.uv21mod", "tts", uv21_cable(), "--hz", args[0],
                "--log", os.path.join(rd, "uv21mod.log")], co, False
    if do == "uv21.sotto":
        return [py(), "-m", "modem.uv21mod", "sotto", uv21_cable(), "--hz", args[0], "--seconds", args[1],
                "--log", os.path.join(rd, "uv21mod.log")], co, bool(step.get("background"))
    if do == "sim.soapyfang":       # the page on hamlet only: ssh -L 5058:127.0.0.1:5058 hamlet
        opts = dict(zip(args[0::2], args[1::2]))
        mod = SOAPYFANG_RADIOS[opts.pop("--radio", "uv21")]
        if "--drive" in opts:
            opts["--out"] = rd                  # (its screens come back with the run)
        return [py(), "-m", mod, "--source", "pluto", "--host", "127.0.0.1",
                "--port", str(SOAPYFANG_PORT)] + [x for kv in opts.items() for x in kv], co, False
    if do == "uv380.rx":
        return [py(), tool("uv380_i2sprobe.py"), "mod", uv380_port(),
                os.path.join(job_sources(job), *uv380_rx_module(args[0])), "--key-file", key,
                "--log", os.path.join(rd, "uv380.log"), "--run-timeout", str(UV380_RX_RUN_S)], co, \
            bool(step.get("background"))
    if do == "uv380.flash":
        return [py(), tool("uv380_dfu.py"), "flash", uv380_port(),
                os.path.realpath(os.path.expanduser(step["image"])), "--sha256", step["sha256"],
                "--radio-tool", os.path.realpath(os.path.expanduser(step["radio_tool"])),
                "--key-file", key, "--log", os.path.join(rd, "uv380.log")], co, False
    return None


IC7100_STEPS = ("ic7100", "ic7100.tune", "ic7100.power0", "ic7100.af")
IC7100_AF_MAX = 0.3     # the speaker's level a job may set (L AF): the IC-7100 as a sound source at the bench
# the IC-7100's transmit time-out timer (Set mode, Function > Time-Out Timer): CI-V 1A 05 0013, data
# 00=OFF 01=3 02=5 03=10 04=20 05=30 min (Icom, IC-7100 Advanced Instructions, p. 20-5). Jeff 11-30
# asked for a sensible one; ic7100.tot reads it, sets it and reads it back through rigctld's raw
# command (rigctl w). It never keys and touches no other setting.
IC7100_TOT_MINUTES = (0, 3, 5, 10, 20, 30, "read")
IC7100_TOT_ITEM = (0x1A, 0x05, 0x00, 0x13)
IC7100_CIV, CIV_CONTROLLER = 0x88, 0xE0


def uses_ic7100(step):
    """k6_upload sets the IC-7100's mode and records its audio even when the Pluto sends, except
    with --listen log (it reads the K6 logger's file instead: the IC-7100 may be off the bench)"""
    if step["do"] == "k6.upload" and (opts(step.get("args") or [], "--listen") or ["ic7100"])[-1] == "log":
        return False
    return step["do"] in IC7100_STEPS or step["do"] in ("k6.update", "k6.upload")


# which radio's K-plug cable each step uses; "radio" in the step may pick the other one for the
# read-only steps (a logger on the UV-21's console, a stock clone read on the K6's cable)
CABLE_STEPS = {
    "k6.install": "k6",
    "k6.flash": "k6",
    "k6.update": "k6",
    "logger": "k6",
    "kplug.read": "uv21",
    "kdh.probe": "uv21",
    "kdh.dump": "uv21",
    "kdh.flash": "uv21",
    "kdh.console": "uv21",
    "kdh.identify": "uv21",
    "uv21.mod": "uv21",
    "uv21.sotto": "uv21",
    "uv21.tts": "uv21",
    "mini.identify": "uv5rmini",
    "mini.diag": "uv5rmini",
    "mini.flash": "uv5rmini",
    "mini.system": "uv5rmini",
    "mini.next": "uv5rmini",
}
CABLE_PICK = ("logger", "kplug.read")


def step_radio(step):
    if step["do"] in ("mod.run", "mod.air", "radio.identify"):
        return step["radio"]
    if step["do"] in CABLE_PICK or step["do"] in KDH_STEPS:
        return step.get("radio", CABLE_STEPS[step["do"]])
    return CABLE_STEPS[step["do"]]


def step_cable(step):
    return radio_cable(step_radio(step))


def uses_cable(step):
    if step["do"] == "mod.run":                  # the K-plug radios' cables; the UV-380 is on USB
        return step.get("radio") in ("k6", "uv21")
    if step["do"] == "radio.identify":           # a logger on the K6's cable lets go first (take_serial)
        return step["radio"] == "k6"
    return step["do"] in CABLE_STEPS and step["do"] != "logger"


# ---- running ----

class Ctx:
    """one job's run: its log, the rig, cancel checks"""

    def __init__(self, job, rd, rig=None, cancelled=lambda: False):
        self.job, self.rd = job, rd
        self.rig = rig or kb.rigctl()
        self.cancelled = cancelled
        self.af0 = None                 # the IC-7100's AF level before the job's first ic7100.af
        self.civ = None                 # tests: a fake rigctl w (arg -> output)
        self.ids = {}                   # radio: its identity record from this job (identify_gate)
        self.arm_pos = {}               # file: how far the `arm` steps have read it
        self.mini_staged = None         # (images/NAME.ufw, sha256): mini.stage's keyed trial image 1 (mini.next)
        self.mini_staged_commit = None
        os.makedirs(rd, exist_ok=True)
        self.log = open(os.path.join(rd, "runner.log"), "a", buffering=1)

    def say(self, s):
        self.log.write(f"{utcnow()} {s}\n")


def rig_power(rig):
    return float(rig("l", "RFPOWER"))


def ic7100_not_held():
    if os.path.exists(hold_path()):
        why = open(hold_path()).read().strip()
        raise Refused(f"the IC-7100 is held for Jeff ({why or 'hold-ic7100'}): no IC-7100 steps")


def ic7100_ready(ctx, step):
    """the IC-7100 rules before a step that keys it: not held by Jeff, power at most the job's
    limit (lowered to 0 when it isn't), on 70 cm inside the claim (except ic7100.tune, which sets it)"""
    ic7100_not_held()
    if step["do"] == "ic7100.power0":
        return
    lim = float(ctx.job.get("ic7100_power_max", 0.0))
    p = rig_power(ctx.rig)
    if p > lim + POWER_SLACK:
        ctx.say(f"IC-7100 RF power {p:.2f} > {lim:.2f}: setting 0")
        ctx.rig("L", "RFPOWER", "0")
        p = rig_power(ctx.rig)
        if p > lim + POWER_SLACK:
            raise Refused(f"IC-7100 RF power reads {p:.2f} after setting 0")
    if step["do"] == "ic7100.tune":
        return
    hz = kb.rig_hz(ctx.rig)
    probs = []
    check_tx_hz(ctx.job, hz, "the IC-7100's frequency", probs, rig="ic7100")
    if probs:
        raise Refused(probs[0])


def ic7100_af(ctx, level):
    """the IC-7100's speaker level (rigctl L AF), read back: (rc, why). "restore" puts back the
    level the job's first ic7100.af found"""
    if ctx.af0 is None:
        ctx.af0 = float(ctx.rig("l", "AF"))
    want = ctx.af0 if level == "restore" else float(level)
    ctx.rig("L", "AF", f"{want:.3f}")
    got = float(ctx.rig("l", "AF"))
    ctx.say(f"IC-7100 AF {got:.3f} (was {ctx.af0:.3f} before the job)")
    return (0, None) if abs(got - want) <= 0.01 else (1, f"AF reads {got:.3f}, not {want:.3f}")


def civ_arg(body):
    """rigctl w's argument for one CI-V frame to the IC-7100. The final \\0xfd is lower case: that
    is what makes hamlib's send_cmd read the answer up to the radio's FD"""
    return "".join(f"\\0x{b:02X}" for b in (0xFE, 0xFE, IC7100_CIV, CIV_CONTROLLER) + tuple(body)) + "\\0xfd"


def civ_frames(text):
    """(to, from, body) of each CI-V frame in rigctl w's output ("\\0xFE\\0xFE\\0xE0\\0x88... N",
    or "0xfe 0xfe ..."): FE preamble and FD dropped; the trailing byte count is not a 0x.. token"""
    bs = [int(h, 16) for h in re.findall(r"(?:\\0x|0x)([0-9A-Fa-f]{2})", text)]
    frames, cur = [], []
    for b in bs:
        if b == 0xFD:
            n = 0
            while n < len(cur) and cur[n] == 0xFE:
                n += 1
            if n and len(cur) >= n + 2:
                frames.append((cur[n], cur[n + 1], cur[n + 2:]))
            cur = []
        else:
            cur.append(b)
    return frames


RIGCTLD = ("127.0.0.1", 4532)


def rigctld_w(arg, addr=RIGCTLD, timeout=10.0):
    """rigctld's raw command (w) on its own socket, not through the rigctl client: the client
    reads its socket up to a raw FD byte when the command ends in \\0xfd, but rigctld answers in
    text (\\0xFE... N), so the client hung until killed (2026-11-30, job ic7100-tot-5-1130).
    rigctld itself reads the radio's answer up to its FD and sends one line"""
    with socket.create_connection(addr, timeout=timeout) as s:
        s.sendall(f"w {arg}\n".encode())
        buf = b""
        end = time.monotonic() + timeout
        while b"\n" not in buf and time.monotonic() < end:
            try:
                b = s.recv(4096)
            except socket.timeout:
                break
            if not b:
                break
            buf += b
    return buf.decode("ascii", "replace")


def ic7100_civ(ctx, body):
    """one raw CI-V command through rigctld; every frame of the answer addressed to us (the IC-7100
    may echo the command first: that frame is ours, to the radio, and is skipped)"""
    rig = ctx.civ or rigctld_w
    arg = civ_arg(body)
    out = rig(arg)
    ctx.say(f"IC-7100 CI-V w {arg} -> {out.strip()!r}")
    if out.strip().startswith("RPRT -"):
        raise Refused(f"rigctld answered {out.strip()} to the raw CI-V command")
    got = civ_frames(out)
    return [b for t, f, b in got if t == CIV_CONTROLLER and f == IC7100_CIV], \
        any(t == IC7100_CIV and f == CIV_CONTROLLER for t, f, b in got)


def ic7100_tot_read(ctx):
    """the time-out timer in minutes (0 = off), or (None, why)"""
    item = list(IC7100_TOT_ITEM)
    answers, echoed = ic7100_civ(ctx, item)
    for b in answers:
        if b[:len(item)] == item and len(b) == len(item) + 1:
            code = b[-1]
            if code < len(IC7100_TOT_MINUTES) - 1:
                return IC7100_TOT_MINUTES[code], None
            return None, f"time-out timer reads code {code:#04x}, not 00..05"
        if b == [0xFA]:
            return None, "the IC-7100 answered FA (not good) to the time-out timer read"
    if echoed and not answers:
        return None, "only the IC-7100's echo of the command came back (rigctl w reads one frame)"
    return None, "no answer to the time-out timer read"


def ic7100_tot(ctx, minutes):
    """read the IC-7100's time-out timer, set it (unless "read"), read it back: (rc, why)"""
    was, why = ic7100_tot_read(ctx)
    ctx.say(f"IC-7100 time-out timer before: {fmt_tot(was) if why is None else why}")
    if minutes == "read":
        return (0, None) if why is None else (1, why)
    if why is not None and "code" in why:
        return 1, why                      # a reading we don't understand: write nothing
    code = IC7100_TOT_MINUTES.index(minutes)
    if was != minutes:
        answers, _ = ic7100_civ(ctx, list(IC7100_TOT_ITEM) + [code])
        if [0xFA] in answers:
            return 1, "the IC-7100 answered FA (not good) to the time-out timer write"
    got, why = ic7100_tot_read(ctx)
    ctx.say(f"IC-7100 time-out timer after: {fmt_tot(got) if why is None else why}")
    if why is not None:
        return 1, f"set sent, read back failed: {why}"
    return (0, None) if got == minutes else (1, f"time-out timer reads {fmt_tot(got)}, not {fmt_tot(minutes)}")


def fmt_tot(m):
    return "OFF" if m == 0 else f"{m} min"


def recheck(ctx, step):
    """right before a step: the files are still the ones checked (nothing restaged since)"""
    probs = []
    check_step(ctx.job, 0, step, roots(job_checkout(ctx.job)), probs)
    if probs:
        raise Refused("; ".join(probs))


def free_cable(ctx, step):
    o = kb.serial_owner()
    if o is None:
        return
    with contextlib.suppress(Refused):        # a logger on the other radio's cable may keep reading
        dev = step_cable(step)
        if o.get("cmd") and "--k6" in o["cmd"].split() and dev not in o["cmd"].split():
            ctx.say(f"{o['who']}'s logger reads the other cable; {dev} is free")
            return
    if not (step.get("take_serial") or ctx.job.get("take_serial")):
        raise Refused(f"{o['who']} reads the K6 cable (pid {o['pid']}); set take_serial to ask it to let go")
    ctx.say(f"asking {o['who']}'s logger to let go of the cable")
    if not kb.serial_release(ctx.job["who"] + "-runner", 30.0):
        raise Refused(f"{o['who']}'s logger did not let go of the cable in 30 s")


def run_proc(ctx, argv, cwd, timeout, env):
    ctx.say("$ " + " ".join(argv))
    p = subprocess.Popen(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=ctx.log,
                         stderr=subprocess.STDOUT, start_new_session=True)
    end = time.monotonic() + timeout
    why = None
    while p.poll() is None:
        if ctx.cancelled():
            why = "cancelled"
        elif time.monotonic() > end:
            why = f"timeout {timeout:.0f} s"
        if why:
            ctx.say(f"stopping ({why}): SIGTERM to the step's process group")
            stop_group(p)
            break
        time.sleep(0.5)
    return p.returncode, why


def voice_take_step(ctx, step, env, timeout):
    """voice.take: wait for the radio to say its module runs, then ARMED (arm.json, which the inbox
    pushes at once); the recorder runs while the module's end line stays away"""
    f = os.path.join(ctx.rd, step.get("module_log", "k6mod.log"))
    ready, gone = re.compile(step["module_ready"]), re.compile(step.get("module_exit", VOICE_TAKE_EXIT))
    a = {"name": "VOICE TAKE", "phase": "arming", "file": os.path.basename(f), "start_utc": utcnow(),
         "how": "talk: the level starts the recording; the Pluto sends AG7EW in the first pause"}
    arm_save(ctx, a)
    end = time.monotonic() + float(step.get("ready_s", 90))
    at = None
    while at is None:
        txt = open(f, errors="replace").read() if os.path.exists(f) else ""
        m = ready.search(txt)
        if m:
            at = m.end()
        elif ctx.cancelled():
            return 1, "cancelled"
        elif time.monotonic() > end:
            a.update(phase="failed", failed_utc=utcnow())
            arm_save(ctx, a, f"NOT ARMED: no /{step['module_ready']}/ in {os.path.basename(f)} in"
                             f" {step.get('ready_s', 90)} s: the module never said it runs")
            return 1, "the module never said it runs: not armed"
        else:
            time.sleep(0.5)
    if gone.search(txt, at):
        a.update(phase="failed", failed_utc=utcnow())
        arm_save(ctx, a, "NOT ARMED: the module had already ended")
        return 1, "the module had already ended: not armed"
    a.update(phase="armed", armed_utc=utcnow())
    argv, cwd, _ = command(ctx.job, step, ctx.rd)
    arm_save(ctx, a, f"ARMED {a['armed_utc']}: the module runs; voice.take listens")
    ctx.say("$ " + " ".join(argv))
    p = subprocess.Popen(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL, stdout=ctx.log,
                         stderr=subprocess.STDOUT, start_new_session=True)
    end = time.monotonic() + timeout
    why = None
    while p.poll() is None:
        txt = open(f, errors="replace").read() if os.path.exists(f) else ""
        if ctx.cancelled():
            why = "cancelled"
        elif time.monotonic() > end:
            why = f"timeout {timeout:.0f} s"
        elif gone.search(txt, at):
            why = "the module ended during the take"
            a.update(phase="failed", failed_utc=utcnow())
            arm_save(ctx, a, f"MODULE ENDED {a['failed_utc']}: the take stops")
        if why:
            try:
                os.killpg(p.pid, signal.SIGINT)      # the recorder closes its WAV and writes its JSON
                p.wait(15)
            except (ProcessLookupError, subprocess.TimeoutExpired):
                stop_group(p)
            return 1, why
        time.sleep(0.5)
    a.update(phase="done", done_utc=utcnow())
    arm_save(ctx, a)
    return p.returncode, None


def stop_group(p, grace=20.0):
    try:
        os.killpg(p.pid, signal.SIGTERM)
    except ProcessLookupError:
        return
    try:
        p.wait(grace)
    except subprocess.TimeoutExpired:
        os.killpg(p.pid, signal.SIGKILL)
        p.wait()


def wait_step(ctx, step):
    end = time.monotonic() + float(step.get("seconds", 0) or 0)
    pat = re.compile(step["pattern"]) if "pattern" in step else None
    if pat:
        end = time.monotonic() + float(step.get("seconds") or 600)
    f = os.path.join(ctx.rd, step.get("file", "k6.log"))
    while time.monotonic() < end:
        if ctx.cancelled():
            return 1, "cancelled"
        if pat and os.path.exists(f) and pat.search(open(f, errors="replace").read()):
            ctx.say(f"seen /{step['pattern']}/ in {f}")
            return 0, None
        time.sleep(0.5)
    return (1, f"no /{step['pattern']}/ in {f}") if pat else (0, None)


def arm_path(ctx):
    return os.path.join(ctx.rd, "arm.json")


def arm_save(ctx, a, say=None):
    put_json(arm_path(ctx), a)
    if say:
        ctx.say(say)


def arm_step(ctx, step):
    """docs/armed-tests.md: the module's ARM lines (c/common/arm.h) in the run folder's `file`.
    The ready line within ready_s, then (until "go") its go within `seconds`; "ARM no" fails the
    step, so the job's sends never run without a go. arm.json keeps the times the runner saw the
    times (the radio's own clock on the line where it has one, else when the runner read it), which a
    thread quotes (never a guess), and the inbox pushes it as soon as it changes."""
    f = os.path.join(ctx.rd, step.get("file", "k6.log"))
    until = step.get("until", "go")
    t0 = time.monotonic()
    ready_by = t0 + float(step.get("ready_s", ARM_READY_S))
    go_s = float(step.get("seconds", ARM_MAX_S))
    a = get_json(arm_path(ctx)) or {}
    if a.get("phase") != "armed" or a.get("file") != os.path.basename(f):
        a = {"phase": "arming", "file": os.path.basename(f), "since": utcnow()}
        arm_save(ctx, a)
    go_by = t0 + go_s if a["phase"] == "armed" else None
    pos = ctx.arm_pos.get(f, 0)
    started = utcnow()                   # an "ARM no" stamped before this, while still arming, is the
                                         # module the job's stop step ended (v3a, 12-14), not this one
    while True:
        if ctx.cancelled():
            return 1, "cancelled"
        text = ""
        if os.path.exists(f):
            with open(f, "rb") as fh:
                fh.seek(pos)
                data = fh.read()
            cut = data.rfind(b"\n") + 1          # whole lines only
            text, pos = data[:cut].decode(errors="replace"), pos + cut
            ctx.arm_pos[f] = pos
        for m in ARM_LINE.finditer(text):
            kind, rest = m.group(1), m.group(2).strip()
            kv = dict(x.split("=", 1) for x in rest.split() if "=" in x)
            if kind == "ready":
                a = {"phase": "armed", "file": os.path.basename(f),
                     "armed_utc": arm_line_utc(text, m.start()) or utcnow(), "line": m.group(0)[:160],
                     "name": kv.get("name", "?").replace("_", " "), "go_key": kv.get("go"),
                     "dtmf": kv.get("dtmf"), "cue": kv.get("cue"), "wait_s": kv.get("wait_s")}
                arm_save(ctx, a, f"ARMED {a['armed_utc']}: {a['name']} waits for its go (key {a['go_key']}"
                                 + (f", DTMF {a['dtmf']}" if a.get("dtmf") not in (None, "-1") else "")
                                 + (", the cue over the air" if a.get("cue") == "1" else "") + ")")
                go_by = time.monotonic() + go_s
                if until == "ready":
                    return 0, None
            elif kind == "go" and a.get("phase") == "armed":
                seen = utcnow()
                go = arm_line_utc(text, m.start())
                if not go:                       # no clock on the line: read late, the ready time plus its count
                    est = arm_after(a.get("armed_utc"), kv.get("s"))
                    go = est if est and est < arm_after(seen, -2) else seen
                a.update(phase="go", go_utc=go, seen_utc=seen, via=kv.get("via"), waited_s=kv.get("s"))
                arm_save(ctx, a, f"GO {a['go_utc']} by {a['via']} after {a['waited_s']} s armed")
                return 0, None
            elif kind == "no" and a.get("phase") in ("arming", "armed"):
                at = arm_line_utc(text, m.start())
                if a["phase"] == "arming" and at and at < started:
                    ctx.say(f"skipped an earlier module's line: {m.group(0)[:80]}")
                    continue
                a.update(phase="no", no_utc=arm_line_utc(text, m.start()) or utcnow(), via=kv.get("via"))
                arm_save(ctx, a, f"NO GO {a['no_utc']} ({a['via']}): nothing of the test was sent")
                return 1, f"no go ({a['via']}): the module sent nothing"
            elif kind == "cue":
                a["cue_rc"] = kv.get("rc")
                arm_save(ctx, a)
        now_m = time.monotonic()
        if a.get("phase") != "armed" and now_m > ready_by:
            a.update(phase="failed", failed_utc=utcnow())
            arm_save(ctx, a)
            return 1, f"no ARM ready line in {os.path.basename(f)} within {step.get('ready_s', ARM_READY_S)} s"
        if go_by is not None and now_m > go_by:
            a.update(phase="expired", expired_utc=utcnow())
            arm_save(ctx, a, f"no go in {go_s:.0f} s: the job sends nothing")
            return 1, f"no go within {go_s:.0f} s"
        time.sleep(0.25)


LINE_CLOCK = re.compile(r"\b(\d\d):(\d\d):(\d\d)(?:\.\d+)?Z?\b")


def arm_line_utc(text, at, now=None):
    """the time the radio's tool wrote the ARM line at `at` in `text`: its own clock at the start of
    that line (k6mod.log's "17:31:58Z K6 MOD say ...", mini-system.out's "module 17:32:41.982: ..."),
    on today's date (yesterday's when that would be in the future); None when the line has none.
    A job's sends can run between the radio's line and the runner reading it (the hands-free go is
    sent by the Pluto step before the arm step that reads it), so the line's own time is the go."""
    now = now or datetime.datetime.now(datetime.timezone.utc).replace(tzinfo=None)
    head = text[text.rfind("\n", 0, at) + 1:at]
    m = None
    for m in LINE_CLOCK.finditer(head):
        pass
    if not m:
        return None
    t = now.replace(hour=int(m.group(1)), minute=int(m.group(2)), second=int(m.group(3)), microsecond=0)
    if t > now + datetime.timedelta(seconds=5):
        t -= datetime.timedelta(days=1)
    return t.strftime("%Y-%m-%dT%H:%M:%SZ")


def arm_after(utc, s):
    """utc plus s seconds (the module's own count from its ready line), or None"""
    try:
        t = datetime.datetime.strptime(utc, "%Y-%m-%dT%H:%M:%SZ") + datetime.timedelta(seconds=int(s))
    except (TypeError, ValueError):
        return None
    return t.strftime("%Y-%m-%dT%H:%M:%SZ")


def arm_next(ctx, i, step):
    """the first step to start after the go: when it started, and how long after the go"""
    a = get_json(arm_path(ctx))
    if a and a.get("phase") == "go" and "next" not in a and step["do"] != "arm":
        a["next"] = {"step": i + 1, "do": step["do"] + (f" {step['args'][0]}" if step.get("args") else ""),
                     "utc": utcnow()}
        g = datetime.datetime.strptime(a["go_utc"], "%Y-%m-%dT%H:%M:%SZ")
        n = datetime.datetime.strptime(a["next"]["utc"], "%Y-%m-%dT%H:%M:%SZ")
        a["go_to_next_s"] = int((n - g).total_seconds())
        arm_save(ctx, a)


def arm_cue_heard(ctx, step, rc, log_at):
    """an armed module with its cable out: a `pluto cue` step that heard the cue is the go. Its time
    is the Pluto's line ("HH:MM:SSZ cue: heard a burst of ..."), the sender's start the step's
    --delay-s after it"""
    if rc or step["do"] != "pluto" or (step.get("args") or [None])[0] != "cue":
        return
    a = get_json(arm_path(ctx))
    if not a or a.get("phase") != "armed":
        return
    try:
        with open(os.path.join(ctx.rd, "runner.log"), "rb") as fh:
            fh.seek(log_at)
            m = CUE_HEARD.search(fh.read().decode(errors="replace"))
    except OSError:
        m = None
    if not m:
        return
    day = a.get("armed_utc", utcnow())[:10]
    heard = f"{day}T{m.group(1)}Z"
    if heard < a.get("armed_utc", ""):        # past midnight UTC
        d = datetime.datetime.strptime(day, "%Y-%m-%d") + datetime.timedelta(days=1)
        heard = f"{d:%Y-%m-%d}T{m.group(1)}Z"
    a.update(phase="go", go_utc=heard, via="cue", cue_s=float(m.group(2)))
    args = step.get("args") or []
    delay = float(args[args.index("--delay-s") + 1]) if "--delay-s" in args else 1.0
    a["next"] = {"step": None, "do": "pluto cue send", "utc": heard, "after_s": delay}
    a["go_to_next_s"] = int(round(delay))
    arm_save(ctx, a, f"GO {heard} by the cue the Pluto heard; its send began {delay:g} s after")


def module_tools(env):
    """a module compiler on the steps' PATH: uv380.send / uv380.m17 build their module from source at
    send time, and the service's PATH has no clang (hamlet has none on the host). $K6_ATFE, else
    the newest ATfE under BLOWFANG_WORK/toolchains, as tools/uv380_dfu.py finds it -> the dir added"""
    if shutil.which("clang", path=env.get("PATH")):
        return None
    dirs = [env["K6_ATFE"]] if env.get("K6_ATFE") else []
    dirs += sorted(glob.glob(os.path.join(work(), "toolchains", "ATfE-*", "bin")), reverse=True)
    for d in dirs:
        if os.path.exists(os.path.join(d, "clang")):
            env["PATH"] = d + os.pathsep + env.get("PATH", "")
            return d
    return None


def step_env(job):
    env = dict(os.environ)
    env["K6_BENCH_AS"] = job["who"]
    env["BLOWFANG_WORK"] = work()
    env["BLOWFANG_REPO"] = job_checkout(job)
    env.pop("K6LOG", None)
    env["PYTHONUNBUFFERED"] = "1"
    module_tools(env)
    return env


def checkout_clean(co):
    try:
        r = subprocess.run(["git", "-C", co, "status", "--porcelain", "--untracked-files=no"],
                           capture_output=True, text=True, timeout=30)
        head = subprocess.run(["git", "-C", co, "rev-parse", "HEAD"], capture_output=True, text=True,
                              timeout=30).stdout.strip()
    except (OSError, subprocess.TimeoutExpired) as e:
        return False, str(e)
    if r.returncode:
        return False, r.stderr.strip() or "not a git checkout"
    return (not r.stdout.strip()), head if not r.stdout.strip() else "changed files: " + r.stdout.strip()[:200]


def uv380_probe(ctx, cmds, env, timeout=60.0):
    """send the UV-380 bench commands over USB (uv380_i2sprobe.py cmd); its lines, also in the log.
    tune, power and the like answer with a line of their own and no "ok", so the tool's exit code
    says nothing: the caller reads the lines back"""
    co = job_checkout(ctx.job)
    argv = [py(), os.path.join(co, "tools", "uv380_i2sprobe.py"), "cmd", uv380_port()] + list(cmds) + [
        "--timeout", "2", "--log", os.path.join(ctx.rd, "uv380.log")]
    ctx.say("$ " + " ".join(argv))
    r = subprocess.run(argv, cwd=co, env=env, stdin=subprocess.DEVNULL, capture_output=True, text=True,
                       timeout=timeout)
    out = (r.stdout or "") + (r.stderr or "")
    ctx.log.write(out)
    return out


def uv380_state(out):
    """the last tune line's fields and the last listen line's on= (str values), from probe output"""
    st = {}
    for ln in out.splitlines():
        ln = ln.strip()
        if ln.startswith("tune "):
            st.update(dict(kv.split("=", 1) for kv in ln.split()[1:] if "=" in kv))
        m = re.match(r"listen on=([01])", ln)
        if m:
            st["listen"] = m.group(1)
    return st


def uv380_cmd_step(ctx, step, env):
    """the job's commands, then tune and listen read back: each setting must read what was set"""
    cmds = list(step["args"])
    out = uv380_probe(ctx, cmds + ["tune", "listen"], env)
    st = uv380_state(out)
    if "pwr" not in st:
        return 1, "no tune line came back (is the UV-380 on USB, on the probe image?)"
    for c in cmds:
        k, _, v = c.partition(" ")
        f = "listen" if k == "listen" and v else UV380_READBACK.get(k)
        if f and st.get(f) != v:
            return 1, f"'{c}' reads back {f}={st.get(f)}"
    ctx.say("UV-380 " + " ".join(f"{k}={v}" for k, v in st.items()))
    return 0, None


def uv380_send_step(ctx, step, env, timeout, module=UV380_SEND_MODULE, run_timeout=30):
    """one send of the radio's stored message, as PTT sends it (ident first): only at power 0 on one
    of its two channels inside the claim, checked on the radio's own read-back right before.
    uv380.m17, uv380.ysf and uv380.voice are the same with one of the checkout's M17, YSF or DMR
    voice-burst modules
    (tx_tone: the ident first); the same read-back even for the voice plans that never key"""
    uv380_ready(ctx, env)
    co = job_checkout(ctx.job)
    argv = [py(), os.path.join(co, "tools", "uv380_i2sprobe.py"), "mod", uv380_port(),
            os.path.join(job_sources(ctx.job), *module), "--key-file", key_path(),
            "--log", os.path.join(ctx.rd, "uv380.log"), "--run-timeout", str(run_timeout)]
    return run_proc(ctx, argv, co, timeout, env)


def uv380_ready(ctx, env):
    """the radio's own read-back right before a send: power 0, on one of its two channels inside
    the claim (Refused otherwise); its tune fields"""
    st = uv380_state(uv380_probe(ctx, ["tune", "listen"], env))
    if "freq" not in st:
        raise Refused("the UV-380 reads no freq= (an image before the 441.850 move, or not on USB)")
    if st.get("pwr") != "0":
        raise Refused(f"the UV-380 reads pwr={st.get('pwr')}: sends only at power 0 (uv380.cmd \"power 0\")")
    hz = int(st["freq"]) * 1000
    probs = [] if hz in UV380_SEND_HZ else [f"the UV-380 is on {hz} Hz, not one of its two channels"]
    check_tx_hz(ctx.job, hz, "the UV-380's frequency", probs)
    if probs:
        raise Refused(probs[0])
    if st.get("listen") == "1":
        ctx.say("note: the UV-380's listener is on; it refuses a send while it hears a carrier")
    return st


def uv380_air_step(ctx, step, env, timeout):
    """the image's own M17 / YSF / DMR send (milestone 4: "air AIR [test] [dry]"), under the same
    read-back as every send. The image moves the keyed tone 6680 Hz down itself, so a trim already
    set for a raw-mode module (trim -580) would put it off the channel: refused"""
    st = uv380_ready(ctx, env)
    try:
        trim = int(st.get("trim", "0"))
    except ValueError:
        trim = 0
    if trim < 0:
        raise Refused(f"the UV-380 reads trim={trim}: the image offsets its M17/YSF/DMR sends itself,"
                      " so set the FM trim first (uv380.cmd \"trim 6100\")")
    out = uv380_probe(ctx, ["air " + " ".join(step["args"])], env, timeout=timeout)
    m = re.findall(r"ok air ret=(-?\d+)", out)
    if not m:
        return 1, "no 'ok air' line came back (an image before milestone 4, or the radio was busy)"
    ret = int(m[-1])
    return (0, None) if ret == UV380_AIR_DONE else (1, f"air ret={ret} (0x50: the whole message)")


# the batteries (tools/bench_battery.py): which radio each step touches, and which steps flash one
STEP_BATTERY = (("k6.", "k6"), ("logger", None), ("mod.run", None), ("kplug.read", None), ("kdh.", "uv21"),
                ("uv21.", "uv21"), ("rt950.", "rt950"), ("uv380.", "uv380"), ("mini.", "uv5rmini"))
FLASH_STEPS = (
    "k6.install",
    "k6.flash",
    "k6.update",
    "kdh.flash",
    "uv380.flash",
    "rt950.flash",
    "mini.next",
    "mini.flash",
    "esp32.flash",
)

# ---- identify before flash (Jeff, 2026-12-07: "we must confirm the presence of a given radio via
# communication/handshake identification prior to flashing") ----
# A step that writes a radio's flash (FLASH_STEPS) and the Mini's restart into its update core run
# only after a step of the same job heard that radio's own answer
# on the port the step uses: radio.identify (tools/bench_identify.py) for the K6, UV-21, UV-380 and
# RT-950; kdh.identify (uv21_kdh.py identify) for the UV-32 and the UV-21; for the Mini, mini.diag
# (N39's telemetry with its magic, build and RF chip),
# mini.system ask "id" (the system image's BFSY report with its rf=) or kplug.read on the Mini's
# cable (stock firmware's CPS ident); a Mini in our update core, which answers only pings, by a
# passed mini.flash earlier in the job (the radio's loader ended it with RESULT 0x00) or by
# mini.identify with "recovery": "why" (the core's pong, recorded as a recovery). check_job refuses a job without one; identify_gate refuses
# the step at run time when the identification failed, is older than RADIO_ID_MAX_AGE_S, or was
# heard on another port. A flash uses the identification up: a second flash identifies again. A
# kdh.flash with "recovery" to a radio whose tool checks the identity itself (KDH_IDENTIFY: it
# wants this run's identity file, or for a recovery the hub port the radio was last confirmed on)
# is left to that check.
IDENTIFY_RADIOS = (
    "k6",
    "uv21",
    "uv380",
    "rt950",
)
IDENTIFY_RECOVERY = (                               # the bootloader's own handshake can stand in
    "uv21",
    "uv380",
)
RADIO_ID_MAX_AGE_S = 1800
MINI_REPORT_RE = re.compile(r"BFSY \d+ rf=48[12]9\b[^\r\n]*")


def gated_radio(step):
    """the radio a step writes (needs that radio identified in the job first), or None"""
    do = step.get("do") if isinstance(step, dict) else None
    if do in ("k6.install", "k6.flash", "k6.update"):
        return "k6"
    if do == "kdh.flash":
        return step.get("radio", "uv21")
    if do in ("uv380.flash", "rt950.flash"):
        return do.split(".")[0]
    if do in ("mini.flash", "mini.next") or (do == "mini.system" and step.get("ask") == "update"):
        return "uv5rmini"
    if do in ("esp32.flash", "esp32.backup"):     # a backup reads the board identify named
        return "esp32"
    return None


def identifying_radio(step):
    """the radio a step identifies when it passes, or None"""
    do = step.get("do") if isinstance(step, dict) else None
    if do == "radio.identify":
        return step.get("radio")
    if do == "esp32.identify":
        return "esp32"
    if do == "kdh.identify":
        return step.get("radio", "uv21")
    if do == "mini.diag" or (do == "mini.system" and step.get("ask") == "id") \
            or (do == "kplug.read" and step.get("radio") == "uv5rmini") \
            or (do == "mini.identify" and step.get("recovery")) or do in ("mini.flash", "mini.next"):
        return "uv5rmini"
    return None


def check_identify(step, what, problems):
    r = step.get("radio")
    if r not in IDENTIFY_RADIOS:
        problems.append(f"{what}: radio: one of {', '.join(IDENTIFY_RADIOS)} (the UV-32 identifies by"
                        " kdh.identify; the Mini by mini.diag, mini.system ask \"id\" or kplug.read)")
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    sec = step.get("seconds")
    if sec is not None and (not isinstance(sec, (int, float)) or isinstance(sec, bool) or not 2 <= sec <= 120):
        problems.append(f"{what}: seconds 2..120 (how long to listen for its answer)")
    rec = step.get("recovery")
    if rec is not None:
        if r not in IDENTIFY_RECOVERY:
            problems.append(f"{what}: recovery only for {', '.join(IDENTIFY_RECOVERY)} (their bootloaders answer"
                            " a handshake)")
        elif not (isinstance(rec, str) and 0 < len(rec.strip()) <= 200):
            problems.append(f"{what}: recovery: why the radio's image can't answer (1-200 characters)")
    if "wait_boot_s" in step:
        w = step["wait_boot_s"]
        if rec is None or r not in ("uv21", "uv32"):
            problems.append(f"{what}: wait_boot_s only with recovery on the uv21 or uv32")
        elif not isinstance(w, (int, float)) or isinstance(w, bool) or not 5 <= w <= 120:
            problems.append(f"{what}: wait_boot_s 5..120")
    if "cable" in step and (r != "rt950" or not USB_IDS_RE.fullmatch(str(step["cable"]))):
        problems.append(f"{what}: cable: the RT-950 programming cable's USB ids (rt950 only)")


def tool_checks_identity(step):
    """a kdh.flash recovery whose tool checks the radio's identity itself (KDH_IDENTIFY)"""
    return step.get("do") == "kdh.flash" and bool(step.get("recovery")) \
        and step.get("radio", "uv21") in KDH_IDENTIFY


def check_identified_first(steps, problems):
    """every step that writes a radio comes after a step that identifies it, with no flash of
    that radio between them"""
    known = set()
    for i, s in enumerate(steps):
        r = gated_radio(s)
        if r and r not in known and not tool_checks_identity(s):
            how = {"uv5rmini": "mini.diag, mini.system ask \"id\", kplug.read with radio uv5rmini, a passed"
                               " mini.flash, or in the update core mini.identify with \"recovery\"",
                   "uv32": "{\"do\": \"kdh.identify\", \"radio\": \"uv32\"}",
                   "uv21": "{\"do\": \"radio.identify\", \"radio\": \"uv21\"} or kdh.identify",
                   "esp32": "{\"do\": \"esp32.identify\", \"usb\": IDS}"}.get(
                       r, f"{{\"do\": \"radio.identify\", \"radio\": \"{r}\"}}")
            problems.append(f"step {i + 1} ({s['do']}): writes the {r}, so an earlier step of the job must"
                            f" identify it ({how}); a flash uses each identification up")
        if r and s["do"] in FLASH_STEPS:
            known.discard(r)
        ir = identifying_radio(s)
        if ir:
            known.add(ir)


def identify_port(step):
    """the port a radio is identified on: the one its flash step will use"""
    r = step["radio"] if step.get("do") == "radio.identify" else gated_radio(step)
    if r is None:
        raise ValueError(f"{step.get('do')}: no radio to identify")
    if r == "uv380":
        return uv380_port()
    if r == "rt950":
        return rt950_cable(step.get("cable", RT950_IDS))
    if r == "esp32":
        return esp32_port(step["usb"])
    return radio_cable(r)


def identified(ctx, radio, how, evidence, port):
    ctx.ids[radio] = {"how": how, "evidence": evidence, "port": os.path.realpath(port), "at": time.time()}
    ctx.say(f"identified the {radio}: {how}: {evidence}")
    with contextlib.suppress(OSError):          # every identification of the job, for its report
        p = os.path.join(ctx.rd, "identity.json")
        put_json(p, (get_json(p) or []) + [dict(ctx.ids[radio], radio=radio, at=utcnow())])


def identify_after(ctx, step, rc):
    """after a step: its identification, if it passed and gives one; a flash uses it up"""
    r = gated_radio(step)
    if r and step["do"] in FLASH_STEPS and ctx.ids.pop(r, None):
        ctx.say(f"the {r}'s identification is used up by this flash")
    if rc:
        return
    if step["do"] in ("mini.flash", "mini.next"):   # passed only on the loader's RESULT 0x00
        identified(ctx, "uv5rmini", "this job's flash, ended by the radio's loader", "RESULT 0x00 in loader",
                   radio_cable("uv5rmini"))
    if step["do"] == "esp32.identify":
        rec = get_json(os.path.join(ctx.rd, "identify-esp32.json")) or {}
        if rec.get("ok") and rec.get("port"):
            identified(ctx, "esp32", rec.get("how", ""), rec.get("evidence", ""), rec["port"])
        else:
            ctx.say("esp32.identify exited 0 but identify-esp32.json says no: not identified")
    if step["do"] == "radio.identify":
        rec = get_json(os.path.join(ctx.rd, f"identify-{step['radio']}.json")) or {}
        if rec.get("ok") and rec.get("radio") == step["radio"] and rec.get("port"):
            identified(ctx, step["radio"], rec.get("how", ""), rec.get("evidence", ""), rec["port"])
        else:
            ctx.say(f"radio.identify exited 0 but identify-{step['radio']}.json says no: not identified")
    elif step["do"] == "kdh.identify":         # uv21_kdh.py identify's record (identity-RADIO.json)
        r = step.get("radio", "uv21")
        rec = get_json(os.path.join(ctx.rd, f"identity-{r}.json")) or {}
        if rec.get("ok") is True and rec.get("radio") == r and rec.get("port"):
            identified(ctx, r, f"kdh.identify ({rec.get('how')})", str(rec.get("said")), rec["port"])
    elif step["do"] == "kplug.read" and step.get("radio") == "uv5rmini":
        info = get_json(os.path.join(ctx.rd, "ident.json")) or {}
        if info.get("ident"):
            ev = f"ident {info['ident']}" + (f", F {info['F']['ascii']}" if isinstance(info.get("F"), dict) else "")
            identified(ctx, "uv5rmini", "the CPS ident handshake", ev, radio_cable("uv5rmini"))


def identify_gate(ctx, step):
    """refuses a step that writes a radio not identified in this job, on this port, lately"""
    r = gated_radio(step)
    if not r:
        return
    if tool_checks_identity(step):
        ctx.say(f"a {r} recovery ({step['recovery'].strip()}): uv21_kdh.py checks where the {r} was last confirmed")
        return
    rec = ctx.ids.get(r)
    if not rec:
        raise Refused(f"the {r} was not identified in this job (or a flash used its identification up):"
                      " no write to a radio that has not answered")
    age = time.time() - rec["at"]
    if age > RADIO_ID_MAX_AGE_S:
        raise Refused(f"the {r} was identified {age / 60:.0f} min ago (more than {RADIO_ID_MAX_AGE_S // 60}):"
                      " identify it again")
    port = os.path.realpath(identify_port(step))
    if port != rec["port"]:
        raise Refused(f"the {r} answered on {rec['port']}, but this step uses {port}")
    ctx.say(f"the {r} answered {age:.0f} s ago on {port} ({rec['how']}): {rec['evidence']}")


def step_battery_radio(step):
    if step["do"] in KDH_STEPS:           # the UV-21; a radio the monitor can't read (the UV-32) has none
        r = step.get("radio", "uv21")
        return r if r in getattr(bb, "RADIOS", ("uv21",)) else None
    for pre, radio in STEP_BATTERY:
        if step["do"].startswith(pre):
            return radio or step.get("radio", "k6")
    return None


def job_radios(job):
    return sorted({r for r in (step_battery_radio(s) for s in job.get("steps", [])) if r})


BATTERY_NO_PORT = {}                     # radio: why battery_port found none (bench_battery's why)


def usb_present(vid, pid):
    """a USB device with these ids is on the machine (sysfs)"""
    for d in glob.glob("/sys/bus/usb/devices/*"):
        try:
            if (open(os.path.join(d, "idVendor")).read().strip(),
                    open(os.path.join(d, "idProduct")).read().strip()) == (vid, pid):
                return True
        except OSError:
            continue
    return False


def battery_port(radio):
    """the radio's cable for a battery reading, or None (not known, refused, or none at all: why
    in BATTERY_NO_PORT)"""
    BATTERY_NO_PORT.pop(radio, None)
    try:
        if radio in CABLE_ENV:
            return radio_cable(radio)
        if radio == "rt950":              # the Radtel cable by its USB ids, as the rt950 steps find it
            return rt950_cable(RT950_IDS)
        if radio == "uv380":
            return uv380_port()
    except Refused as e:
        why = str(e)
        if radio == "uv380" and usb_present("0483", "df11"):
            why = "in its DFU bootloader (0483:df11 on USB), not the probe image"
        BATTERY_NO_PORT[radio] = why
    return None


def battery_read(radio):
    """one reading (bench_battery.read_radio) under k6_bench's serial lock, so no serial-hold
    logger starts on the cable while it reads; a port someone has open, or the lock held by a
    logger, leaves it UNKNOWN. Tests replace it"""
    import fcntl
    port = battery_port(radio)
    if port is None:
        return bb.read_radio(radio, port, why_none=BATTERY_NO_PORT.get(radio))
    if radio == "uv380":                  # its own USB serial: no K-plug cable, no serial-hold logger
        return bb.read_radio(radio, port, busy=lambda dev: bool(port_users(dev)))
    p = kb.path("serial_lock")
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, "a") as lk:
        try:
            fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return bb.read_radio(radio, f"{port} (a serial-hold reader has the cables)", busy=lambda dev: True)
        kb._put_json("serial_owner", {"who": "battery", "pid": os.getpid(), "cmd": f"battery read {radio}",
                                      "since": round(time.time(), 3)})
        try:
            return bb.read_radio(radio, port, busy=lambda dev: bool(port_users(dev)))
        finally:
            kb._unlink("serial_owner")
            fcntl.flock(lk, fcntl.LOCK_UN)


def battery_read_free(radio):
    """during a job, a radio whose cable the job never touches: read it only when no process has
    the port open, and without k6_bench's serial lock, whose owner a job step's free_cable would
    take for a logger in its way. Tests replace it"""
    port = battery_port(radio)
    return bb.read_radio(radio, port, busy=lambda dev: bool(port_users(dev)), why_none=BATTERY_NO_PORT.get(radio))


class BatteryWatch(threading.Thread):
    """the 10-minute readings while a job runs (an armed job can wait an hour for Jeff's key): a
    radio the job touches is read from the lines its own logs already hold, every other one from
    its cable when nothing has it open"""

    def __init__(self, job, rd, every=None):
        super().__init__(daemon=True, name="battery")
        self.job, self.rd = job, rd
        self.every = bb.EVERY_S if every is None else every
        self.halt = threading.Event()
        self.tail = bb.LogTail()

    def run(self):
        while not self.halt.wait(self.every):
            self.look()

    def look(self):
        held = set(job_radios(self.job))
        logs = sorted(glob.glob(os.path.join(self.rd, "*.log")) + glob.glob(os.path.join(self.rd, "*.txt")))
        out = {}
        for radio in bb.RADIOS:
            if self.halt.is_set():
                break
            try:
                if radio in held:
                    out[radio] = bb.read_logs(radio, self.tail, logs)
                else:
                    out[radio] = battery_read_free(radio)
            except Exception as e:            # never the job's problem
                out[radio] = (None, "UNKNOWN", f"{type(e).__name__}: {e}")
            note(f"battery {radio} {out[radio][1]} (during {self.job['id']}): {out[radio][2]}")
        return out

    def stop(self):
        self.halt.set()
        self.join(timeout=bb.READ_S + 10)


def battery_check(radios, why, say=None):
    """read each radio's battery and note it: {radio: (mV, state, why)}"""
    out = {}
    if bb is None:
        return out
    for radio in radios:
        try:
            out[radio] = battery_read(radio)
        except Exception as e:            # a reading must never stop the runner or a job
            out[radio] = (None, "UNKNOWN", f"{type(e).__name__}: {e}")
        mv, st, w = out[radio]
        line = f"battery {radio} {st} ({why}): {w}"
        note(line)
        if say:
            say(line)
    return out


def battery_flash_ok(ctx, step):
    """a flash step's battery rule: refused on a LOW reading of the radio it flashes; an RT-950
    flash also needs a fresh reading (bench_battery.flash_ok strict) unless the step says why it is
    a recovery ("recovery": "why", say the radio won't boot to its image)"""
    if bb is None or step["do"] not in FLASH_STEPS:
        return
    if step["do"] == "esp32.flash":       # the board runs from hamlet's USB, no battery
        ctx.say("battery: none (the ESP32 board runs from USB power)")
        return
    radio = step_battery_radio(step)
    if radio is None:                     # no reading to be had: the step carries what was seen
        ctx.say(f"battery, as the job says: {step.get('battery')}")
        return
    ok, why = bb.flash_ok(radio, strict=radio == "rt950" and not step.get("recovery"))
    if not ok:
        raise Refused(f"no flash on a low battery: {why}")
    ctx.say(why)


def run_job(job, rd, rig=None, cancelled=lambda: False, now=time.time):
    """run one job's steps under its claim (the caller holds it); the result as a dict"""
    ctx = Ctx(job, rd, rig, cancelled)
    res = {"id": job["id"], "who": job["who"], "started": utcnow(), "steps": [], "status": "done"}
    ok, head = checkout_clean(job_checkout(job))
    res["checkout"], res["head"] = job_checkout(job), head
    if not ok:
        res.update(status="refused", reason=f"checkout not clean: {head}")
        ctx.say(res["reason"])
        return res
    if job.get("sources"):
        ok, shead = checkout_clean(job_sources(job))
        res["sources"], res["sources_head"] = job_sources(job), shead
        if not ok:
            res.update(status="refused", reason=f"sources not clean: {shead}")
            ctx.say(res["reason"])
            return res
    if job.get("sotto"):
        ok, thead = checkout_clean(job_sotto(job))
        res["sotto"], res["sotto_head"] = job_sotto(job), thead
        if not ok:
            res.update(status="refused", reason=f"sotto not clean: {thead}")
            ctx.say(res["reason"])
            return res
    ctx.say(f"job {job['id']} by {job['who']}, checkout {res['checkout']} at {head}"
            + (f", module sources {res['sources']} at {res['sources_head']}" if job.get("sources") else ""))
    bt = (job.get("inbox") or {}).get("branch_tools")
    if bt:                              # an inbox job's branch_tools_commit (bench_inbox.Inbox.branch_tools)
        res["branch_tools"] = bt
        ctx.say(f"the checkout is main {str(bt.get('main'))[:12]} with these tools from branch commit"
                f" {str(bt.get('commit'))[:12]} ({', '.join(bt.get('branches') or [])}): "
                + ", ".join(f"{f['path']} {f['blob'][:12]}" for f in bt.get("files") or []))
    env = step_env(job)
    deadline = now() + 60 * float(job["minutes"])
    mine = []                           # this job's background receive modules (UV-380, UV-21)
    bgs = []                            # all of this job's background steps: (do, process)
    for i, step in enumerate(job["steps"]):
        sr = {"n": i + 1, "do": step["do"], "started": utcnow()}
        res["steps"].append(sr)
        arm_next(ctx, i, step)
        log_at = os.path.getsize(os.path.join(rd, "runner.log"))
        try:
            if cancelled():
                raise Refused("cancelled")
            left = deadline - now()
            if left <= 0:
                raise Refused(f"the job's {job['minutes']} min are used up")
            recheck(ctx, step)
            identify_gate(ctx, step)
            battery_flash_ok(ctx, step)
            if uses_ic7100(step):
                ic7100_ready(ctx, step)
            if uses_cable(step):
                free_cable(ctx, step)
            timeout = min(float(step.get("timeout", STEP_TIMEOUT[step["do"]])), left)
            if step["do"] == "wait":
                rc, why = wait_step(ctx, step)
            elif step["do"] == "arm":
                rc, why = arm_step(ctx, step)
            elif step["do"] == "ic7100.tune":
                ctx.rig("F", step["hz"])
                mode = step.get("mode", "PKTFM")
                ctx.rig("M", mode, 12000 if mode in ("PKTFM", "FM") else 0)
                ctx.rig("L", "RFPOWER", "0")
                got = kb.rig_hz(ctx.rig)
                ctx.say(f"IC-7100 F {got} M {ctx.rig('m')} RFPOWER {rig_power(ctx.rig):.2f}")
                rc, why = (0, None) if got == step["hz"] else (1, f"the rig reads {got}, not {step['hz']}")
            elif step["do"] == "uv380.cmd":
                rc, why = uv380_cmd_step(ctx, step, env)
            elif step["do"] == "uv380.send":
                rc, why = uv380_send_step(ctx, step, env, timeout)
            elif step["do"] == "uv380.m17":
                rc, why = uv380_send_step(ctx, step, env, timeout, uv380_m17_module(step["args"][0]), 45)
            elif step["do"] == "uv380.ysf":
                rc, why = uv380_send_step(ctx, step, env, timeout, uv380_ysf_module(step["args"][0]),
                                          UV380_YSF_RUN_S.get(step["args"][0], 45))
            elif step["do"] == "uv380.voice":
                rc, why = uv380_send_step(ctx, step, env, timeout, uv380_voice_module(step["args"][0]), 45)
            elif step["do"] == "uv380.sotto":
                rc, why = uv380_send_step(ctx, step, env, timeout, uv380_sotto_module(step["args"]), 45)
            elif step["do"] == "uv380.air":
                rc, why = uv380_air_step(ctx, step, env, timeout)
            elif step["do"] == "ic7100.af":
                rc, why = ic7100_af(ctx, step["level"])
            elif step["do"] == "ic7100.tot":
                ic7100_not_held()
                rc, why = ic7100_tot(ctx, step["minutes"])
            elif step["do"] == "serial.list":
                rc, why = serial_list_step(ctx)
            elif step["do"] == "decode":
                rc, why = decode_step(ctx, step, env, timeout)
            elif step["do"] == "voice.take":
                rc, why = voice_take_step(ctx, step, env, timeout)
            elif step["do"] == "serial.identify":
                rc, why = serial_identify_step(ctx, step)
            elif step["do"] == "rt950.listen" and step.get("background"):
                proc = rt950_listen_bg(ctx, step, env)
                BACKGROUND.append(proc)
                bgs.append((step["do"], proc))
                mine.append((step["do"], proc))
                time.sleep(2.0)
                r = proc.poll()
                rc, why = (0, None) if r is None else (1, f"the background rt950.listen exited {r}")
            elif step["do"] in ("rt950.listen", "rt950.keys"):
                rc, why = rt950_listen_step(ctx, step)
            elif step["do"] == "rt950.files":
                rc, why = rt950_files_step(ctx, env)
            elif step["do"] == "rt950.flash":
                rc, why = rt950_flash_step(ctx, step, env, timeout)
            elif step["do"] == "mini.system" and step.get("background"):
                proc = mini_mod_bg(ctx, step, env)
                BACKGROUND.append(proc)
                bgs.append((step["do"], proc))
                mine.append((step["do"], proc))
                time.sleep(2.0)
                r = proc.poll()
                rc, why = (0, None) if r is None else (1, f"the background mini.system exited {r}")
            elif step["do"] in ("mini.identify", "mini.diag", "mini.flash", "mini.system"):
                rc, why = mini_step(ctx, step, env, timeout)
            elif step["do"] == "mini.saver":
                rc, why = mini_saver_step(ctx, step, env)
            elif step["do"] == "mini.resident":
                rc, why = mini_resident_step(ctx, step, env)
            elif step["do"] == "k6.resident":
                rc, why = k6_resident_step(ctx, step, env)
            elif step["do"] == "mini.stage":
                rc, why = mini_stage_step(ctx, step, env, timeout)
            elif step["do"] == "mini.next":
                rc, why = mini_next_step(ctx, step, env, timeout)
            elif step["do"] == "ic7100.power0":
                ctx.rig("L", "RFPOWER", "0")
                p = rig_power(ctx.rig)
                ctx.say(f"IC-7100 RFPOWER {p:.2f}")
                rc, why = (0, None) if p <= POWER_SLACK else (1, f"RFPOWER reads {p:.2f}")
            else:
                argv, cwd, bg = command(job, step, rd)
                if bg:
                    ctx.say("$ (background) " + " ".join(argv))
                    out = "logger.out" if step["do"] == "logger" else step["do"] + ".out"
                    proc = subprocess.Popen(argv, cwd=cwd, env=env, stdin=subprocess.DEVNULL,
                                            stdout=open(os.path.join(rd, out), "a"),
                                            stderr=subprocess.STDOUT, start_new_session=True)
                    BACKGROUND.append(proc)
                    bgs.append((step["do"], proc))
                    # (a ble.kiss or a tnc step too: the job never ends with its central still writing
                    # to the radio)
                    if step["do"] in (
                        "uv380.rx",
                        "uv21.mod",
                        "uv21.sotto",
                        "mod.run",
                        "ble.kiss",
                        "ble.kbd",
                        "ble.bms",
                        "bt.hf",
                        "kdh.console",
                        "tnc.serve",
                        "tnc.plain",
                    ) or (step["do"] == "pluto" and step["args"][0] == "tnc"):
                        mine.append((step["do"], proc))
                    time.sleep(2.0)
                    if step["do"] == "logger":     # the logger holds the K6 cable for the job
                        o = kb.serial_owner()
                        rc, why = (0, None) if o and o.get("who") == job["who"] else (1, "the logger did not start")
                    else:                           # a Pluto rx or receive module: still going (or done)
                        r = proc.poll()
                        rc, why = (0, None) if r in (None, 0) else (1, f"the background {step['do']} exited {r}")
                else:
                    rc, why = run_proc(ctx, argv, cwd, timeout, env)
        except Refused as e:
            rc, why = 1, f"refused: {e}"
        except (OSError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired,
                SystemExit) as e:
            rc, why = 1, f"{type(e).__name__}: {e}"
        if why and not rc:
            rc = 1                            # stopped (cancel, timeout) even if the tool exited 0
        identify_after(ctx, step, rc)
        arm_cue_heard(ctx, step, rc, log_at)
        sr.update(ended=utcnow(), rc=rc, **({"why": why} if why else {}))
        ctx.say(f"step {i + 1} ({step['do']}) rc={rc}" + (f" ({why})" if why else ""))
        if rc and not step.get("continue_on_error"):
            res.update(status="cancelled" if why == "cancelled" or cancelled() else "failed",
                       reason=f"step {i + 1} ({step['do']}): {why or f'exit {rc}'}")
            break
    mini_cut = False
    for do, p in mine:                  # the radio's port stays the job's until they end
        end = time.monotonic() + STEP_TIMEOUT[do]
        while p.poll() is None and time.monotonic() < end and not cancelled():
            time.sleep(0.5)
        if p.poll() is None:
            ctx.say(f"stopping a background {do} still running at the job's end")
            stop_group(p)
            mini_cut = mini_cut or do == "mini.system"
    # a logger holds the K6 cable for its job only, and a failed or cancelled job's other
    # background steps end with it (2026-11-19: a cancelled job's logger, left to its 560 s
    # timeout, held /dev/ttyUSB2, so the next two jobs had no k6.log and failed)
    for do, p in bgs:
        if p.poll() is None and (do == "logger" or res["status"] != "done"):
            ctx.say(f"stopping the job's background {do} still running at its end")
            stop_group(p)
            mini_cut = mini_cut or do == "mini.system"
    # the Mini's module runs on in the radio when its tool is stopped: an armed one waits out its whole
    # arm time, and the next job's first module step finds no system image answering (v2b, v3f 12-14)
    if mini_cut:
        try:
            rc, why = mini_step(ctx, {"do": "mini.system", "ask": "stop"}, env, STEP_TIMEOUT["mini.system"])
            ctx.say("the job's Mini module stopped" if not rc else f"the job's Mini module: {why}")
        except (Refused, OSError, ValueError, subprocess.SubprocessError) as e:
            ctx.say(f"the job's Mini module not stopped: {type(e).__name__}: {e}")
    if ctx.af0 is not None:             # the speaker back as the job found it, whatever happened
        try:
            ic7100_af(ctx, "restore")
        except (OSError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired) as e:
            ctx.say(f"IC-7100 AF not put back: {type(e).__name__}: {e}")
    res["ended"] = utcnow()
    ctx.say(f"job {job['id']} {res['status']}" + (f": {res.get('reason')}" if res.get("reason") else ""))
    return res


# ---- the queue ----

def ensure_dirs():
    for d in ("incoming", "done", "failed", "refused", "cancelled"):
        os.makedirs(qdir(d), exist_ok=True)


def put_json(p, v):
    os.makedirs(os.path.dirname(p), exist_ok=True)
    tmp = p + ".tmp"
    with open(tmp, "w") as f:
        json.dump(v, f, indent=1)
    os.replace(tmp, p)


def get_json(p):
    try:
        return json.load(open(p))
    except (OSError, ValueError):
        return None


def known_ids():
    ids = set()
    for d in ("incoming", "done", "failed", "refused", "cancelled"):
        ids |= {f[:-5] for f in os.listdir(qdir(d)) if f.endswith(".json")}
    r = get_json(qdir("running.json"))
    if r:
        ids.add(r.get("id"))
    return ids


def submit(job):
    ensure_dirs()
    probs = check_job(job)
    if not probs and job["id"] in known_ids():
        probs.append(f"id {job['id']} is in the queue already (pick a new id)")
    if probs:
        return probs
    job = dict(job, submitted=utcnow(), submitted_at=round(time.time(), 3))
    put_json(os.path.join(qdir("incoming"), job["id"] + ".json"), job)
    note(f"queued {job['id']} by {job['who']}")
    return []


def waiting():
    out = []
    for f in os.listdir(qdir("incoming")):
        if f.endswith(".json"):
            j = get_json(os.path.join(qdir("incoming"), f))
            if j:
                out.append(j)
    return sorted(out, key=lambda j: (j.get("submitted_at", 0), j.get("id", "")))


def finish(job, res, where):
    rd = run_dir(job["id"])
    put_json(os.path.join(rd, "result.json"), res)
    put_json(os.path.join(qdir(where), job["id"] + ".json"), dict(job, result=res))
    with contextlib.suppress(FileNotFoundError):
        os.remove(os.path.join(qdir("incoming"), job["id"] + ".json"))
    note(f"{where} {job['id']} ({job['who']})" + (f": {res.get('reason')}" if res.get("reason") else ""))
    r = job.get("repeat")
    if r and where in ("done", "failed"):
        nb = time.time() + 60 * float(r["every_min"])
        if nb < parse_utc(r["until"]):
            base = re.sub(r"-r\d+$", "", job["id"])
            n = int((re.search(r"-r(\d+)$", job["id"]) or [0, 0])[1]) + 1
            nj = {k: v for k, v in job.items() if k not in ("result", "submitted", "submitted_at")}
            nid = f"{base}-r{n}"[:64]
            nj = retarget(nj, run_dir(job["id"]), run_dir(nid))
            nj.update(id=nid, not_before=datetime.datetime.fromtimestamp(
                nb, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"))
            probs = submit(nj)
            if probs:
                note(f"repeat of {job['id']} not queued: {'; '.join(probs)}")


def retarget(job, old_rd, new_rd):
    """a repeat's copy of a job: paths inside the last run's folder (an inbox job's run:NAME, or a
    local job naming its own run folder) moved to the new run's folder, so each run keeps its own
    outputs (and an inbox job's come back in its results)"""
    job = json.loads(json.dumps(job))
    olds = {os.path.abspath(old_rd), os.path.realpath(old_rd)}   # as written, and with links resolved

    def fix(v):
        if not isinstance(v, str):
            return v
        pre, x = "", v
        if v.startswith("--") and "=" in v:
            pre, x = v.split("=", 1)
            pre += "="
        for o in olds:
            if x == o or x.startswith(o + os.sep):
                return pre + new_rd + x[len(o):]
        return v

    for s in job.get("steps") or []:
        for f in ("bundle", "image", "module", "radio_tool"):
            if f in s:
                s[f] = fix(s[f])
        if isinstance(s.get("args"), list):
            s["args"] = [fix(a) for a in s["args"]]
    return job


def cancel_path(job_id):
    return os.path.join(qdir(), f"cancel-{job_id}")


# ---- the Mini's idle screensaver (Jeff, 2026-12-09: "I'd like to have that module run when the
# mini is not busy"): radios/uv5rmini/mod/saver.c sent by the runner itself while it has no job
SAVER_IDLE_MIN = (
    2,
    240,
)
SAVER_POLL_S = 60.0                # the Mini's report asked this often while the runner is idle
SAVER_FIELDS = (                   # a change in any is someone at the radio
    "hz",
    "mon",
    "key",
    "ptt",
)
SAVER_SETS = (
    "on",
    "off",
)
SAVER_ON_ONLY = (                  # what only "set": "on" takes
    "module",
    "sha256",
    "idle_min",
)
SAVER_RUN = {}                     # this runner's own view: running, activity, last report, port


def saver_path(name="mini-saver.json"):
    return os.path.join(work(), "state", name)


def saver_state():
    """what the last mini.saver step set ({} : never set, off)"""
    return get_json(saver_path()) or {}


def saver_running(v=None):
    """whether the module that runs on the Mini is the one this runner started; kept in state/ so a
    runner that re-executes after a self-update still stops it before the next job"""
    if v is not None:
        SAVER_RUN["running"] = bool(v)
        put_json(saver_path("mini-saver-run.json"), {"running": bool(v), "at": utcnow()})
    elif "running" not in SAVER_RUN:
        SAVER_RUN["running"] = bool((get_json(saver_path("mini-saver-run.json")) or {}).get("running"))
    return SAVER_RUN["running"]


def check_mini_saver(step, what, problems):
    if step.get("set") not in SAVER_SETS:
        problems.append(f"{what}: set: \"on\" (with module, sha256, idle_min) or \"off\"")
        return
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    if step["set"] == "off":
        if any(k in step for k in SAVER_ON_ONLY):
            problems.append(f"{what}: module, sha256 and idle_min only with set \"on\"")
        return
    if not (isinstance(step.get("module"), str) and step["module"].strip().endswith(".m5u")):
        problems.append(f"{what}: module: radios/uv5rmini/mod/saver.c as tools/mini_mod.py build wrote it (.m5u)")
    if not HEX_RE.match(str(step.get("sha256", ""))):
        problems.append(f"{what}: sha256: the module file's, 64 lower-case hex")
    m = step.get("idle_min", 10)
    if not isinstance(m, int) or isinstance(m, bool) or not SAVER_IDLE_MIN[0] <= m <= SAVER_IDLE_MIN[1]:
        problems.append(f"{what}: idle_min: whole minutes {SAVER_IDLE_MIN[0]}..{SAVER_IDLE_MIN[1]} with nothing"
                        " happening on the Mini before the screensaver starts")


def saver_tools(st=None):
    """a checkout with radios/uv5rmini/tools/mini_system.py: the one the "on" job ran from while it
    is still there, else the inbox worktree of the installed runner (selftest_checkout)"""
    st = saver_state() if st is None else st
    for p in [
        st.get("tools"),
        selftest_checkout(),
    ]:
        if p and os.path.isfile(os.path.join(p, "radios", "uv5rmini", "tools", "mini_system.py")):
            return p
    return None


def saver_tool(args, timeout, st=None):
    """mini_system.py PORT ARGS...: (rc, text); rc None when it could not run"""
    tools = saver_tools(st)
    if not tools:
        return None, "no checkout with radios/uv5rmini/tools/mini_system.py"
    try:
        port = radio_cable("uv5rmini")
    except Refused as e:
        return None, str(e)
    if port_users(os.path.realpath(port)):
        return None, f"{port} is open in another process"
    argv = [py(), os.path.join(tools, "radios", "uv5rmini", "tools", "mini_system.py"), port, *args]
    try:
        p = subprocess.run(argv, stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=timeout,
                           start_new_session=True)
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, f"{type(e).__name__}: {e}"
    return p.returncode, (p.stdout or "") + (p.stderr or "")


def saver_stop(why):
    """wake the screensaver this runner left running (BFMX); True when nothing of ours runs now"""
    if not saver_running():
        return True
    rc, text = saver_tool(["stop"], 40)
    saver_running(False)
    SAVER_RUN["activity"] = time.monotonic()
    got = re.findall(r"^(MODULE[^\n]*|NO MODULE[^\n]*)", text or "", re.M)
    note(f"saver: stopped ({why}): {got[-1] if got else text.strip()[-200:] if text else rc}")
    return rc == 0 or (text and "NO MODULE RUNNING" in text)


def saver_report():
    """the Mini's report as a dict (mini_system.parse's fields), or None"""
    rc, text = saver_tool(["id"], 20)
    if rc != 0 or not text:
        return None
    m = MINI_REPORT_RE.search(text)
    if not m:
        return None
    return dict(re.findall(r"(\w+)=([0-9A-F]+)", m.group(0)))


def saver_tick(now=time.monotonic):
    """one look while the runner is idle: start the screensaver when the Mini has been left alone.
    What it found is kept for the inbox's status.json (saver_status), with the time it last
    changed, so a status that has not changed is not pushed again"""
    got = saver_look(now)
    if got is not None and got != (SAVER_RUN.get("result") or [None])[0]:
        SAVER_RUN["result"] = [got, utcnow()]
    return got


def saver_status():
    """the screensaver for status.json: on, its idle minutes, whether ours runs, the last look"""
    st = saver_state()
    if not st:
        return None
    r = SAVER_RUN.get("result") or [None, None]
    return {"on": bool(st.get("on")), "idle_min": st.get("idle_min"), "running": saver_running(),
            "last": r[0], "since": r[1]}


def saver_look(now=time.monotonic):
    """saver_tick's look itself: None when it did not look (off, paused, or looked under a minute ago)"""
    st = saver_state()
    if not st.get("on") or os.path.exists(qdir("PAUSE")) or STOPPING or resident_state().get("on"):
        return None
    t = now()
    if t - SAVER_RUN.get("polled", -1e9) < SAVER_POLL_S:
        return None
    SAVER_RUN["polled"] = t
    SAVER_RUN.setdefault("activity", t)
    d = saver_report()
    if d is None:                         # cable out, the radio off, not the system image: wait
        if saver_running():
            saver_running(False)
        SAVER_RUN["activity"] = t
        SAVER_RUN.pop("last", None)
        return "no report"
    seen = {k: d.get(k) for k in SAVER_FIELDS}
    if seen != SAVER_RUN.get("last") or d.get("key", "FF") != "FF" or d.get("ptt", "0") != "0":
        SAVER_RUN["activity"] = t
    SAVER_RUN["last"] = seen
    if d.get("mod") == "5":               # a module runs: ours (left alone), or someone else's
        if not saver_running():
            SAVER_RUN["activity"] = t
        return "module running"
    if saver_running():                   # ours ended by itself: a key on the radio woke it
        saver_running(False)
        SAVER_RUN["activity"] = t
        note("saver: woken on the radio")
        return "woken"
    if t - SAVER_RUN["activity"] < 60 * st.get("idle_min", 10):
        return "busy"
    mod = saver_path("mini-saver.m5u")
    if not os.path.isfile(mod) or sha256(mod) != st.get("sha256"):
        note(f"saver: {mod} is missing or not the sha256 the mini.saver step saw; off until it is set again")
        put_json(saver_path(), dict(st, on=False, why="module file changed"))
        return "module changed"
    rc, text = saver_tool(["mod", mod, "10", "stay"], 90, st)
    if rc == 0 and "MODULE RUNNING" in (text or ""):
        saver_running(True)
        note(f"saver: started after {(t - SAVER_RUN['activity']) / 60:.0f} min with nothing happening on the Mini")
        return "started"
    SAVER_RUN["activity"] = t             # refused, ended at once (a key was down), or no answer
    got = re.findall(r"^(MODULE[^\n]*|NO MODULE[^\n]*)", text or "", re.M)
    note(f"saver: did not start: {got[-1] if got else (text or '').strip()[-200:]}")
    return "not started"


def cmd_saver(a):
    st = saver_state()
    if a.off:
        saver_stop("bench_runner.py saver off")
        put_json(saver_path(), dict(st, on=False, by="bench_runner.py saver off", at=utcnow()))
        st = saver_state()
    print(json.dumps(dict(st, running=saver_running()), indent=1, sort_keys=True))
    return 0


# ---- the Mini in service: a resident module (Jeff, 2026-12-15) ----
# On 12-15 another project's job stopped PigAlarm's live relay (pignus) on the Mini at 3:28 PM PT
# and nothing put it back: two hours of alarms went nowhere, silently. A resident module is the
# Mini's service: the runner keeps it running, refuses other projects' Mini jobs unless they
# borrow the radio, puts it back after every job that touched the Mini, and restarts it when its
# idle look finds none running.

RESIDENT_SETS = (
    "on",
    "off",
)
RESIDENT_NAME_RE = re.compile(r"[A-Za-z0-9][A-Za-z0-9 ._-]{0,39}")
RESIDENT_POLL_S = 300.0            # the idle look at the Mini's report
RESIDENT_SECONDS = 60              # a start: MODULE RUNNING after this long
RESIDENT_RUN = {}
BORROWABLE = (
    "uv5rmini",
    "k6",
)


def resident_path(name="mini-resident.json"):
    return os.path.join(work(), "state", name)


SELFTEST_NO_RESIDENTS = []         # non-empty while the selftest checks its sample jobs


def resident_state():
    """what the last mini.resident step set ({}: never set, off). The selftest's sample jobs are
    written for an idle bench: a radio in service for someone (12-15 evening, the PigAlarm relay)
    must not fail them, or a good main is never installed"""
    if SELFTEST_NO_RESIDENTS:
        return {}
    return get_json(resident_path()) or {}


def resident_status():
    """the resident for status.json: on, its name and owner, the last look"""
    st = resident_state()
    if not st:
        return None
    r = RESIDENT_RUN.get("result") or [None, None]
    return {"on": bool(st.get("on")), "name": st.get("name"), "who": st.get("who"),
            "sha256": st.get("sha256"), "restarts": st.get("restarts", 0), "last": r[0], "since": r[1]}


def check_mini_resident(job, step, what, problems):
    if step.get("set") not in RESIDENT_SETS:
        problems.append(f"{what}: set: \"on\" (with module, sha256, name) or \"off\"")
        return
    if step.get("args") or step.get("background"):
        problems.append(f"{what}: takes no args, never in the background")
    st = resident_state()
    if st.get("on") and st.get("who") != job.get("who"):
        problems.append(f"{what}: the Mini is in service for {st.get('who')} ({st.get('name')}); only they"
                        " set or end it")
    if step["set"] == "off":
        if any(k in step for k in ("module", "sha256", "name")):
            problems.append(f"{what}: module, sha256 and name only with set \"on\"")
        if "stop" in step and not isinstance(step["stop"], bool):
            problems.append(f"{what}: stop: true (also stop the module) or false")
        return
    if not (isinstance(step.get("module"), str) and step["module"].strip().endswith(".m5u")):
        problems.append(f"{what}: module: what tools/mini_mod.py build wrote (.m5u)")
    if not HEX_RE.match(str(step.get("sha256", ""))):
        problems.append(f"{what}: sha256: the module file's, 64 lower-case hex")
    if not RESIDENT_NAME_RE.fullmatch(str(step.get("name", ""))):
        problems.append(f"{what}: name: what the module is for, such as \"PigAlarm relay\" (40 plain characters)")


def check_borrow(job, problems):
    """a job by anyone but a resident's owner may touch that radio (the Mini, the K6) only when it
    borrows it"""
    b = job.get("borrow", [])
    if not (isinstance(b, list) and all(r in BORROWABLE for r in b)):
        problems.append(f"borrow: a list of radios in service to borrow ({', '.join(BORROWABLE)})")
        return
    st = resident_state()
    if st.get("on") and st.get("who") != job.get("who") and "uv5rmini" not in b \
            and "uv5rmini" in job_radios(job):
        problems.append(f"the Mini is in service for {st.get('who')} ({st.get('name')}): add \"borrow\":"
                        " [\"uv5rmini\"] to use it, and the runner puts that module back after the job")
    st = k6_resident_state()
    if st.get("on") and st.get("who") != job.get("who") and "k6" not in b and k6_touched(job):
        problems.append(f"the K6 is in service for {st.get('who')} ({st.get('name')}): add \"borrow\":"
                        " [\"k6\"] to use it (its module ends only by MENU at the radio), and the runner"
                        " starts that module again after the job")


def resident_start(why, st=None, say=None):
    """stop whatever module runs on the Mini, then send the resident and leave it running: (ok, text)"""
    st = resident_state() if st is None else st
    mod = resident_path("mini-resident.m5u")
    if not os.path.isfile(mod) or sha256(mod) != st.get("sha256"):
        return False, f"{mod} is missing or not the sha256 the mini.resident step saw"
    saver_running(False)
    rc, text = saver_tool(["stop"], 40, st)
    if rc is None:
        return False, text
    rc, text = saver_tool(["mod", mod, str(RESIDENT_SECONDS), "stay"], RESIDENT_SECONDS + 300, st)
    ok = rc == 0 and "MODULE RUNNING" in (text or "")
    got = re.findall(r"^(MODULE[^\n]*|NO MODULE[^\n]*)", text or "", re.M)
    line = f"resident {st.get('name')}: {'started' if ok else 'NOT started'} ({why})" + \
        ("" if ok else f": {got[-1] if got else (text or '').strip()[-200:]}")
    note(line)
    if say:
        say(line)
    if ok:
        RESIDENT_RUN["started"] = time.monotonic()
    return ok, line


def mini_resident_step(ctx, step, env=None):
    """mini.resident: the Mini in service (its module kept in state/ and started now) or not"""
    st = resident_state()
    if step["set"] == "off":
        if step.get("stop"):
            saver_tool(["stop"], 40, st)
        put_json(resident_path(), dict(st, on=False, by=ctx.job["id"], at=utcnow()))
        ctx.say(f"the Mini is out of service ({st.get('name')} {'stopped' if step.get('stop') else 'left as it is'})")
        return 0, None
    mod = os.path.expanduser(step["module"])
    if not os.path.isfile(mod):
        raise Refused(f"no {mod}")
    if sha256(mod) != step["sha256"]:
        raise Refused(f"{step['module']}: sha256 {sha256(mod)}, not the job's {step['sha256']}")
    os.makedirs(resident_path(""), exist_ok=True)
    shutil.copyfile(mod, resident_path("mini-resident.m5u"))
    st = {"on": True, "sha256": step["sha256"], "name": step["name"], "who": ctx.job["who"],
          "tools": job_checkout(ctx.job), "by": ctx.job["id"], "at": utcnow(), "restarts": 0}
    put_json(resident_path(), st)
    ok, line = resident_start(f"mini.resident on in {ctx.job['id']}", st, ctx.say)
    return (0, None) if ok else (1, line)


def resident_after(job, res):
    """after a job that touched the Mini: the resident back, unless the job's last Mini step was the
    mini.resident that set it (it runs already) or the job ended the service"""
    st = resident_state()
    if not st.get("on"):
        return None
    last = [s for s in job.get("steps", []) if str(s.get("do", "")).startswith("mini.")]
    if last and last[-1].get("do") == "mini.resident" and res.get("status") == "done":
        return None
    ok, line = resident_start(f"after {job['id']}", st)
    return {"restored": ok, "note": line}


def resident_tick(now=time.monotonic):
    """the idle look: the Mini's report every RESIDENT_POLL_S; no module running there (mod is not
    5) means the resident died or someone stopped it by hand: start it again and count it"""
    st = resident_state()
    if not st.get("on") or os.path.exists(qdir("PAUSE")) or STOPPING:
        return None
    t = now()
    if t - RESIDENT_RUN.get("polled", -1e9) < RESIDENT_POLL_S:
        return None
    RESIDENT_RUN["polled"] = t
    d = saver_report()
    if d is None:
        got = "no report"                 # cable out, the radio off, or a module that answers nothing
    elif d.get("mod") == "5":
        got = "running"
    else:
        ok, line = resident_start("the idle look found no module running")
        st = dict(resident_state(), restarts=int(resident_state().get("restarts", 0)) + 1, restarted=utcnow())
        put_json(resident_path(), st)
        got = "restarted" if ok else "restart failed"
    if got != (RESIDENT_RUN.get("result") or [None])[0]:
        RESIDENT_RUN["result"] = [got, utcnow()]
    return got


# ---- the K6 in service (Jeff, 2026-12-15): PigAlarm's live receiver ----
# From 6:25 PM PT on 12-15 another project's jobs tried mod.run on the K6 while pigrx (the live
# alarm receiver, -D PIG_STAY=1) ran there; only its holding the cable stopped them. As the Mini's
# resident: other projects' K6 jobs are refused unless they borrow it, and after a job that touched
# the K6 the runner starts the module again (over the cable: the K6 must be back in EXPLORE or the
# arena, so a borrower ends the module at the radio first or loads its own, which returns).

K6_RESIDENT_SECONDS = 20           # a start: the cable session listens this long, then leaves it
K6_RESIDENT_STEPS = (
    "mod.run",
    "radio.identify",
    "logger",
    "arm",
)


def k6_resident_state():
    """what the last k6.resident step set ({}: never set, off; the selftest's samples: as above)"""
    if SELFTEST_NO_RESIDENTS:
        return {}
    return get_json(resident_path("k6-resident.json")) or {}


def k6_resident_status():
    st = k6_resident_state()
    if not st:
        return None
    return {"on": bool(st.get("on")), "name": st.get("name"), "who": st.get("who"), "args": st.get("args"),
            "restarts": st.get("restarts", 0), "last": st.get("last"), "since": st.get("last_at")}


def k6_touched(job):
    """does the job use the K6: k6.* steps, and mod.run, radio.identify, logger or arm on it"""
    for s in job.get("steps", []):
        do = str(s.get("do", ""))
        if do.startswith("k6.") or (do in K6_RESIDENT_STEPS and s.get("radio", "k6") == "k6"):
            return True
    return False


def check_k6_resident(job, step, what, problems):
    if step.get("set") not in RESIDENT_SETS:
        problems.append(f"{what}: set: \"on\" (with args and name) or \"off\"")
        return
    if step.get("background") or "seconds" in step:
        problems.append(f"{what}: never in the background, no seconds")
    st = k6_resident_state()
    if st.get("on") and st.get("who") != job.get("who"):
        problems.append(f"{what}: the K6 is in service for {st.get('who')} ({st.get('name')}); only they"
                        " set or end it")
    if step["set"] == "off":
        if any(k in step for k in ("args", "name", "start")):
            problems.append(f"{what}: args, name and start only with set \"on\"")
        return
    args = step.get("args")
    if not (isinstance(args, list) and args and all(isinstance(a, str) for a in args)
            and UV21_MOD_RE.match(args[0])):
        problems.append(f"{what}: args: a module's name in c/k6/mod, then NAME=number settings (as mod.run)")
    else:
        if not os.path.isfile(os.path.join(job_sources(job), "c", "k6", "mod", args[0] + ".c")):
            problems.append(f"{what}: the sources have no c/k6/mod/{args[0]}.c")
        if len(args) - 1 > UV21_MOD_DEFINES:
            problems.append(f"{what}: {UV21_MOD_DEFINES} settings at most")
        for d in args[1:]:
            if not UV21_MOD_DEFINE.fullmatch(d):
                problems.append(f"{what}: {d!r}: NAME=number or NAME=n1,n2,... (hex or decimal)")
    if "start" in step and not isinstance(step["start"], bool):
        problems.append(f"{what}: start: false (it runs already) or true")
    if not RESIDENT_NAME_RE.fullmatch(str(step.get("name", ""))):
        problems.append(f"{what}: name: what the module is for, such as \"PigAlarm receiver\" (40 plain characters)")


def k6_tool(argv, timeout):
    """run k6_install.py (a seam for the tests): (rc or None, its output)"""
    try:
        p = subprocess.run(argv, capture_output=True, text=True, timeout=timeout, stdin=subprocess.DEVNULL)
        return p.returncode, (p.stdout or "") + (p.stderr or "")
    except (OSError, subprocess.TimeoutExpired) as e:
        return None, f"{type(e).__name__}: {e}"


def k6_resident_start(why, st=None, say=None):
    """send the K6 its resident module over the cable and leave it running: (ok, line)"""
    st = k6_resident_state() if st is None else st
    args, log = st.get("args") or [""], resident_path("k6-resident.log")
    src = os.path.join(st.get("sources", ""), "c", "k6", "mod", args[0] + ".c")
    if not os.path.isfile(src):
        ok, text = False, f"{src} is gone (the job's sources)"
    else:
        if os.path.exists(log):
            os.remove(log)
        argv = [py(), os.path.join(st.get("tools") or os.path.dirname(HERE), "tools", "k6_install.py"), "--port", k6_cable(),
                "--key-file", key_path(), "run", src] + [x for d in args[1:] for x in ("-D", d)] \
            + ["--log", log, "--seconds", str(K6_RESIDENT_SECONDS)]
        rc, text = k6_tool(argv, K6_RESIDENT_SECONDS + 240)
        logged = open(log, errors="replace").read() if os.path.exists(log) else ""
        ok = rc == 0 and "K6 MOD run" in logged
        text = (logged or text or "").strip()
    line = f"k6 resident {st.get('name')}: {'started' if ok else 'NOT started'} ({why})" + \
        ("" if ok else f": {text[-200:]}")
    note(line)
    if say:
        say(line)
    put_json(resident_path("k6-resident.json"), dict(k6_resident_state() or st, last="running" if ok else "start failed",
                                                     last_at=utcnow()))
    return ok, line


def k6_resident_step(ctx, step, env=None):
    """k6.resident: the K6 in service (its module started now, unless "start": false) or not"""
    st = k6_resident_state()
    if step["set"] == "off":
        put_json(resident_path("k6-resident.json"), dict(st, on=False, by=ctx.job["id"], at=utcnow()))
        ctx.say(f"the K6 is out of service ({st.get('name')}; its module runs until MENU at the radio)")
        return 0, None
    os.makedirs(resident_path(""), exist_ok=True)
    st = {"on": True, "args": list(step["args"]), "name": step["name"], "who": ctx.job["who"],
          "sources": job_sources(ctx.job), "tools": job_checkout(ctx.job), "by": ctx.job["id"],
          "at": utcnow(), "restarts": 0}
    put_json(resident_path("k6-resident.json"), st)
    if step.get("start") is False:
        ctx.say(f"the K6 is in service for {st['who']} ({st['name']}), running already")
        return 0, None
    ok, line = k6_resident_start(f"k6.resident on in {ctx.job['id']}", st, ctx.say)
    return (0, None) if ok else (1, line)


def k6_resident_after(job, res):
    """after a job that touched the K6: the resident started again, unless the job's last K6 step
    was the k6.resident that set it"""
    st = k6_resident_state()
    if not st.get("on") or not k6_touched(job):
        return None
    k6 = [s for s in job.get("steps", []) if str(s.get("do", "")).startswith("k6.") or
          (s.get("do") in K6_RESIDENT_STEPS and s.get("radio", "k6") == "k6")]
    if k6 and k6[-1].get("do") == "k6.resident" and res.get("status") == "done":
        return None
    ok, line = k6_resident_start(f"after {job['id']}", st)
    if ok:
        put_json(resident_path("k6-resident.json"), dict(k6_resident_state(),
                                                         restarts=int(k6_resident_state().get("restarts", 0)) + 1))
    return {"restored": ok, "note": line}


def mini_saver_step(ctx, step, env=None):
    """mini.saver: the idle screensaver on (its module kept in state/) or off"""
    st = saver_state()
    if step["set"] == "off":
        saver_stop(f"mini.saver off in {ctx.job['id']}")
        put_json(saver_path(), dict(st, on=False, by=ctx.job["id"], at=utcnow()))
        ctx.say("the Mini's idle screensaver is off")
        return 0, None
    mod = os.path.expanduser(step["module"])
    if not os.path.isfile(mod):
        raise Refused(f"no {mod}")
    if sha256(mod) != step["sha256"]:
        raise Refused(f"{step['module']}: sha256 {sha256(mod)}, not the job's {step['sha256']}")
    os.makedirs(saver_path(""), exist_ok=True)
    shutil.copyfile(mod, saver_path("mini-saver.m5u"))
    put_json(saver_path(), {"on": True, "sha256": step["sha256"], "idle_min": step.get("idle_min", 10),
                            "tools": job_checkout(ctx.job), "by": ctx.job["id"], "at": utcnow()})
    SAVER_RUN["activity"] = time.monotonic()
    ctx.say(f"the Mini's idle screensaver is on: it starts after {step.get('idle_min', 10)} min with nothing"
            " happening on the Mini while the runner has no job")
    return 0, None


def serve_once(rig=None, now=time.time, claim=kb.claim, release=kb.release, on_start=None):
    """start the next job that may run now; True when one ran. on_start(job) once it has its claim"""
    ensure_dirs()
    if os.path.exists(qdir("PAUSE")) or STOPPING:
        return False
    for job in waiting():
        jid = job["id"]
        if os.path.exists(cancel_path(jid)):
            os.remove(cancel_path(jid))
            finish(job, {"id": jid, "status": "cancelled", "reason": "cancelled before it ran"}, "cancelled")
            continue
        if job.get("not_before") and parse_utc(job["not_before"]) > now():
            continue
        probs = check_job(job)
        if probs:
            finish(job, {"id": jid, "status": "refused", "reason": "; ".join(probs)}, "refused")
            continue
        try:
            claim(job["who"], float(job["minutes"]) + 2, f"bench runner job {jid}", hz=claim_hz(job))
        except SystemExit as e:
            waited = now() - float(job.get("submitted_at") or now())
            if job.get("not_before"):
                waited = now() - parse_utc(job["not_before"])
            if waited > 60 * float(job.get("wait_bench_min", 60)):
                finish(job, {"id": jid, "status": "failed", "reason": f"the bench stayed busy: {e}"}, "failed")
            continue                          # busy: try the next job (another channel may be free)
        put_json(qdir("running.json"), {"id": jid, "who": job["who"], "pid": os.getpid(), "since": utcnow(),
                                         "job": job})
        os.remove(os.path.join(qdir("incoming"), jid + ".json"))
        note(f"running {jid} ({job['who']})")
        if on_start:
            try:
                on_start(job)
            except Exception as e:            # the inbox's push must never stop the job
                note(f"on_start for {jid}: {type(e).__name__}: {e}")
        radios = job_radios(job)
        watch = None
        if "uv5rmini" in radios and saver_running():
            saver_stop(f"before {jid}")
        try:
            battery_check(radios, f"before {jid}")
            if bb:
                watch = BatteryWatch(job, run_dir(jid))
                watch.start()
            res = run_job(job, run_dir(jid), rig, now=now,
                          cancelled=lambda: bool(STOPPING) or os.path.exists(cancel_path(jid)))
            if "uv5rmini" in radios:
                got = resident_after(job, res)
                if got:
                    res["resident"] = got
            got = k6_resident_after(job, res)
            if got:
                res["k6_resident"] = got
        except Exception as e:                # the runner must outlive any one job
            res = {"id": jid, "status": "failed", "reason": f"runner error {type(e).__name__}: {e}"}
        finally:
            if watch:
                watch.stop()
            with contextlib.suppress(SystemExit):
                release(job["who"])
            with contextlib.suppress(FileNotFoundError):
                os.remove(qdir("running.json"))
        with contextlib.suppress(FileNotFoundError):
            os.remove(cancel_path(jid))
        if radios and not STOPPING:
            after = battery_check(radios, f"after {jid}")
            res["battery"] = {r: dict({"state": v[1], "why": v[2]}, **(v[0] or {})) for r, v in after.items()}
        finish(job, res, {"done": "done", "cancelled": "cancelled", "refused": "refused"}.get(res["status"], "failed"))
        return True
    return False


def cmd_serve(a):
    import fcntl
    ensure_dirs()
    lk = open(os.path.join(qdir(), "runner.lock"), "a")
    try:
        fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        raise SystemExit("a bench runner is already running")
    stale = get_json(qdir("running.json"))
    if stale:                                 # a runner that died mid-job: say so, don't rerun it
        j = dict(stale.get("job") or {"id": stale["id"], "who": stale.get("who", "?")}, repeat=None)
        finish(j, {"id": stale["id"], "status": "failed", "reason": "the runner stopped during this job"}, "failed")
        os.remove(qdir("running.json"))
    note(f"runner started, pid {os.getpid()}")
    print(f"bench runner: queue {qdir()}, log {runner_log()}", flush=True)
    signal.signal(signal.SIGTERM, lambda *x: STOPPING.append(1))
    inbox = bi.Inbox() if bi else None
    if inbox:
        bi.bind(sys.modules.get(__name__))
        note("inbox " + ("on" if inbox.enabled() else "off (state/inbox.off)") + ", self-update "
             + ("on" if inbox.autoupdate() else "off (state/autoupdate.off)"))
    t_battery = 0.0
    while not STOPPING:
        BACKGROUND[:] = [p for p in BACKGROUND if p.poll() is None]
        ran = serve_once(on_start=inbox.started if inbox else None)
        if ran:
            t_battery = time.monotonic()        # its after-job reading (and the watch's) just came
            SAVER_RUN["activity"] = time.monotonic()     # a job just ran: the idle time starts again
        elif bb and not STOPPING and time.monotonic() - t_battery >= bb.EVERY_S:
            t_battery = time.monotonic()
            battery_check(bb.RADIOS, "every 10 min")
        if inbox:
            inbox.finished()
            act = None if STOPPING else inbox.tick(idle=not ran)
            if act == "exec":                 # a newer runner is installed: become it (same pid)
                note("runner re-executing the newly installed runner")
                lk.close()
                os.execv(sys.executable, [sys.executable, os.path.join(work(), "bin", "bench_runner.py")]
                         + sys.argv[1:])
            if act == "restart":              # the unit changed: systemd restarts us on it
                note("runner exiting so systemd restarts it on the new unit")
                return 75
        if not ran:
            try:
                resident_tick()
            except Exception as e:            # the resident's watch must never stop the runner
                note(f"resident: {type(e).__name__}: {e}")
            try:
                saver_tick()
            except Exception as e:            # the screensaver must never stop the runner
                note(f"saver: {type(e).__name__}: {e}")
            time.sleep(a.every)
    note("runner stopped (SIGTERM)")
    return 0


def load_job(p):
    try:
        return json.load(open(p))
    except (OSError, ValueError) as e:
        raise SystemExit(f"{p}: {e}")


def cmd_check(a):
    probs = check_job(load_job(a.job))
    for p in probs:
        print("REFUSED:", p)
    if not probs:
        print("ok: the job keeps the bench rules")
    return 2 if probs else 0


def cmd_submit(a):
    job = load_job(a.job)
    probs = submit(job)
    for p in probs:
        print("REFUSED:", p)
    if probs:
        return 2
    print(f"queued {job['id']}: {len(waiting())} waiting; results in {run_dir(job['id'])}"
          f" (bench_runner.py show {job['id']})")
    return 0


def runner_pid():
    import fcntl
    p = os.path.join(qdir(), "runner.lock")
    if not os.path.exists(p):
        return False
    with open(p, "a") as lk:
        try:
            fcntl.flock(lk, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError:
            return True
        fcntl.flock(lk, fcntl.LOCK_UN)
    return False


def cmd_status(a):
    ensure_dirs()
    print(f"runner     {'running' if runner_pid() else 'NOT running'}"
          + ("; PAUSED: " + open(qdir("PAUSE")).read().strip() if os.path.exists(qdir("PAUSE")) else ""))
    if os.path.exists(hold_path()):
        print("IC-7100    held for Jeff:", open(hold_path()).read().strip())
    r = get_json(qdir("running.json"))
    print("running   ", f"{r['id']} ({r['who']}) since {r['since']}" if r else "nothing")
    for j in waiting():
        print("waiting   ", j["id"], f"({j['who']})", ("not before " + j["not_before"]) if j.get("not_before") else "")
    done = []
    for d in ("done", "failed", "refused", "cancelled"):
        for f in os.listdir(qdir(d)):
            if f.endswith(".json"):
                done.append((os.path.getmtime(os.path.join(qdir(d), f)), d, f[:-5]))
    for t, d, jid in sorted(done)[-a.last:]:
        j = get_json(os.path.join(qdir(d), jid + ".json")) or {}
        why = (j.get("result") or {}).get("reason", "")
        print(f"{d:10s} {jid} {time.strftime('%H:%M:%SZ', time.gmtime(t))}" + (f": {why}" if why else ""))


def cmd_show(a):
    rd = run_dir(a.id)
    res = get_json(os.path.join(rd, "result.json"))
    if res is None:
        for d in ("incoming", "refused", "cancelled"):
            j = get_json(os.path.join(qdir(d), a.id + ".json"))
            if j:
                res = j.get("result") or {"status": "waiting" if d == "incoming" else d}
    print(json.dumps(res, indent=1) if res else f"no job {a.id}")
    lp = os.path.join(rd, "runner.log")
    if os.path.exists(lp):
        print(f"--- {lp} (last {a.lines} lines)")
        print("".join(open(lp, errors="replace").readlines()[-a.lines:]), end="")


def cmd_cancel(a):
    ensure_dirs()
    open(cancel_path(a.id), "w").write(a.by)
    note(f"cancel {a.id} asked by {a.by}")
    print(f"asked: {a.id} stops at once if running (SIGTERM), or never starts")


def cmd_pause(a):
    ensure_dirs()
    open(qdir("PAUSE"), "w").write(" ".join(a.why) or "paused")
    note("paused: " + (" ".join(a.why) or "-"))
    print("paused: no new job starts (the running one finishes; cancel stops it)")


def cmd_resume(a):
    with contextlib.suppress(FileNotFoundError):
        os.remove(qdir("PAUSE"))
    note("resumed")
    print("resumed")


def cmd_hold(a):
    os.makedirs(os.path.dirname(hold_path()), exist_ok=True)
    open(hold_path(), "w").write(" ".join(a.why) or f"held {utcnow()}")
    note("IC-7100 held: " + (" ".join(a.why) or "-"))
    print("IC-7100 held: no IC-7100 step runs until free-ic7100")


def cmd_switch(a):
    """inbox on|off, autoupdate on|off: a state file the runner reads each loop"""
    f = os.path.join(work(), "state", f"{a.cmd}.off")
    os.makedirs(os.path.dirname(f), exist_ok=True)
    if a.onoff == "off":
        open(f, "w").write(utcnow())
    else:
        with contextlib.suppress(FileNotFoundError):
            os.remove(f)
    note(f"{a.cmd} {a.onoff}")
    print(f"{a.cmd} {a.onoff}" + (" (the runner picks it up within seconds)" if runner_pid() else ""))


def cmd_rollback(a):
    """put back the runner files the last self-update replaced, and stop self-update"""
    b = kb.path("bin")
    prev = os.path.join(b, "previous")
    if not os.path.isdir(prev) or not os.listdir(prev):
        raise SystemExit("no previous runner in " + prev)
    for f in os.listdir(prev):
        shutil.copy2(os.path.join(prev, f), os.path.join(b, f))
        print("restored", os.path.join(b, f))
    os.makedirs(os.path.join(work(), "state"), exist_ok=True)
    open(os.path.join(work(), "state", "autoupdate.off"), "w").write(f"rollback {utcnow()}")
    note("rollback: previous runner files restored, self-update off")
    print("self-update is off (autoupdate on turns it back on); now: systemctl --user restart blowfang-bench-runner")


def cmd_free(a):
    with contextlib.suppress(FileNotFoundError):
        os.remove(hold_path())
    note("IC-7100 freed")
    print("IC-7100 free for the runner (it sets power 0 and checks the frequency before each key-up)")


# ---- install and self-test ----

def unit_text():
    w = work()
    return f"""[Unit]
Description=blowfang bench runner: the threads' staged bench jobs under Jeff's bench rules (tools/bench_runner.py)
After=rigctld.service k6-idkeeper.service

[Service]
Environment=BLOWFANG_WORK={w}
ExecStart=/usr/bin/python3 {os.path.join(w, 'bin', 'bench_runner.py')} serve
Restart=on-failure
RestartSec=30
KillMode=mixed
TimeoutStopSec=60

[Install]
WantedBy=default.target
"""


def esptool_found():
    """where bench_esp32.py will find esptool (its own order), or None"""
    for p in (os.path.join(work(), "venvs", "esp", "bin", "esptool"),
              os.path.join(work(), "venvs", "esp", "bin", "esptool.py")):
        if os.access(p, os.X_OK):
            return p
    return shutil.which("esptool") or shutil.which("esptool.py")


def cmd_install(a):
    b = kb.path("bin")
    os.makedirs(b, exist_ok=True)
    for f in (
        "bench_runner.py",
        "bench_inbox.py",
        "bench_battery.py",
        "bench_jeff_ok.py",
        "k6_bench.py",
        "k6-reset-trigger.sh",
    ):
        src = os.path.join(HERE, f)
        if not os.path.exists(src):
            continue
        if os.path.realpath(src) != os.path.realpath(os.path.join(b, f)):
            shutil.copy2(src, os.path.join(b, f))
        os.chmod(os.path.join(b, f), 0o755)
        print("installed", os.path.join(b, f))
    head = subprocess.run(["git", "-C", HERE, "rev-parse", "HEAD"], capture_output=True, text=True)
    if head.returncode == 0 and os.path.realpath(HERE) != os.path.realpath(b):
        put_json(os.path.join(b, ".installed.json"), {"commit": head.stdout.strip(), "at": utcnow(),
                                                       "why": f"install from {os.path.dirname(HERE)}"})
        print("from commit", head.stdout.strip())
    ensure_dirs()
    if a.unit:
        d = os.path.expanduser("~/.config/systemd/user")
        os.makedirs(d, exist_ok=True)
        open(os.path.join(d, "blowfang-bench-runner.service"), "w").write(unit_text())
        print("wrote", os.path.join(d, "blowfang-bench-runner.service"),
              "\nthen: systemctl --user daemon-reload && systemctl --user enable --now blowfang-bench-runner")


def sample_jobs(tmp, co, key):
    """(name, job, should_pass) for the self-test, with files staged under tmp"""
    img_keyed = os.path.join(tmp, "keyed.bin")
    open(img_keyed, "wb").write(b"\0" * 100 + key + b"\0" * 100)
    img_plain = os.path.join(tmp, "plain.bin")
    open(img_plain, "wb").write(b"\0" * 100 + PLACEHOLDER + b"\0" * 100)
    img_other = os.path.join(tmp, "other.bin")
    open(img_other, "wb").write(b"\0" * 100 + bytes(16) + b"\1" * 100)
    wav = os.path.join(tmp, "x.wav")
    open(wav, "wb").write(b"RIFF")
    rwav = os.path.join(tmp, "relay.wav")          # pluto_bench relay reads its length: 60 s of silence
    import wave
    with wave.open(rwav, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(8000)
        w.writeframes(bytes(2 * 8000 * 60))
    mod = os.path.join(tmp, "mod.bin")
    esp_img = os.path.join(tmp, "pigalarm.bin")
    open(esp_img, "wb").write(b"\xff" * 0x2000 + b"\xe9" + b"\0" * 0x100)
    open(mod, "wb").write(b"\0" * 64)
    h = sha256
    base = dict(who="selftest", freq_mhz=440.850, minutes=10, checkout=co)
    J = lambda jid, *steps, **kw: dict(base, id=jid, steps=list(steps), **kw)
    return [
        ("OTA flash, keyed image", J("ok-update", {"do": "radio.identify", "radio": "k6"}, {"do": "k6.update", "image": img_keyed, "sha256": h(img_keyed), "commit": "8a78fb5"}), True),
        ("cable flash, unkeyed (k6_install keys it)", J("ok-flash", {"do": "radio.identify", "radio": "k6"}, {"do": "k6.flash", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), True),
        ("Pluto send at -60 on 440.850", J("ok-pluto", {"do": "pluto", "args": ["send", wav, "--gain", "-60"]}), True),
        ("Pluto keyed CW for the K6's BFO module, timed from its log",
         J("ok-pluto-cw", {"do": "mod.run", "radio": "k6", "args": ["morsecw"], "seconds": 150, "background": True},
           {"do": "pluto", "args": ["cw", "VVV DE AG7EW", "--levels", "0,-20,-40", "--gain", "-60", "--follow", os.path.join(tmp, "k6mod.log")]}), True),
        ("a K6 module kept in library slot 25 over the cable",
         J("ok-k6-lib", {"do": "mod.run", "radio": "k6", "args": ["morsecw"], "install": 25, "replaces": "PIGALARM"}), True),
        ("a K6 module over a slot, by the MENU's row in place of a name",
         J("bad-k6-lib-row", {"do": "mod.run", "radio": "k6", "args": ["morsecw"], "install": 18, "replaces": 15}), False),
        ("a K6 module over a help deck's slot", J("bad-k6-lib", {"do": "mod.run", "radio": "k6", "args": ["morsecw"], "install": 13}), False),
        ("PigAlarm's alarm silenced from the cable",
         J("ok-k6-quiet", {"do": "mod.run", "radio": "k6", "args": ["pig16alrx"], "quiet_on": "pig alarm", "background": True}), True),
        ("quiet_on on an install",
         J("bad-k6-quiet-lib", {"do": "mod.run", "radio": "k6", "args": ["pigalarm"], "install": 25, "quiet_on": "pig alarm"}), False),
        ("quiet_on on the UV-21",
         J("bad-uv21-quiet", {"do": "mod.run", "radio": "uv21", "args": ["sottorx"], "quiet_on": "x"}), False),
        ("a K6 library install in the background",
         J("bad-k6-lib-bg", {"do": "mod.run", "radio": "k6", "args": ["morsecw"], "install": 25, "background": True}), False),
        ("Pluto keyed CW above -30 dB", J("bad-pluto-cw", {"do": "pluto", "args": ["cw", "VVV DE AG7EW", "--gain", "-20"]}), False),
        ("Pluto BLE-style packets on 70 cm at -40", J("ok-pluto-adv", {"do": "pluto", "args": ["adv", "--hz", "440850000", "--seconds", "30", "--gain", "-40"]}, freq_mhz=440.850), True),
        ("Pluto FSTV test card on 13 cm", J("mini-13cm-vid-ok", {"do": "pluto", "args": ["fstv", "--hz", "2410000000", "--seconds", "30", "--gain", "-10", "--check", "0.2", "--out", "ref"]}, freq_mhz="bench"), True),
        ("Pluto relay: pigfsk on 440.850, the repeater heard on 145.750", J("ok-relay", {"do": "pluto", "args": [
            "relay", rwav, "--hz", "440850000", "--rx-hz", "145750000", "--gains=-60,-80,-100,-120",
            "--decode", "pigfsk:slow", "--out", "relay.json"]}, freq_mhz="bench"), True),
        ("pigcap: the K6 records 145.750 (chirpcap CAP_HZ), the Pluto plays a repeater's output there",
         J("ok-pigcap", {"do": "mod.run", "radio": "k6", "args": ["chirpcap", "CAP_HZ=145750000", "SLOTS=39"],
                         "seconds": 600, "background": True},
           {"do": "pluto", "args": ["pigcap", "--hz", "145750000", "--gain", "-70", "--follow",
                                    os.path.join(tmp, "k6mod.log"), "--out", os.path.join(tmp, "pigcap1")]},
           freq_mhz="bench"), True),
        ("pigcap on 145.750 with only 440.850 claimed", J("bad-pigcapclaim", {"do": "pluto", "args": [
            "pigcap", "--hz", "145750000", "--gain", "-70"]}, freq_mhz=440.850), False),
        ("pigcap on 145.750 above -3 dB", J("bad-pigcapgain", {"do": "pluto", "args": [
            "pigcap", "--hz", "145750000", "--gain", "-2"]}, freq_mhz="bench"), False),
        ("Pluto relay with only 440.850 claimed", J("bad-relayclaim", {"do": "pluto", "args": [
            "relay", rwav, "--hz", "440850000", "--rx-hz", "145750000", "--gains=-60"]}, freq_mhz=440.850), False),
        ("Pluto relay above -30 dB", J("bad-relaygain", {"do": "pluto", "args": [
            "relay", rwav, "--hz", "440850000", "--rx-hz", "145750000", "--gains=-60,-20"]}, freq_mhz="bench"), False),
        ("Pluto relay too long for the step", J("bad-relaylong", {"do": "pluto", "args": [
            "relay", rwav, "--hz", "440850000", "--rx-hz", "145750000", "--gains=" + ",".join(["-60"] * 24)]},
            freq_mhz="bench"), False),
        ("Pluto FSTV too long", J("mini-13cm-vid-long", {"do": "pluto", "args": ["fstv", "--hz", "2410000000", "--seconds", "145", "--gain", "-10"]}, freq_mhz="bench"), False),
        ("Pluto FSTV with no frequency", J("mini-13cm-vid-nohz", {"do": "pluto", "args": ["fstv", "--seconds", "30"]}, freq_mhz="bench"), False),
        ("Pluto DATV color card on 13 cm", J("mini-13cm-vid-dok", {"do": "pluto", "args": ["datv", "--hz", "2410000000", "--seconds", "30", "--gain", "-10", "--check", "0.2", "--out", "dref"]}, freq_mhz="bench"), True),
        ("Pluto DATV too long", J("mini-13cm-vid-dlong", {"do": "pluto", "args": ["datv", "--hz", "2410000000", "--seconds", "145", "--gain", "-10"]}, freq_mhz="bench"), False),
        ("Pluto BLE-style packets for too long", J("bad-pluto-adv", {"do": "pluto", "args": ["adv", "--hz", "440850000", "--seconds", "400", "--gain", "-40"]}, freq_mhz=440.850), False),
        ("module over the Pluto", J("ok-upload", {"do": "k6.upload", "module": mod, "sha256": h(mod), "args": ["--via", "pluto", "--pluto-gain", "-52", "--rounds", "1"]}), True),
        ("chirp1: module over the Pluto with the IC-7100 left alone, then the chirp packets",
         J("ok-chirp", {"do": "k6.upload", "module": mod, "sha256": h(mod), "args": ["--via", "pluto", "--listen", "log", "--log", os.path.join(tmp, "k6.log"), "--rounds", "3"]},
           {"do": "pluto", "args": ["chirp", "--follow", os.path.join(tmp, "k6.log"), "--out", os.path.join(tmp, "chirp1")]}), True),
        ("FT8 sweep: the self-labelled frames from the Pluto, the K6 receiving",
         J("ok-ft8", {"do": "pluto", "args": ["ft8", "--follow", os.path.join(tmp, "k6.log"), "--out", os.path.join(tmp, "ft8s")]}), True),
        ("an upload listening to the K6 log needs the Pluto", J("bad-listen", {"do": "k6.upload", "module": mod, "sha256": h(mod), "args": ["--listen", "log", "--log", os.path.join(tmp, "k6.log")]}), False),
        ("logger then wait for a line", J("ok-logger", {"do": "logger", "seconds": 900}, {"do": "wait", "pattern": "K6 BOOT", "seconds": 60}), True),
        ("IC-7100 send on 440.850", J("ok-ic", {"do": "ic7100", "args": ["send", wav, "--freq", "440850000"]}), True),
        ("Pluto receive on NOAA 162.550", J("ok-rx", {"do": "pluto", "args": ["rx", os.path.join(tmp, "n.wav"), "--hz", "162550000"]}), True),
        ("OTA flash of an unkeyed image", J("bad-unkeyed", {"do": "k6.update", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), False),
        ("flash of an image keyed with another key", J("bad-otherkey", {"do": "k6.flash", "image": img_other, "sha256": h(img_other), "commit": "8a78fb5"}), False),
        ("never-flash commit", J("bad-never", {"do": "k6.update", "image": img_keyed, "sha256": h(img_keyed), "commit": "acd06ba"}), False),
        ("sha256 that doesn't match", J("bad-sha", {"do": "k6.update", "image": img_keyed, "sha256": "0" * 64, "commit": "8a78fb5"}), False),
        ("Pluto send on 2 m", J("bad-2m", {"do": "pluto", "args": ["send", wav, "--hz", "146520000"]}), False),
        ("Pluto send at -20 dB", J("bad-gain", {"do": "pluto", "args": ["send", wav, "--gain", "-20"]}), False),
        ("Pluto ladder reaching -25", J("bad-gains", {"do": "pluto", "args": ["steps", wav, "--gains", "-70,-50,-25"]}), False),
        ("Pluto send off the claimed channel", J("bad-chan", {"do": "pluto", "args": ["send", wav, "--hz", "441850000"]}), False),
        ("claim on 2 m", J("bad-claim", {"do": "wait", "seconds": 1}, freq_mhz=146.52), False),
        ("Pluto channelizer on its ARM, 2 channels for 20 min", J("ok-chan", {"do": "pluto", "args": ["chan", os.path.join(tmp, "pc.armhf"), os.path.join(tmp, "c"), "--hz", "441000000", "--channels", "440300000,441700000", "--seconds", "1200"]}), True),
        ("Pluto channelizer longer than its step may run", J("bad-chan", {"do": "pluto", "args": ["chan", os.path.join(tmp, "pc.armhf"), os.path.join(tmp, "c"), "--seconds", "1700"]}), False),
        ("SOTTO TRX's listener on the Pluto for 20 min", J("ok-sotto", {"do": "pluto", "args": ["sotto", os.path.join(tmp, "ps.armhf"), os.path.join(tmp, "s"), "--seconds", "1200"]}), True),
        ("SOTTO TRX's listener with no end", J("bad-sotto", {"do": "pluto", "args": ["sotto", os.path.join(tmp, "ps.armhf"), os.path.join(tmp, "s"), "--seconds", "0"]}), False),
        ("anything naming ttyUSB2", J("bad-tty", {"do": "pluto", "args": ["rx", "/dev/ttyUSB2"]}), False),
        ("module with the job's own key file", J("bad-key", {"do": "k6.upload", "module": mod, "sha256": h(mod), "args": ["--key-file", key_path()]}), False),
        ("a file in /tmp", J("bad-tmp", {"do": "ic7100", "args": ["send", "/tmp/x.wav", "--freq", "440850000"]}), False),
        ("IC-7100 power 1.0", J("bad-power", {"do": "ic7100", "args": ["id"]}, ic7100_power_max=1.0), False),
        ("a script step", J("bad-script", {"do": "script", "args": ["go.sh"]}), False),
        ("rxmap's Line A override", J("bad-linea", {"do": "k6.upload", "module": mod, "sha256": h(mod), "args": ["--south-of-line-a"]}), False),
        ("checkout outside the worktrees", J("bad-co", {"do": "wait", "seconds": 1}, checkout="/tmp"), False),
        ("IC-7100 send with no --freq", J("bad-nofreq", {"do": "ic7100", "args": ["send", wav]}), False),
        ("UV-380 at 0 W, one send on 441.850", J("ok-uv380", {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2"]}, {"do": "uv380.send"}, freq_mhz=441.850), True),
        ("UV-380 power 1000", J("bad-uvpower", {"do": "uv380.cmd", "args": ["power 1000"]}, freq_mhz=441.850), False),
        ("UV-380 memory write", J("bad-uvwr", {"do": "uv380.cmd", "args": ["wr 40020018 1"]}, freq_mhz=441.850), False),
        ("UV-380 M17 BERT at 0 W on 441.850, the Pluto listening", J("ok-m17", {"do": "pluto", "args": ["rx", os.path.join(tmp, "m.cf32"), "--hz", "441900000", "--seconds", "40"], "background": True}, {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2", "trim -935"]}, {"do": "uv380.m17", "args": ["bert"]}, {"do": "uv380.cmd", "args": ["trim 5745"]}, freq_mhz=441.850), True),
        ("UV-380 M17 with no plan", J("bad-m17", {"do": "uv380.m17"}, freq_mhz=441.850), False),
        ("UV-380 YSF DN at 0 W on 441.850, the Pluto listening", J("ok-ysf", {"do": "pluto", "args": ["rx", os.path.join(tmp, "y.cf32"), "--hz", "441900000", "--seconds", "40"], "background": True}, {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2", "trim -580"]}, {"do": "uv380.ysf", "args": ["dn"]}, {"do": "uv380.cmd", "args": ["trim 6100"]}, freq_mhz=441.850), True),
        ("UV-380 YSF with a plan it doesn't have", J("bad-ysf", {"do": "uv380.ysf", "args": ["vw"]}, freq_mhz=441.850), False),
        ("UV-380 DMR voice test pattern at 0 W on 441.850, the Pluto listening", J("ok-dvoice", {"do": "pluto", "args": ["rx", os.path.join(tmp, "v.cf32"), "--hz", "441900000", "--seconds", "40"], "background": True}, {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2"]}, {"do": "uv380.voice", "args": ["pn"]}, freq_mhz=441.850), True),
        ("UV-380 FM tap receive in the background while the Pluto sends on 441.850", J("ok-uvrx", {"do": "uv380.rx", "args": ["tap"], "background": True}, {"do": "wait", "seconds": 30}, {"do": "pluto", "args": ["send", wav, "--hz", "441850000", "--gain", "-50"]}, freq_mhz=441.850), True),
        ("UV-380 receive with a plan it doesn't have", J("bad-uvrx", {"do": "uv380.rx", "args": ["../c6m17tx_bert.c"]}, freq_mhz=441.850), False),
        ("UV-380 sotto as YSF through the C6000 core at 0 W on 441.850, the Pluto listening", J("ok-sotto", {"do": "pluto", "args": ["rx", os.path.join(tmp, "s.cf32"), "--hz", "441850000", "--seconds", "40"], "background": True}, {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2", "trim -580"]}, {"do": "uv380.sotto", "args": ["ysf"]}, {"do": "uv380.cmd", "args": ["trim 6100"]}, freq_mhz=441.850), True),
        ("UV-380 sotto with a mode it doesn't have", J("bad-sotto", {"do": "uv380.sotto", "args": ["p25"]}, freq_mhz=441.850), False),
        ("UV-380 image's own M17 send of the test message at 0 W on 441.850", J("ok-air", {"do": "uv380.cmd", "args": ["listen 0", "power 0", "zero 2", "trim 6100"]}, {"do": "uv380.air", "args": ["m17", "test"]}, freq_mhz=441.850), True),
        ("Pluto parrot on 441.850 for 20 min", J("ok-parrot", {"do": "pluto", "args": ["parrot", "--hz", "441850000", "--gain", "-40", "--minutes", "20"]}, freq_mhz=441.850, minutes=25), True),
        ("UV-380 air send with the words swapped", J("bad-air", {"do": "uv380.air", "args": ["ysf", "dry", "test"]}, freq_mhz=441.850), False),
        ("UV-380 DMR voice with a module path", J("bad-dvoice", {"do": "uv380.voice", "args": ["../txreq.c"]}, freq_mhz=441.850), False),
        ("Pluto send in the background", J("bad-bgtx", {"do": "pluto", "args": ["send", wav, "--gain", "-60"], "background": True}), False),
        ("UV-380 to 440.850 under a 441.850 claim", J("bad-uvfreq", {"do": "uv380.cmd", "args": ["freq 440850"]}, freq_mhz=441.850), False),
        ("Pluto reads the Mini's Bluetooth carrier beside the next step", J("ok-ble", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("ok-ble"), "ch37.json"), "--addr", "C2:46:4D:49:4E:01", "--seconds", "105",
            "--by-data"], "background": True}, {"do": "wait", "seconds": 5}, freq_mhz="bench"), True),
        ("Pluto Bluetooth read of an address that is not ours", J("bad-bleaddr", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("bad-bleaddr"), "x.json"), "--addr", "11:22:33:44:55:66"]}, freq_mhz="bench"), False),
        ("Pluto Bluetooth read that keeps the raw capture", J("bad-blekeep", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("bad-blekeep"), "x.json"), "--addr", "C2:46:4D:49:4E:01",
            "--keep", os.path.join(run_dir("bad-blekeep"), "x.cs16")]}, freq_mhz="bench"), False),
        ("Pluto Bluetooth read written outside the run folder", J("bad-bleout", {"do": "pluto.ble", "args": [
            "rx", os.path.join(tmp, "x.json"), "--addr", "C2:46:4D:49:4E:01"]}, freq_mhz="bench"), False),
        ("Pluto Bluetooth read on 2405 MHz (the Mini's adverts moved there)", J("ok-ble2405", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("ok-ble2405"), "x.json"), "--addr", "C2:46:4D:49:4E:01",
            "--hz", "2405000000", "--seconds", "60"], "background": True}, {"do": "wait", "seconds": 5},
            freq_mhz="bench"), True),
        ("Pluto Bluetooth read outside the 2.4 GHz band", J("bad-blehz", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("bad-blehz"), "x.json"), "--addr", "C2:46:4D:49:4E:01",
            "--hz", "2500000000"]}, freq_mhz="bench"), False),
        ("Pluto Bluetooth read of five minutes and more", J("bad-blelong", {"do": "pluto.ble", "args": [
            "rx", os.path.join(run_dir("bad-blelong"), "x.json"), "--addr", "C2:46:4D:49:4E:01",
            "--seconds", "301"]}, freq_mhz="bench"), False),
        ("Bluetooth central: four frames to the Mini once its module advertises, on the claimed channel",
         J("ok-kiss", {"do": "ble.kiss", "args": ["link", os.path.join(run_dir("ok-kiss"), "ble.json"), "--frames", "4",
                                                  "--every", "15", "--seconds", "150", "--start-file", "mini-system.out",
                                                  "--start-pattern", "ble adv", "--start-wait", "60"]},
           freq_mhz=440.850), True),
        ("Bluetooth central as the PigAlarm P4: NUS lines to the Mini's relay, on the claimed channel",
         J("ok-kissnus", {"do": "ble.kiss", "args": ["link", os.path.join(run_dir("ok-kissnus"), "ble.json"),
                                                     "--service", "nus", "--addr", "C2:46:4E:55:53:02",
                                                     "--frames", "2", "--every", "20",
                                                     "--text", "ALERT TEMP=1.%02d THRESH=2.00",
                                                     "--expect", "TX OK q=%02d", "--seconds", "150"]},
           freq_mhz=440.850), True),
        ("Bluetooth central with a service that is neither", J("bad-kisssvc", {"do": "ble.kiss", "args": [
            "link", os.path.join(run_dir("bad-kisssvc"), "ble.json"), "--service", "uart"]},
            freq_mhz=440.850), False),
        ("Bluetooth central to an address that is not ours", J("bad-kissaddr", {"do": "ble.kiss", "args": [
            "link", os.path.join(run_dir("bad-kissaddr"), "ble.json"), "--addr", "11:22:33:44:55:66"]},
            freq_mhz=440.850), False),
        ("Bluetooth central with no claim on the channel the radio answers on", J("bad-kissclaim", {"do": "ble.kiss", "args": [
            "link", os.path.join(run_dir("bad-kissclaim"), "ble.json")]}, freq_mhz="bench"), False),
        ("Bluetooth central under a 441.850 claim", J("bad-kisschan", {"do": "ble.kiss", "args": [
            "link", os.path.join(run_dir("bad-kisschan"), "ble.json")]}, freq_mhz=441.850), False),
        ("Bluetooth central with a start file outside the run folder", J("bad-kissfile", {"do": "ble.kiss", "args": [
            "link", os.path.join(run_dir("bad-kissfile"), "ble.json"), "--start-file", os.path.join(tmp, "x.out"),
            "--start-pattern", "ble adv"]}, freq_mhz=440.850), False),
        ("Stand-in keyboard for the Mini's keyboard host, armed for its module's scan",
         J("ok-kbd", {"do": "ble.kbd", "args": ["standin", os.path.join(run_dir("ok-kbd"), "kbd.json"), "--log",
                                                "mini-system.out", "--text", "AG7EW 73", "--seconds", "240"],
                      "background": True}, {"do": "wait", "seconds": 5}, freq_mhz="bench"), True),
        ("Stand-in keyboard typing a chat line, Enter and a gear change",
         J("ok-kbdkeys", {"do": "ble.kbd", "args": ["standin", os.path.join(run_dir("ok-kbdkeys"), "kbd.json"),
                                                    "--log", "mini-system.out", "--keys", "AG7EW 73{ENTER}{WAIT5}{UP}",
                                                    "--seconds", "300"], "background": True},
           {"do": "wait", "seconds": 5}, freq_mhz="bench"), True),
        ("Stand-in keyboard given both --text and --keys", J("bad-kbdboth", {"do": "ble.kbd", "args": [
            "standin", os.path.join(run_dir("bad-kbdboth"), "kbd.json"), "--log", "mini-system.out", "--text", "x",
            "--keys", "x{ENTER}"], "background": True}, freq_mhz="bench"), False),
        ("Stand-in keyboard reading a file outside the run folder", J("bad-kbdlog", {"do": "ble.kbd", "args": [
            "standin", os.path.join(run_dir("bad-kbdlog"), "kbd.json"), "--log", os.path.join(tmp, "x.out")],
            "background": True}, freq_mhz="bench"), False),
        ("Stand-in keyboard with no --log", J("bad-kbdnolog", {"do": "ble.kbd", "args": [
            "standin", os.path.join(run_dir("bad-kbdnolog"), "kbd.json")], "background": True}, freq_mhz="bench"), False),
        ("Stand-in keyboard writing outside the run folder", J("bad-kbdout", {"do": "ble.kbd", "args": [
            "standin", os.path.join(tmp, "kbd.json"), "--log", "mini-system.out"], "background": True},
            freq_mhz="bench"), False),
        ("Read the repeater battery's BMS (JBD state of charge)",
         J("ok-bms", {"do": "ble.bms", "args": ["read", os.path.join(run_dir("ok-bms"), "bms.json"), "--name",
                                               "BATT_29C3", "--scan", "60", "--reads", "3"]}), True),
        ("Read a battery that is not one of Jeff's", J("bad-bmsname", {"do": "ble.bms", "args": [
            "read", os.path.join(run_dir("bad-bmsname"), "bms.json"), "--name", "BATT_0000"]}), False),
        ("Read a battery with no --name", J("bad-bmsnoname", {"do": "ble.bms", "args": [
            "read", os.path.join(run_dir("bad-bmsnoname"), "bms.json")]}), False),
        ("Read a battery into a file outside the run folder", J("bad-bmsout", {"do": "ble.bms", "args": [
            "read", os.path.join(tmp, "bms.json"), "--name", "BATT_29C3"]}), False),
        ("Read a battery with too short a timeout", J("bad-bmstime", {"do": "ble.bms", "args": [
            "read", os.path.join(run_dir("bad-bmstime"), "bms.json"), "--name", "BATT_29C3", "--scan", "120"],
            "timeout": 60}), False),
        ("Stand-in headset for the Mini's Audio Gateway host, armed for its module's search",
         J("ok-hf", {"do": "bt.hf", "args": ["headset", os.path.join(run_dir("ok-hf"), "hf.json"), "--log",
                                             "mini-system.out", "--seconds", "240"], "background": True},
           {"do": "wait", "seconds": 5}, freq_mhz="bench"), True),
        ("Stand-in headset with no --log", J("bad-hfnolog", {"do": "bt.hf", "args": [
            "headset", os.path.join(run_dir("bad-hfnolog"), "hf.json")], "background": True}, freq_mhz="bench"), False),
        ("Stand-in headset reading a file outside the run folder", J("bad-hflog", {"do": "bt.hf", "args": [
            "headset", os.path.join(run_dir("bad-hflog"), "hf.json"), "--log", os.path.join(tmp, "x.out")],
            "background": True}, freq_mhz="bench"), False),
        ("KISS modem on TCP for the Mini, armed for its module's word, and Ragtime's stand-in sending two frames",
         J("ok-tnc", {"do": "tnc.serve", "args": ["serve", "--kiss-port", "8120", "--cmd-port", "8320", "--seconds", "600",
                                                  "--leave-after", "5", "--out", "tnc.json", "--start-file",
                                                  "mini-system.out", "--start-pattern", "ble link on"], "background": True},
           {"do": "tnc.plain", "args": ["plain", os.path.join(run_dir("ok-tnc"), "plain.json"), "--kiss-port", "8120",
                                        "--cmd-port", "8320", "--send", "30,255", "--seconds", "500"], "background": True},
           freq_mhz=440.850), True),
        ("KISS modem on Ragtime's own ports", J("bad-tncport", {"do": "tnc.serve", "args": [
            "serve", "--kiss-port", "8100", "--cmd-port", "8300", "--seconds", "60"], "background": True},
            freq_mhz=440.850), False),
        ("KISS modem with no ports given", J("bad-tncnoport", {"do": "tnc.serve", "args": [
            "serve", "--seconds", "60"], "background": True}, freq_mhz=440.850), False),
        ("KISS modem with no claim on the channel the radio sends on", J("bad-tncclaim", {"do": "tnc.serve", "args": [
            "serve", "--kiss-port", "8120", "--cmd-port", "8320", "--seconds", "60"], "background": True},
            freq_mhz="bench"), False),
        ("Ragtime's stand-in naming a call that is not ours", J("bad-tnccall", {"do": "tnc.plain", "args": [
            "plain", os.path.join(run_dir("bad-tnccall"), "plain.json"), "--kiss-port", "8120", "--cmd-port", "8320",
            "--call", "N0CALL", "--send", "30", "--seconds", "60"], "timeout": 120}, freq_mhz=440.850), False),
        ("Ragtime's stand-in writing its result outside the run folder", J("bad-tncout", {"do": "tnc.plain", "args": [
            "plain", os.path.join(tmp, "plain.json"), "--kiss-port", "8120", "--cmd-port", "8320", "--seconds", "60"],
            "timeout": 120}, freq_mhz=440.850), False),
        ("Pluto as the far end's KISS modem on the link's channel, and Ragtime's stand-in answering through it",
         J("ok-plutotnc", {"do": "pluto", "args": ["tnc", "--kiss-port", "8130", "--cmd-port", "8330", "--gain", "-30",
                                                   "--minutes", "12", "--leave-after", "20", "--out", "tnc-far.json"],
                           "background": True},
           {"do": "tnc.plain", "args": ["plain", os.path.join(run_dir("ok-plutotnc"), "plain-far.json"), "--kiss-port",
                                        "8130", "--cmd-port", "8330", "--send", "60", "--first", "51", "--after-heard",
                                        "2", "--expect", "2", "--seconds", "600"], "background": True},
           freq_mhz=440.850), True),
        ("Pluto modem on Ragtime's own ports", J("bad-plutotncport", {"do": "pluto", "args": [
            "tnc", "--kiss-port", "8100", "--cmd-port", "8300"], "background": True}, freq_mhz=440.850), False),
        ("Pluto modem above the bench's gain", J("bad-plutotncgain", {"do": "pluto", "args": [
            "tnc", "--kiss-port", "8130", "--cmd-port", "8330", "--gain", "-10"], "background": True},
            freq_mhz=440.850), False),
        ("Pluto modem with no claim on its channel", J("bad-plutotncclaim", {"do": "pluto", "args": [
            "tnc", "--kiss-port", "8130", "--cmd-port", "8330"], "background": True}, freq_mhz=441.850), False),
        ("Pluto flash backup over DFU", J("ok-fwbackup", {"do": "pluto.fw", "args": ["backup", os.path.join(tmp, "bk")]}), True),
        ("Pluto RAM boot of a FIT", J("ok-ramboot", {"do": "pluto.fw", "args": ["ramboot", wav]}), True),
        ("Pluto firmware: a sub-command that isn't one", J("bad-fwsub", {"do": "pluto.fw", "args": ["shell", "reboot"]}), False),
        ("Pluto flash with an extra option", J("bad-fwflash", {"do": "pluto.flash", "args": [wav, os.path.join(tmp, "bk"), "--force"]}), False),
        ("read-only clone of a Baofeng on the K6 cable, with probe blocks", J("ok-kplug", {"do": "kplug.read", "args": ["--ident", "normal", "--extra", "0xB000:0xB400"]}), True),
        ("Baofeng clone with an option it doesn't have", J("bad-kplug", {"do": "kplug.read", "args": ["--write"]}), False),
        ("UV-21 Pro dumper capture, two passes", J("ok-kdhdump", {"do": "radio.identify", "radio": "uv21"}, {"do": "kdh.dump", "args": ["--passes", "2"]}), True),
        ("identify before flash: the UV-21 answers, then its flash", J("ok-identify", {"do": "radio.identify", "radio": "uv21"}, {"do": "kdh.probe", "args": ["--wait-boot-s", "60"]}, {"do": "kdh.flash", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), True),
        ("identify before flash: a UV-21 flash nothing identified", J("bad-noident", {"do": "kdh.flash", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), False),
        ("identify before flash: the UV-21 identified, the UV-32 flashed", J("bad-otherident", {"do": "radio.identify", "radio": "uv21"}, {"do": "kdh.flash", "radio": "uv32", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), False),
        ("identify before flash: one identification, two flashes", J("bad-twoflash", {"do": "radio.identify", "radio": "uv21"}, {"do": "kdh.flash", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}, {"do": "kdh.flash", "image": img_plain, "sha256": h(img_plain), "commit": "8a78fb5"}), False),
        ("identify before flash: a recovery by the UV-21's bootloader", J("ok-identrec", {"do": "radio.identify", "radio": "uv21", "recovery": "the C image failed to boot", "wait_boot_s": 60}), True),
        ("identify before flash: no recovery for the K6", J("bad-identrec", {"do": "radio.identify", "radio": "k6", "recovery": "no K6 lines"}), False),
        ("identify before flash: the Mini by radio.identify", J("bad-identmini", {"do": "radio.identify", "radio": "uv5rmini"}), False),
        ("UV-21 Pro bootloader probe with a flash option", J("bad-kdhprobe", {"do": "kdh.probe", "args": ["--image", wav]}), False),
        ("UV-21 Pro bring-up console: report and RF registers", J("ok-kdhcon", {"do": "kdh.console", "args": ["--send", "ir", "--seconds", "20"]}), True),
        ("UV-21 Pro bring-up console asked to power off", J("bad-kdhcon", {"do": "kdh.console", "args": ["--send", "O"]}), False),
        ("UV-21 cable read in the background (SURF's CW wake) while the Pluto keys CW", J("ok-kdhbg", {"do": "kdh.console", "args": ["--send", "", "--seconds", "90"], "background": True}, {"do": "wait", "seconds": 5}, {"do": "pluto", "args": ["cw", "VVV DE AG7EW", "--gain", "-40"]}, freq_mhz=440.850), True),
        ("UV-21 console in the background that sends its default", J("bad-kdhbg", {"do": "kdh.console", "args": ["--seconds", "90"], "background": True}), False),
        ("UV-21 console in the background that sends a command", J("bad-kdhbg2", {"do": "kdh.console", "args": ["--send", "i", "--seconds", "90"], "background": True}), False),
        ("UV-21 level monitor in the background while the Pluto keys CW at three levels", J("ok-rssimon", {"do": "mod.run", "radio": "uv21", "args": ["rssimon", "RM_S=60"], "background": True}, {"do": "wait", "seconds": 5}, {"do": "pluto", "args": ["cw", "VVV DE AG7EW", "--levels", "0,-15,-30", "--gain", "-45"]}, freq_mhz=440.850), True),
        ("UV-21 Pro RAM module: REG_1F sweep on 439.500", J("ok-uv21mod", {"do": "uv21.mod", "args": ["regsweep", "SW_REG=0x1F", "SW_VALS=0x1657,0xC65A", "SW_HZ=439500000"]}, freq_mhz="bench"), True),
        ("UV-21 sotto receive module in the background while the Pluto sends", J("ok-uv21rx", {"do": "uv21.mod", "args": ["sottorx", "SR_S=90"], "background": True}, {"do": "wait", "seconds": 5}, {"do": "pluto", "args": ["send", wav, "--gain", "-60"]}, freq_mhz=440.850), True),
        ("UV-21 port's sotto receiver in the background while the Pluto sends", J("ok-uv21so", {"do": "uv21.sotto", "args": ["440850000", "90"], "background": True}, {"do": "wait", "seconds": 5}, {"do": "pluto", "args": ["send", wav, "--gain", "-60"]}, freq_mhz=440.850), True),
        ("UV-21 port's sotto receiver on 900 MHz", J("bad-uv21so", {"do": "uv21.sotto", "args": ["900000000", "90"]}, freq_mhz="bench"), False),
        ("UV-21 Sotto-Micro says 440.850 (speaker only)", J("ok-uv21tt", {"do": "uv21.tts", "args": ["440850000"]}, freq_mhz="bench"), True),
        ("UV-21 Sotto-Micro in the background", J("bad-uv21tt", {"do": "uv21.tts", "args": ["440850000"], "background": True}, freq_mhz="bench"), False),
        ("UV-21 module that isn't receive-only, in the background", J("bad-uv21bg", {"do": "uv21.mod", "args": ["regsweep"], "background": True}, freq_mhz="bench"), False),
        ("UV-21 Pro RAM module with a compiler option", J("bad-uv21mod", {"do": "uv21.mod", "args": ["regsweep", "-include/etc/passwd"]}, freq_mhz="bench"), False),
        ("SoapyFang: the UV-21 sim on the live Pluto for 30 min", J("ok-soapy", {"do": "sim.soapyfang", "args": ["--minutes", "30", "--gain", "50", "--image", img_plain, "--syms", wav]}, freq_mhz="bench", minutes=35), True),
        ("SoapyFang without an image (hamlet can't build one)", J("bad-soapyimg", {"do": "sim.soapyfang", "args": ["--minutes", "30"]}, freq_mhz="bench", minutes=35), False),
        ("SoapyFang for an hour", J("bad-soapylong", {"do": "sim.soapyfang", "args": ["--minutes", "60", "--image", img_plain, "--syms", wav]}, freq_mhz="bench", minutes=65), False),
        ("SoapyFang on the LAN", J("bad-soapyhost", {"do": "sim.soapyfang", "args": ["--minutes", "30", "--image", img_plain, "--syms", wav, "--host", "0.0.0.0"]}, freq_mhz="bench", minutes=35), False),
        ("SoapyFang: the RT-950 SURF sim on the live Pluto for 30 min", J("ok-soapy950", {"do": "sim.soapyfang", "args": ["--radio", "rt950", "--minutes", "30", "--gain", "50", "--center", "146520000", "--image", img_plain, "--syms", wav]}, freq_mhz="bench", minutes=35), True),
        ("SoapyFang on a radio it has no board for", J("bad-soapyradio", {"do": "sim.soapyfang", "args": ["--radio", "k6", "--minutes", "30", "--image", img_plain, "--syms", wav]}, freq_mhz="bench", minutes=35), False),
        ("SoapyFang from another source", J("bad-soapysrc", {"do": "sim.soapyfang", "args": ["--minutes", "30", "--image", img_plain, "--syms", wav, "--source", "soapy:driver=plutosdr"]}, freq_mhz="bench", minutes=35), False),
        ("list the serial ports", J("ok-ports", {"do": "serial.list"}, freq_mhz="bench"), True),
        ("ESP32 board: identify, boot log, whole-flash backup", J("ok-esp32", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.console", "usb": "1a86:55d3", "seconds": 20}, {"do": "esp32.backup", "usb": "1a86:55d3"}, freq_mhz="bench", minutes=40), True),
        ("ESP32 board: flash a merged image after identify", J("ok-esp32flash", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.flash", "usb": "1a86:55d3", "image": esp_img, "sha256": h(esp_img)}, freq_mhz="bench", minutes=30), True),
        ("ESP32 board: put a backup back", J("ok-esp32restore", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.flash", "usb": "1a86:55d3", "restore": "ok-esp32"}, freq_mhz="bench", minutes=30), True),
        ("ESP32 flash with no identify first", J("bad-esp32noid", {"do": "esp32.flash", "usb": "1a86:55d3", "image": esp_img, "sha256": h(esp_img)}, freq_mhz="bench"), False),
        ("ESP32 backup with no identify first", J("bad-esp32bk", {"do": "esp32.backup", "usb": "1a86:55d3"}, freq_mhz="bench"), False),
        ("ESP32 step on the K6 cable's ids", J("bad-esp32k6", {"do": "esp32.identify", "usb": "067b:2303"}, freq_mhz="bench"), False),
        ("ESP32 step naming a device", J("bad-esp32dev", {"do": "esp32.identify", "usb": "/dev/ttyACM1"}, freq_mhz="bench"), False),
        ("ESP32 flash naming an image and a restore", J("bad-esp32both", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.flash", "usb": "1a86:55d3", "image": esp_img, "sha256": h(esp_img), "restore": "ok-esp32"}, freq_mhz="bench"), False),
        ("ESP32 flash of an image whose sha256 differs", J("bad-esp32sha", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.flash", "usb": "1a86:55d3", "image": esp_img, "sha256": "0" * 64}, freq_mhz="bench"), False),
        ("ESP32 console with a line for PigAlarm",
         J("ok-esp32send", {"do": "esp32.console", "usb": "1a86:55d3", "reset": False, "seconds": 20,
                            "send": ["pig thresh 12.5", "pig show"]}, freq_mhz="bench"), True),
        ("ESP32 console line with a control byte",
         J("bad-esp32send", {"do": "esp32.console", "usb": "1a86:55d3", "seconds": 20, "send": ["pig\x1bx"]},
           freq_mhz="bench"), False),
        ("ESP32 console longer than its cap", J("bad-esp32con", {"do": "esp32.console", "usb": "1a86:55d3", "seconds": 600}, freq_mhz="bench"), False),
        ("UV-380 tap log decoded on hamlet", J("ok-dec", {"do": "decode", "args": [
            "uv380.tap", os.path.join(run_dir("ok-dec"), "uv380.log"), os.path.join(run_dir("ok-dec"), "tap.wav")]},
            freq_mhz="bench"), True),
        ("Pluto AFSK capture measured on hamlet", J("ok-decafsk", {"do": "decode", "args": [
            "afsk", os.path.join(run_dir("ok-decafsk"), "m.wav"), os.path.join(run_dir("ok-decafsk"), "afsk.json")]},
            freq_mhz="bench"), True),
        ("Pluto pigfsk capture decoded on hamlet", J("ok-decpig", {"do": "decode", "args": [
            "pigfsk", os.path.join(run_dir("ok-decpig"), "m.wav"), os.path.join(run_dir("ok-decpig"), "pig.json")]},
            freq_mhz="bench"), True),
        ("decode with a script", J("bad-dec", {"do": "decode", "args": ["sh", "x"]}, freq_mhz="bench"), False),
        ("tell the K-plug cables apart and save the map", J("ok-ident", {"do": "serial.identify", "args": ["--save"]}, freq_mhz="bench"), True),
        ("a logger on the UV-21's cable", J("ok-uv21log", {"do": "logger", "seconds": 60, "radio": "uv21"}), True),
        ("a UV-21 step sent to the K6's cable", J("bad-radio", {"do": "kdh.probe", "radio": "k6"}, freq_mhz="bench"), False),
        ("RT-950 stock read over its cable", J("ok-rt950", {"do": "rt950.info", "cable": "1a86:7523"}, {"do": "rt950.read", "cable": "1a86:7523", "args": ["--addr", "2", "--passes", "2"]}, freq_mhz="bench"), True),
        ("RT-950 cable read against Stage A", J("ok-rt950cmp", {"do": "rt950.compare", "backup": "rt950-read-1125b"}, freq_mhz="bench"), True),
        ("RT-950 stock and dump images listed", J("ok-rt950files", {"do": "rt950.files"}, freq_mhz="bench"), True),
        ("Mini: armed wait for update mode, then the public N39 build", J("ok-minin39", {"do": "kplug.read", "radio": "uv5rmini", "args": ["--ident", "color"]}, {"do": "mini.identify", "wait_s": 2400, "timeout": 2460}, {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw", "sha256": MINI_N39_SHA256, "battery": "Jeff: full, on the charger"}, {"do": "wait", "seconds": 20}, {"do": "mini.diag"}, freq_mhz="bench", minutes=55), True),
        ("Mini: a trial image through N39's listener", J("ok-minitrial", {"do": "mini.diag"}, {"do": "mini.flash", "kind": "trial", "via": "n39", "image": "images/trial1.ufw", "sha256": "1" * 64, "commit": "ccfa9b7", "battery": "N39 shows 4 bars"}, freq_mhz="bench"), True),
        ("Mini: an armed trial flash through the trial core", J("ok-miniarm", {"do": "mini.system", "ask": "id"}, {"do": "mini.flash", "kind": "trial", "image": "images/trial2.ufw", "sha256": "2" * 64, "commit": "ccfa9b7", "battery": "N39 shows 4 bars", "wait_s": 2400, "timeout": 2900}, freq_mhz="bench", minutes=55), True),
        ("Mini: an image called N39 with another hash", J("bad-minin39", {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw", "sha256": "0" * 64, "battery": "full"}, freq_mhz="bench"), False),
        ("Mini: a flash with nothing said about the battery", J("bad-minibat", {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw", "sha256": MINI_N39_SHA256}, freq_mhz="bench"), False),
        ("Mini: a trial image without its commit", J("bad-minicommit", {"do": "mini.flash", "kind": "trial", "image": "images/trial1.ufw", "sha256": "1" * 64, "battery": "full"}, freq_mhz="bench"), False),
        ("Mini: an image of no known kind", J("bad-minikind", {"do": "mini.flash", "kind": "core", "image": "images/core.ufw", "sha256": "3" * 64, "commit": "ccfa9b7", "battery": "full"}, freq_mhz="bench"), False),
        ("Mini: an image outside its folder", J("bad-minipath", {"do": "mini.flash", "kind": "trial", "image": "../x.ufw", "sha256": "1" * 64, "commit": "ccfa9b7", "battery": "full"}, freq_mhz="bench"), False),
        ("Mini: an armed wait whose timeout ends inside it", J("bad-miniwait", {"do": "mini.identify", "wait_s": 2400}, freq_mhz="bench", minutes=55), False),
        ("Mini: staging the trial from a built core", J("ok-ministage", {"do": "mini.stage", "core": "/tmp/core.bin", "sha256": "4" * 64, "commit": "ccfa9b7", "battery": "Jeff: full"}, freq_mhz="bench"), True),
        ("Mini: staging image 10's trial (stamp 5)", J("ok-ministageboot", {"do": "mini.stage", "core": "/tmp/core.bin", "sha256": "4" * 64, "commit": "ccfa9b7", "battery": "Jeff: full", "boot": True}, freq_mhz="bench"), True),
        ("Mini: staging with boot not a yes or no", J("bad-ministageboot", {"do": "mini.stage", "core": "/tmp/core.bin", "sha256": "4" * 64, "commit": "ccfa9b7", "battery": "Jeff: full", "boot": "yes"}, freq_mhz="bench"), False),
        ("Mini: staging without the core's sha256", J("bad-ministage", {"do": "mini.stage", "core": "/tmp/core.bin", "commit": "ccfa9b7", "battery": "Jeff: full"}, freq_mhz="bench"), False),
        ("Mini: telemetry with an option", J("bad-minidiag", {"do": "mini.diag", "args": ["--raw"]}, freq_mhz="bench"), False),
        ("Mini: the system image's report, then back to the update core", J("ok-minisys", {"do": "mini.system", "ask": "id"}, {"do": "mini.system", "ask": "update"}, {"do": "mini.identify"}, freq_mhz="bench"), True),
        ("Mini: a word the system image does not know", J("bad-minisys", {"do": "mini.system", "ask": "erase"}, freq_mhz="bench"), False),
        ("Mini: ten minutes of watching the keys", J("ok-miniwatch", {"do": "mini.system", "ask": "watch", "seconds": 2400, "timeout": 2440}, freq_mhz="bench", minutes=45), True),
        ("Mini: a watch longer than its step's timeout", J("bad-miniwatch", {"do": "mini.system", "ask": "watch", "seconds": 600}, freq_mhz="bench"), False),
        ("Mini: the system image's screen", J("ok-minigrab", {"do": "mini.system", "ask": "id"}, {"do": "mini.system", "ask": "grab"}, freq_mhz="bench"), True),
        ("Mini: a screen grab with seconds", J("bad-minigrab", {"do": "mini.system", "ask": "grab", "seconds": 30}, freq_mhz="bench"), False),
        ("Mini: tune, read the level, run a RAM module", J("ok-minimod", {"do": "mini.system", "ask": "tune", "hz": 440850000}, {"do": "mini.system", "ask": "rx"}, {"do": "mini.system", "ask": "mod", "module": "/tmp/hello.m5u", "sha256": "5" * 64}, {"do": "mini.system", "ask": "mod", "module": "/tmp/hang.m5u", "sha256": "6" * 64, "expect": "hung"}, freq_mhz="bench"), True),
        ("Mini: a module without its sha256", J("bad-minimod", {"do": "mini.system", "ask": "mod", "module": "/tmp/hello.m5u"}, freq_mhz="bench"), False),
        ("Mini: keep SURF and RAGTIME as apps with data, list them, run one", J("ok-miniapps", {"do": "mini.system", "ask": "store", "slot": 1, "name": "SURF", "module": "/tmp/surf.m5u", "sha256": "5" * 64}, {"do": "mini.system", "ask": "store", "slot": 2, "name": "RAGTIME", "module": "/tmp/chat.m5u", "sha256": "6" * 64, "data": "/tmp/tts.bin", "data_sha256": "7" * 64}, {"do": "mini.system", "ask": "apps"}, {"do": "mini.system", "ask": "app", "slot": 1, "seconds": 60, "timeout": 100, "expect": "running"}, freq_mhz="bench"), True),
        ("Mini: an app in place 8, with a name too long", J("bad-miniapp8", {"do": "mini.system", "ask": "store", "slot": 8, "name": "ABCDEFGHIJK", "module": "/tmp/surf.m5u", "sha256": "5" * 64}, freq_mhz="bench"), False),
        ("Mini: data without its sha256", J("bad-miniappd", {"do": "mini.system", "ask": "store", "slot": 1, "name": "X", "module": "/tmp/surf.m5u", "sha256": "5" * 64, "data": "/tmp/tts.bin"}, freq_mhz="bench"), False),
        ("Mini: a module as C source", J("bad-minimodc", {"do": "mini.system", "ask": "mod", "module": "/tmp/hello.c", "sha256": "5" * 64}, freq_mhz="bench"), False),
        ("Mini: a tune outside the receiver", J("bad-minitune", {"do": "mini.system", "ask": "tune", "hz": 900000000}, freq_mhz="bench"), False),
        ("Mini: the level module in the background while the Pluto's ladder goes out on 440.850", J("ok-minilevels", {"do": "mini.system", "ask": "tune", "hz": 440850000}, {"do": "mini.system", "ask": "mod", "module": "/tmp/levels.m5u", "sha256": "5" * 64, "seconds": 150, "timeout": 180, "background": True}, {"do": "wait", "seconds": 10}, {"do": "pluto", "args": ["steps", wav, "--gains", "-70,-60,-50,-40"]}, freq_mhz=440.850), True),
        ("Mini: a report in the background", J("bad-minibg", {"do": "mini.system", "ask": "id", "background": True}, freq_mhz="bench"), False),
        ("Mini: a module that is to hang, in the background", J("bad-minibgh", {"do": "mini.system", "ask": "mod", "module": "/tmp/hang.m5u", "sha256": "6" * 64, "expect": "hung", "background": True}, freq_mhz="bench"), False),
        ("Mini: a step on the cable a background module holds", J("bad-minibgc", {"do": "mini.system", "ask": "mod", "module": "/tmp/levels.m5u", "sha256": "5" * 64, "background": True}, {"do": "mini.system", "ask": "rx"}, freq_mhz="bench"), False),
        ("Mini: stop the module that runs, then leave SURF running", J("ok-ministay", {"do": "mini.system", "ask": "stop"}, {"do": "mini.system", "ask": "mod", "module": "/tmp/surf.m5u", "sha256": "7" * 64, "seconds": 90, "timeout": 130, "expect": "running"}, freq_mhz="bench"), True),
        ("Mini: a module that is to stay, in the background", J("bad-ministaybg", {"do": "mini.system", "ask": "mod", "module": "/tmp/surf.m5u", "sha256": "7" * 64, "expect": "running", "background": True}, freq_mhz="bench"), False),
        ("Mini: a stop with a module file", J("bad-ministop", {"do": "mini.system", "ask": "stop", "module": "/tmp/surf.m5u", "sha256": "7" * 64}, freq_mhz="bench"), False),
        ("Mini: a module run longer than its step's timeout", J("bad-minimodt", {"do": "mini.system", "ask": "mod", "module": "/tmp/hello.m5u", "sha256": "5" * 64, "seconds": 300}, freq_mhz="bench"), False),
        ("RT-950 dump-only image upload, pinned", J("ok-rt950flash", {"do": "radio.identify", "radio": "rt950"}, {"do": "rt950.flash", "image": "ci-image/rt950-backup-only.BTF", "sha256": "0" * 64, "cable": "1a86:7523"}, freq_mhz="bench"), True),
        ("RT-950 battery check: listen read-only to SURF for 30 s", J("ok-rt950listen", {"do": "rt950.listen", "cable": "1a86:7523", "seconds": 30}, freq_mhz="bench"), True),
        ("RT-950 band steps over the cable while listening", J("ok-rt950keys", {"do": "rt950.keys", "cable": "1a86:7523", "keys": ["kN", "kN", "k1", "kS", "kR"], "gap_s": 6, "seconds": 60}, freq_mhz="bench"), True),
        ("RT-950 cable keys that spell something else", J("bad-rt950keys", {"do": "rt950.keys", "cable": "1a86:7523", "keys": ["PROGRAM"], "seconds": 30}, freq_mhz="bench"), False),
        ("RT-950 listen in the background while the Pluto's ladder goes out on 440.850", J("ok-rt950ladder", {"do": "rt950.listen", "cable": "1a86:7523", "seconds": 150, "background": True}, {"do": "pluto", "args": ["steps", wav, "--gains", "-70,-60,-50,-40"]}, freq_mhz=440.850), True),
        ("RT-950 listen for an hour", J("bad-rt950listen", {"do": "rt950.listen", "cable": "1a86:7523", "seconds": 3600}, freq_mhz="bench", minutes=65), False),
        ("RT-950 armed upload: waits for the side-key bootloader", J("ok-rt950arm", {"do": "radio.identify", "radio": "rt950"}, {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": "0" * 64, "cable": "1a86:7523", "args": ["--ptt"], "wait_s": 2400, "timeout": 2700}, freq_mhz="bench", minutes=50), True),
        ("RT-950 armed upload whose timeout ends inside the wait", J("bad-rt950arm", {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": "0" * 64, "cable": "1a86:7523", "args": ["--ptt"], "wait_s": 2400}, freq_mhz="bench", minutes=50), False),
        ("RT-950 armed upload without --ptt", J("bad-rt950armptt", {"do": "rt950.flash", "image": "ci-image/rt950-surf2.BTF", "sha256": "0" * 64, "cable": "1a86:7523", "wait_s": 600, "timeout": 1200}, freq_mhz="bench", minutes=25), False),
        ("RT-950 upload of a file outside rt950/", J("bad-rt950flash", {"do": "rt950.flash", "image": "../x.BTF", "sha256": "0" * 64, "cable": "1a86:7523"}, freq_mhz="bench"), False),
        ("RT-950 compare against a path", J("bad-rt950cmp", {"do": "rt950.compare", "backup": "../../etc"}, freq_mhz="bench"), False),
        ("RT-950 read with a /dev path for the cable", J("bad-rt950dev", {"do": "rt950.read", "cable": "/dev/ttyUSB1"}, freq_mhz="bench"), False),
        ("RT-950 with an option the reader doesn't have", J("bad-rt950opt", {"do": "rt950.read", "cable": "1a86:7523", "args": ["--write"]}, freq_mhz="bench"), False),
        ("SoapyFang in the background", J("bad-soapybg", {"do": "sim.soapyfang", "args": ["--minutes", "30", "--image", img_plain, "--syms", wav], "background": True}, freq_mhz="bench", minutes=35), False),
    ]


def inbox_samples():
    """(name, job, should_pass) for the inbox's own rules (the runner's checks come after)"""
    J = lambda jid, *steps, **kw: dict(dict(id=jid, who="selftest", freq_mhz=440.850, minutes=10), steps=list(steps), **kw)
    return [
        ("Pluto send of a pushed WAV", J("in-ok", {"do": "pluto", "args": ["send", "job:x.wav", "--gain", "-60"]}), True),
        ("SoapyFang with a pushed UV-21 image", J("in-soapy", {"do": "sim.soapyfang", "args": ["--minutes", "30", "--image", "job:port.bin", "--syms", "job:port.syms"]}, freq_mhz="bench", minutes=35), True),
        ("SoapyFang with the pushed RT-950 SURF image", J("in-soapy950", {"do": "sim.soapyfang", "args": ["--radio", "rt950", "--minutes", "30", "--image", "job:rt950-surf2.bin", "--syms", "job:rt950-surf2.syms"]}, freq_mhz="bench", minutes=35), True),
        ("UV-21 Pro register sweep from a branch's module", J("in-uv21mod", {"do": "uv21.mod", "args": ["regsweep", "SW_REG=0x1F", "SW_VALS=0x1657,0xC65A"]}, freq_mhz="bench", sources_commit="519e64f"), True),
        ("UV-380 M17 from a branch's module, Pluto capture in the run folder", J("in-m17", {"do": "pluto", "args": ["rx", "run:m.cf32", "--hz", "441900000"], "background": True}, {"do": "uv380.m17", "args": ["bert"]}, freq_mhz=441.850, sources_commit="519e64f"), True),
        ("an OTA flash", J("in-flash", {"do": "k6.update", "image": "job:k.bin", "sha256": "0" * 64, "commit": "8a78fb5"}), False),
        ("a Pluto flash", J("in-plutoflash", {"do": "pluto.flash", "args": ["job:r.itb", "run:bk"]}), False),
        ("the K-plug cable map", J("in-ident", {"do": "serial.identify", "args": ["--save"]}, freq_mhz="bench"), True),
        ("an RT-950 stock backup read", J("in-rt950", {"do": "serial.list"}, {"do": "rt950.read", "cable": "1a86:7523"}, freq_mhz="bench"), True),
        ("a Mini flash", J("in-miniflash", {"do": "mini.flash", "kind": "n39", "image": "images/mini-native-n39.ufw", "sha256": MINI_N39_SHA256, "battery": "full"}, freq_mhz="bench"), False),
        ("a Mini trial staged from a pushed core", J("in-ministage", {"do": "mini.stage", "core": "job:core.bin", "sha256": "4" * 64, "commit": "ccfa9b7", "battery": "Jeff: full"}, freq_mhz="bench"), True),
        ("a Mini telemetry read and update-mode ping", J("in-minidiag", {"do": "mini.diag", "continue_on_error": True}, {"do": "mini.identify"}, freq_mhz="bench"), True),
        ("a Mini system image's report", J("in-minisys", {"do": "mini.system", "ask": "id"}, freq_mhz="bench"), True),
        ("an ESP32 board's identify and backup", J("in-esp32", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.backup", "usb": "1a86:55d3"}, freq_mhz="bench", minutes=40), True),
        ("an ESP32 board's flash of a pushed image", J("in-esp32flash", {"do": "esp32.identify", "usb": "1a86:55d3"}, {"do": "esp32.flash", "usb": "1a86:55d3", "image": "job:pigalarm.bin", "sha256": "5" * 64}, freq_mhz="bench"), True),
        ("a Mini system image's screen", J("in-minigrab", {"do": "mini.system", "ask": "grab"}, freq_mhz="bench"), True),
        ("a Mini RAM module, pushed built", J("in-minimod", {"do": "mini.system", "ask": "mod", "module": "job:hello.m5u", "sha256": "5" * 64}, freq_mhz="bench"), True),
        ("an RT-950 upload", J("in-rt950flash", {"do": "rt950.flash", "image": "ci-image/x.BTF", "sha256": "0" * 64, "cable": "1a86:7523"}, freq_mhz="bench"), False),
        ("a Pluto RAM boot of a pushed FIT", J("in-ramboot", {"do": "pluto.fw", "args": ["ramboot", "job:r.itb"]}), True),
        ("a K6 module as C source", J("in-c", {"do": "k6.upload", "module": "job:m.c"}), False),
        ("a hamlet path", J("in-path", {"do": "pluto", "args": ["send", "/home/baitisj/blowfang-work/x.wav"]}), False),
        ("a name climbing out", J("in-dots", {"do": "pluto", "args": ["send", "job:../x.wav"]}), False),
        ("its own checkout", J("in-co", {"do": "wait", "seconds": 1}, checkout="/home/baitisj/blowfang"), False),
    ]


def inbox_setup(say):
    """warnings only (the network is not the rules): can this machine fetch and push the inbox?"""
    ib = bi.Inbox()
    say(True, f"inbox {'on' if ib.enabled() else 'OFF'}, self-update {'on' if ib.autoupdate() else 'OFF'};"
        f" installed commit {bi.installed_commit(bi._br()) or 'unknown'}")
    if not ib.enabled():
        return
    url = ib.url()
    try:
        r = bi.git("ls-remote", url, "refs/heads/" + bi.BRANCH, check=False, timeout=60)
        say((r.returncode == 0 and bool(r.stdout.strip())) or None,
            f"inbox branch {bi.BRANCH} at {url}" + ("" if r.returncode == 0 and r.stdout.strip() else ": not readable"))
        src = ["--git-dir", ib.gd()] if os.path.isdir(ib.gd()) else ["-C", default_checkout()]
        ref = "refs/heads/main" if os.path.isdir(ib.gd()) else "HEAD"
        r = bi.git(*src, "push", "--dry-run", "--quiet", url, f"{ref}:refs/heads/{bi.BRANCH}-authcheck",
                   check=False, timeout=60)
        say(r.returncode == 0 or None, "inbox push (dry run)" + ("" if r.returncode == 0 else
            ": " + r.stderr.decode(errors="replace").strip()[-160:] + " (results can't come back)"))
    except (OSError, subprocess.TimeoutExpired) as e:
        say(None, f"inbox: {e}")


def selftest_checkout():
    """the sample jobs' checkout when none is given: the inbox's worktree of the installed runner's
    own commit, whose files the samples name (2026-11-30: ~/blowfang sat on an old branch without
    radios/uv21/mod/sottorx.c, and the selftest failed on main's own samples), else ~/blowfang"""
    c = bi.installed_commit(sys.modules[__name__]) if bi else None
    p = os.path.join(work(), "worktrees", f"inbox-{c[:12]}") if c else None
    return p if p and os.path.isdir(p) else default_checkout()


def cmd_selftest(a):
    import tempfile
    bad = 0
    say = lambda ok, s: print(("ok    " if ok is True else "FAIL  " if ok is False else "warn  ") + s)
    key = read_key()
    say(key is not None or None, f"module key {key_path()}" + ("" if key else " missing: K6 flash/upload jobs refuse"))
    co = os.path.realpath(a.checkout or selftest_checkout())
    say(True, f"sample jobs against {co}")
    stage = os.path.join(work(), "runs", "queue", ".selftest")
    shutil.rmtree(stage, ignore_errors=True)
    os.makedirs(stage)
    k = key or b"0123456789abcdef"
    if key is None:
        os.environ["BLOWFANG_KEY"] = os.path.join(stage, "k")
        open(os.environ["BLOWFANG_KEY"], "w").write(k.hex() + "\n")
    SELFTEST_NO_RESIDENTS.append(True)
    try:
        for name, job, want in sample_jobs(stage, co, k):
            probs = check_job(job)
            ok = (not probs) == want
            bad += not ok
            say(ok, f"{'runs' if want else 'refused'}: {name}" + ("" if ok else f"  -> got {probs or 'no problems'}"))
    finally:
        SELFTEST_NO_RESIDENTS.clear()
    shutil.rmtree(stage, ignore_errors=True)
    if key is None:
        os.environ.pop("BLOWFANG_KEY")
    if bi:
        for name, job, want in inbox_samples():
            probs = bi.remote_rules(job, job["id"])
            ok = (not probs) == want
            bad += not ok
            say(ok, f"inbox {'takes' if want else 'refuses'}: {name}" + ("" if ok else f"  -> got {probs or 'no problems'}"))
        inbox_setup(say)
    else:
        say(None, "bench_inbox.py is not beside the runner: no inbox, no self-update")
    for radio in CABLE_ENV:
        try:
            say(True, f"{CABLE_NAME[radio]} {radio_cable(radio)}"
                + (f" ({os.path.basename(cable_map()[radio]['link'])})" if radio in cable_map() else ""))
        except Refused as e:
            say(None, str(e))
    try:
        say(True, f"IC-7100 via rigctld: {kb.rig_hz(kb.rigctl())} Hz, RF power {rig_power(kb.rigctl()):.2f}")
    except (OSError, ValueError, SystemExit, subprocess.CalledProcessError) as e:
        say(None, f"rigctld: {e}")
    say(os.path.exists(os.path.join(aura_dir(), "tools", "flash.py")) or None, f"Aura flash.py in {aura_dir()} (k6.update)")
    say(os.path.exists(os.path.join(HERE, "k6-reset-trigger.sh")) or None, "k6-reset-trigger.sh beside the runner (k6.update)")
    et = esptool_found()
    say(bool(et) or None, f"esptool for the esp32.* steps: {et or 'not yet (the first esp32 step makes venvs/esp)'}")
    say(hasattr(kb, "GUARD_HZ") or False, "k6_bench.py beside the runner has channel claims")
    env = {"PATH": os.environ.get("PATH", "")}
    module_tools(env)
    cc = [shutil.which(t, path=env["PATH"]) for t in ("clang", "ld.lld", "llvm-objcopy", "llvm-nm")]
    say(all(cc) or False, "module compiler for uv380.send / uv380.m17: " + (cc[0] if all(cc) else
        "clang, ld.lld, llvm-objcopy or llvm-nm missing (PATH, $K6_ATFE, or BLOWFANG_WORK/toolchains/ATfE-*/bin)"))
    bad += not all(cc)
    say(kb.lock_free() or None, "PTT lock free")
    so = kb.serial_owner()
    say(True, "K6 cable reader: " + (f"{so['who']} (pid {so['pid']})" if so else "none"))
    print("PASS" if not bad else f"FAIL ({bad})")
    return 1 if bad else 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for n, fn in (("submit", cmd_submit), ("check", cmd_check)):
        p = sub.add_parser(n)
        p.add_argument("job")
        p.set_defaults(fn=fn)
    s = sub.add_parser("status")
    s.add_argument("--last", type=int, default=10)
    s.set_defaults(fn=cmd_status)
    s = sub.add_parser("show")
    s.add_argument("id")
    s.add_argument("--lines", type=int, default=40)
    s.set_defaults(fn=cmd_show)
    c = sub.add_parser("cancel")
    c.add_argument("id")
    c.add_argument("--by", default="?")
    c.set_defaults(fn=cmd_cancel)
    for n, fn in (("pause", cmd_pause), ("hold-ic7100", cmd_hold)):
        p = sub.add_parser(n)
        p.add_argument("why", nargs="*")
        p.set_defaults(fn=fn)
    sub.add_parser("resume").set_defaults(fn=cmd_resume)
    sub.add_parser("free-ic7100").set_defaults(fn=cmd_free)
    s = sub.add_parser("serve")
    s.add_argument("--every", type=float, default=5.0, help="queue check, s (5)")
    s.set_defaults(fn=cmd_serve)
    s = sub.add_parser("selftest")
    s.add_argument("--checkout", help="a checkout for the sample jobs (default: the inbox worktree of"
                   " the installed runner's commit, else ~/blowfang)")
    s.set_defaults(fn=cmd_selftest)
    s = sub.add_parser("install")
    s.add_argument("--unit", action="store_true")
    s.set_defaults(fn=cmd_install)
    for n in ("inbox", "autoupdate"):
        s = sub.add_parser(n, help=f"{n} on|off")
        s.add_argument("onoff", choices=("on", "off"))
        s.set_defaults(fn=cmd_switch)
    sub.add_parser("rollback").set_defaults(fn=cmd_rollback)
    s = sub.add_parser("saver", help="the Mini's idle screensaver: its state; off switches it off")
    s.add_argument("off", nargs="?", choices=("off",))
    s.set_defaults(fn=cmd_saver)
    s = sub.add_parser("rt950-listen", help="(the background rt950.listen's child)")
    s.add_argument("port")
    s.add_argument("seconds", type=float)
    s.add_argument("out")
    s.set_defaults(fn=cmd_rt950_listen)
    a = ap.parse_args(argv)
    return a.fn(a)


if bi:
    bi.bind(sys.modules.get(__name__))

if __name__ == "__main__":
    sys.exit(main())
