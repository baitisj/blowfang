#!/usr/bin/env bash
# Run earshot's receiver UI (github.com/baitisj/earshot, GPL-3) on hamlet with the Pluto, by hand,
# for listening and IQ recording (Jeff, 2026-12-26). Receive only: nothing here transmits or
# writes the Pluto's flash.
#
#   bash tools/pluto_earshot.sh [--center MHZ] [--gain DB] [--no-update]   start, stay in the foreground
#   bash tools/pluto_earshot.sh stop                                       clean up after a lost terminal
#
# Start pauses the bench runner (and waits for a running job to finish), updates and builds
# earshot in ~/projects/earshot-audio, loads earshot's channelizer into the Pluto's PL with
# pluto_fw.py fpga (pinned files only), then runs earshot's supervisor and engine. The UI is at
# http://127.0.0.1:8810/ (from another machine: ssh -L 8810:127.0.0.1:8810 to this host).
# Ctrl-C stops them, lets the supervisor put the receiver back, reboots the Pluto to the stock PL
# (pluto_fw.py reboot, which also quiets it and parks the RX LO), and resumes the runner.
#
# IQ: click a signal, then "Download IQ snapshot" in the tuning panel: up to the last 30 s of that
# 100 kS/s slice as a SigMF tar (ci16_le). Keep captures out of Git (earshot's AGENTS.md).
#
# Environment: EARSHOT_DIR (default ~/projects/earshot-audio), BLOWFANG_WORK (~/blowfang-work),
# PLUTO_HOST (192.168.2.1), FREQ_PPM (16, the Pluto's measured reading error).
# SPDX-License-Identifier: MIT
set -euo pipefail

EARSHOT=${EARSHOT_DIR:-$HOME/projects/earshot-audio}
WORK=${BLOWFANG_WORK:-$HOME/blowfang-work}
HOST=${PLUTO_HOST:-192.168.2.1}
PPM=${FREQ_PPM:-16}
RUNNER=$WORK/bin/bench_runner.py
RUN=${XDG_RUNTIME_DIR:-/tmp}/earshot-ui
STATE=$HOME/.local/state/earshot
STAMP=$(date -u +%Y%m%dT%H%M%SZ)
LOGS=$WORK/logs/earshot-$STAMP
PORT=8810
export K6_BENCH_AS=earshot

say() { printf '%s  %s\n' "$(date +%H:%M:%S)" "$*"; }
die() { say "ERROR: $*" >&2; exit 1; }

# pluto_fw.py and pluto_bench.py come from blowfang (the checkout, or the runner's own copies)
PFW=
for d in \
    "${BLOWFANG_TOOLS:-}" \
    "$HOME/blowfang/tools" \
    "$WORK/bin" \
    "$(cd "$(dirname "$0")" && pwd)"; do
  if [ -n "$d" ] && [ -f "$d/pluto_fw.py" ]; then PFW=$d/pluto_fw.py; break; fi
done
[ -n "$PFW" ] || die "no pluto_fw.py (looked in ~/blowfang/tools and $WORK/bin)"

runner() { [ -f "$RUNNER" ] && python3 "$RUNNER" "$@"; }

stop_all() {
  trap - INT TERM EXIT
  say "stopping earshot"
  if [ -f "$RUN/engine.pid" ]; then kill "$(cat "$RUN/engine.pid")" 2>/dev/null || true; fi
  if [ -f "$RUN/supervisor.pid" ]; then
    sp=$(cat "$RUN/supervisor.pid")
    kill -TERM "$sp" 2>/dev/null || true
    say "waiting for the supervisor to put the receiver back (up to 150 s)"
    for _ in $(seq 1 150); do kill -0 "$sp" 2>/dev/null || break; sleep 1; done
    kill -KILL "$sp" 2>/dev/null || true
  fi
  rm -f "$RUN/engine.pid" "$RUN/supervisor.pid"
  say "rebooting the Pluto to its stock PL (about a minute)"
  python3 "$PFW" --as earshot reboot || say "WARNING: Pluto reboot failed; run: python3 $PFW reboot"
  runner resume || say "WARNING: could not resume the bench runner; run: python3 $RUNNER resume"
  say "done; bench runner resumed"
}
job_running() { runner status --last 1 | grep '^running' | grep -qv 'nothing$'; }

if [ "${1:-}" = stop ]; then
  mkdir -p "$RUN"
  stop_all
  exit 0
fi

CENTER_MHZ=153.6
GAIN=40
UPDATE=1
while [ $# -gt 0 ]; do
  case $1 in
    --center) CENTER_MHZ=$2; shift 2 ;;
    --gain) GAIN=$2; shift 2 ;;
    --no-update) UPDATE=0; shift ;;
    -h|--help) sed -n '2,22p' "$0"; exit 0 ;;
    *) die "unknown option $1 (try --help)" ;;
  esac
done
CENTER_HZ=$(python3 -c "import sys; print(round(float(sys.argv[1]) * 1e6))" "$CENTER_MHZ")
python3 -c "import sys; f = int(sys.argv[1]); sys.exit(0 if 70e6 <= f <= 6e9 else 1)" "$CENTER_HZ" \
  || die "--center $CENTER_MHZ MHz is outside the Pluto's 70-6000 MHz"

[ -d "$EARSHOT/.git" ] || die "no earshot checkout at $EARSHOT (set EARSHOT_DIR)"
if curl -fs -o /dev/null "http://127.0.0.1:$PORT/api/status"; then
  die "something already answers on 127.0.0.1:$PORT (earshot still running? bash $0 stop)"
fi
mkdir -p "$RUN" "$STATE" "$LOGS"

# 1. the bench runner: no new job, and let a running one finish
if [ -f "$RUNNER" ]; then
  runner pause "earshot UI by hand ($STAMP)"
  # until the Pluto is ours, any exit (a failed build, Ctrl-C) just resumes the runner
  trap 'exit 130' INT TERM
  trap 'runner resume > /dev/null || true' EXIT
  while job_running; do
    say "a bench job is running; waiting for it to finish"
    runner status --last 1 | grep '^running' || true
    sleep 15
  done
else
  say "no bench runner at $RUNNER; going on"
fi

# 2. update and build earshot (engine, supervisor, web)
cd "$EARSHOT"
if [ "$UPDATE" = 1 ]; then
  if [ -z "$(git status --porcelain --untracked-files=no)" ]; then
    say "updating earshot to origin/main"
    git fetch -q origin main
    git checkout -q main
    git merge -q --ff-only origin/main || say "WARNING: main has local commits; building it as it is"
  else
    say "WARNING: $EARSHOT has local changes; building it as it is"
  fi
fi
say "earshot at $(git log --oneline -1)"
if [ ! -d engine/.native/lib ]; then
  say "building earshot's pinned codecs (first time only)"
  sh engine/scripts/bootstrap-codecs.sh > "$LOGS/codecs.log" 2>&1 || die "codec build failed: $LOGS/codecs.log"
fi
say "building the engine and supervisor (cargo)"
(cd engine && cargo build --release --locked) > "$LOGS/build-engine.log" 2>&1 \
  || die "engine build failed: $LOGS/build-engine.log"
(cd supervisor && cargo build --release --locked) > "$LOGS/build-supervisor.log" 2>&1 \
  || die "supervisor build failed: $LOGS/build-supervisor.log"
say "building the web UI (npm)"
(
  cd web
  if [ ! -d node_modules ] || [ package-lock.json -nt node_modules ]; then npm ci; fi
  npm run build
) > "$LOGS/build-web.log" 2>&1 || die "web build failed: $LOGS/build-web.log"

# 3. earshot's pinned channelizer files, found by sha256 (the earlier bench jobs left copies)
find_pinned() {   # NAME SHA256
  local f
  while IFS= read -r f; do
    if [ "$(sha256sum "$f" | cut -d' ' -f1)" = "$2" ]; then echo "$f"; return 0; fi
  done < <(find "$WORK" "$HOME/.cache/amateur-radio-fpga" "$EARSHOT" -type f -name "$1" 2>/dev/null)
  return 1
}
BIT=$(find_pinned system_top.bit.bin 23632b191f56efce8593764c0f8a6858cd273208f30a7dd344888e978b54e7c9) \
  || die "earshot bitstream pluto_chan-8cea8ae not found under $WORK or ~/.cache/amateur-radio-fpga"
CHANCTL=$(find_pinned chanctl 06b725538ed9df147fe4fd7dbd6df8cb6857871544258de310828422845a60e5) \
  || die "pinned chanctl not found under $WORK or ~/.cache/amateur-radio-fpga"
PRODUCER=$(find_pinned pluto-fpga-source c462e7586d0a197005feb213125e93efc41f57259125c240a177d5ca50b56429) \
  || die "pinned pluto-fpga-source not found under $WORK or ~/.cache/amateur-radio-fpga"

# earshot's scripts call sshpass; without it, give ssh the password the way pluto_fw.py does
if ! command -v sshpass > /dev/null; then
  mkdir -p "$RUN/bin"
  printf '#!/bin/sh\necho "$SSHPASS"\n' > "$RUN/bin/askpass"
  printf '#!/bin/sh\n[ "$1" = -e ] && shift\nSSH_ASKPASS=%s SSH_ASKPASS_REQUIRE=force DISPLAY=${DISPLAY:-:0} exec setsid -w "$@" < /dev/null\n' \
    "$RUN/bin/askpass" > "$RUN/bin/sshpass"
  chmod 700 "$RUN/bin/askpass" "$RUN/bin/sshpass"
  export PATH=$RUN/bin:$PATH
fi

# From here on, Ctrl-C or any failure cleans up and resumes the runner.
trap 'stop_all; exit 130' INT TERM
trap stop_all EXIT

# 4. the channelizer into the PL (needs the v0.39+dma boot image that's in the Pluto's flash)
say "loading earshot's channelizer into the Pluto"
PLUTO_HOST=$HOST python3 "$PFW" --as earshot fpga "$BIT" "$CHANCTL" \
  "$EARSHOT/fpga/sw/ensure_pluto_fpga.sh" "$EARSHOT/fpga/sw/pluto_runtime_load.sh" \
  > "$LOGS/fpga.log" 2>&1 || { cat "$LOGS/fpga.log"; die "channelizer load failed"; }
tail -n 2 "$LOGS/fpga.log"

# 5. supervisor (runs the producer on the Pluto) and engine (UI and IQ) with timestamped logs
# the loggers ignore Ctrl-C so the supervisor can still write while it puts the receiver back
stamp() { while IFS= read -r l; do printf '%s %s\n' "$(date -u +%H:%M:%S.%3N)" "$l"; done; }
rm -f "$RUN/receiver.json" "$RUN/receiver.control.json"
say "starting the supervisor: LO $CENTER_MHZ MHz, gain $GAIN dB"
"$EARSHOT/supervisor/target/release/radio-supervisor" \
  --host "$HOST" \
  --binary "$PRODUCER" \
  --center "$CENTER_HZ" \
  --gain "$GAIN" \
  --status-file "$RUN/receiver.json" \
  --engine "127.0.0.1:$PORT" \
  > >(trap "" INT; stamp > "$LOGS/supervisor.log") 2>&1 &
echo $! > "$RUN/supervisor.pid"
say "starting the engine on 127.0.0.1:$PORT"
(
  cd "$EARSHOT/engine"
  exec ./target/release/radio-engine serve \
    --port "$PORT" \
    --ingest-port 8811 \
    --source "tcp:$HOST:9010" \
    --receiver-status "$RUN/receiver.json" \
    --max-decoders 8 \
    --web-dir "$EARSHOT/web/dist" \
    --freq-correction-ppm "$PPM" \
    --vocoder mbelib \
    --state-dir "$STATE"
) > >(trap "" INT; stamp > "$LOGS/engine.log") 2>&1 &
echo $! > "$RUN/engine.pid"

for _ in $(seq 1 60); do
  curl -fs -o /dev/null "http://127.0.0.1:$PORT/api/status" && break
  kill -0 "$(cat "$RUN/engine.pid")" 2>/dev/null || { tail -n 20 "$LOGS/engine.log"; die "engine exited"; }
  sleep 1
done
curl -fs -o /dev/null "http://127.0.0.1:$PORT/api/status" || die "engine did not answer in 60 s"

cat <<EOF

  earshot is up: http://127.0.0.1:$PORT/
  From another machine: ssh -L $PORT:127.0.0.1:$PORT <this host>, then open that URL.
  Window: $CENTER_MHZ MHz +-10 MHz, gain $GAIN dB. Retune with "Spectrum window" or by typing a frequency.
  IQ: click a signal, then "Download IQ snapshot" (last <=30 s, 100 kS/s SigMF, ci16_le).
  Logs: $LOGS
  Ctrl-C here to stop: the Pluto goes back to stock and the bench runner resumes.

EOF

# stay up while both run; either one ending ends the session (and stop_all cleans up)
while kill -0 "$(cat "$RUN/engine.pid")" 2>/dev/null && kill -0 "$(cat "$RUN/supervisor.pid")" 2>/dev/null; do
  sleep 2
done
say "the engine or supervisor exited; see $LOGS"
