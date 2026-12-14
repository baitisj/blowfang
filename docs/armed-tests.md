# Armed tests: one press, and it goes

Jeff, 2026-12-14: *"It still seems like it's consistently a challenge for our little projects to
ARM so that, with little delay, [Jeff] can press a button and see things go. Needs to be a
consistent design paradigm."*

Every hands-on bench test is armed the same way. The radio's module takes the screen and waits.
The bench job waits on the radio's go. Jeff does one thing: he presses one key on the radio. The
test starts within seconds, and the thread reports the times the runner saw, not guesses.

What went wrong before, and what now prevents it:

| What happened | What now prevents it |
|---|---|
| The FSTV module never cleared the screen, so Jeff saw the image's own `HOLD MENU` and held MENU. The launcher then stopped the module (12-14). | `arm_go` draws the whole screen before its ready line, and draws it again every 5 s. The Mini's go key is UP. MENU is never a go key. |
| A start time was quoted from a guess, and a video started before Jeff was told. | The runner stamps the module's `ARM ready` and `ARM go` lines in UTC in `arm.json`, and the inbox pushes them within seconds. `check_job` refuses a Pluto send placed before the go. |
| Timed `TALK NOW` windows ran out, and short listen windows expired (12-09, 11-23). | There is no timed window. The light flashes and the module waits for a key, up to 30 minutes, then sends nothing. `arm_ask` covers steps in the middle of a test. |
| Jeff pressed a radio key and then had to type "go" in the chat. | The key press on the radio is the go. DTMF "1" on the bench channel also works. With the cable out, the radio sends a Morse cue that the Pluto hears. |

## On the radio: `c/common/arm.h`

Each radio has a thin adapter, and a module includes that adapter:

| Radio | Adapter | Go key | Light | Cue transmitter |
|---|---|---|---|---|
| K6 | `c/k6/mod/arm_k6.h` | any key (`key_poll` can't tell keys apart) | backlight held on (level 10), green LED flashing (level 7) | `tx_on`: the K6's low power on its own frequency (level 3) |
| UV-5R Mini | `radios/uv5rmini/mod/arm_mini.h` | UP. EXIT says no | backlight (PB7) flashing | `tx_on` at pa 1 (level 3) |

The UV-21, UV-380 and RT-950 adapters come next. Each needs the same six calls (see the
header).

```c
#include "mini_mod.h"
#include "arm_mini.h"
...
arm_t a;
arm_cfg_t c = {"FSTV", 0, 440850000u, 1, 0, 1, 1};  /* name, wait_s, hz, dtmf, clear_dbm, cue, cable_out */
arm_init(&a, api);
if (arm_go(&a, &c) == ARM_NO) return -3;           /* nothing of the test has run */
/* ... the test ... */
arm_ask(&a, &c, "PLUG CABLE", "THEN");             /* the end of a cable-out test: its last lines reach the runner */
```

`arm_go` does this, in order:

1. With `clear_dbm` set (a K6 module sent over the air), it waits for the upload's carrier to go
   (`ARMING / CHANNEL / BUSY`).
2. It draws `NAME / ARMED / PRESS UP / OR DTMF 1`, or with `cable_out`,
   `NAME / ARMED / PULL CABLE / THEN UP`. Then it says `ARM ready name=NAME go=UP dtmf=1 cue=1 wait_s=1800`.
3. It flashes the light and waits for the go key to be pressed and let go. A key that is already
   down when the module arms must be let go first. DTMF `dtmf` heard for 30 ms also counts, and
   the tone detector's registers are put back afterwards. EXIT, the cable's stop, MENU held (the
   Mini's launcher) or `wait_s` with no go makes it say `ARM no via=cancel|stop|timeout`. The
   screen then shows `NO GO / NOTHING / SENT`.
4. On the go it says `ARM go via=key|dtmf s=SECONDS-ARMED`. With `cue`, it waits for the channel
   to be clear for 1 s, plus 1.5 s more. Then it sends AG7EW in Morse (about 2.5 s), which is the
   test's first ident too, and says `ARM cue rc=0`. The cue never keys over a busy channel: after
   30 s busy it says `rc=-9`.

The K6's `c/k6/mod/keygo.c` and the Mini's `radios/uv5rmini/mod/armgo.c` are go modules for jobs
whose test runs from the bench rather than from a module. Each one arms, returns on the go, and
the job goes on. `keygo` keeps its `keygo armed` and `keygo go` lines. `-D KEYGO_CUE=1` and
`-D ARMGO_CUE=1` add the cue.

## The job: the `arm` step

`{"do": "arm", "file": F, "seconds": S, "until": "go"|"ready", "ready_s": R}` reads the module's
lines in the run folder's `F`. That is `k6mod.log` for `mod.run` on the K6, `k6.log` for a
logger, and `mini-system.out` for a Mini module. The step needs `ARM ready` within `R` s (300 at
most) and the go within `S` s (2400 at most). `ARM no`, or no go in time, fails the step, so the
sends after it never run. `arm.json` in the run folder keeps `armed_utc`, `go_utc`, `via` and the
next step's start (`next`, `go_to_next_s`). The times are the radio tool's own clock on the
line (`k6mod.log`, `mini-system.out`), not when the runner read it: in the hands-free shape the go
comes during the Pluto step, seconds before the next `arm` step reads it (`seen_utc`).

There are three shapes:

**Cable in** (the runner reads the radio's lines):

```json
{"do": "mini.system", "ask": "mod", "module": "job:test.m5u", "sha256": "...", "seconds": 2000, "timeout": 2030, "background": true},
{"do": "arm", "file": "mini-system.out", "seconds": 1800},
{"do": "pluto", "args": ["send", "job:clip.wav", "--hz", "440850000", "--gain", "-40"]}
```

**Cable out** (mic, speaker, range). The module is built with `cue` and `cable_out`. `arm` stops
at the ready line, while the cable is still in. `pluto cue` then listens for the radio's cue and
starts the sender when it hears it. The runner takes the cue's time from the Pluto's line as the
go:

```json
{"do": "arm", "file": "mini-system.out", "until": "ready"},
{"do": "pluto", "args": ["cue", "job:clip.wav", "--hz", "440850000", "--listen-hz", "440850000", "--wait-s", "1700", "--rx-gain", "30"]}
```

**Hands-free check** (no Jeff). The Pluto sends the go. `tools/bench_arm.py dtmf go.wav` writes
DTMF "1". The step that sends it is marked `"go": true`. Any other Pluto send before the go is
refused (`check_armed_order`):

```json
{"do": "arm", "file": "mini-system.out", "until": "ready"},
{"do": "pluto", "go": true, "args": ["send", "job:go.wav", "--hz", "440850000", "--gain", "-40"]},
{"do": "arm", "file": "mini-system.out", "seconds": 120}
```

## Telling Jeff

The inbox pushes `arm.json` (as `result.json`'s `"arm"`) within 5 s of each change.
`tools/bench_inbox.py arm ID --wait 15` waits for the next phase and prints it with LA time:

```
fstv-1: running, FSTV armed
  armed  8:20:05 AM PT (16:20:05Z): go = key UP or DTMF 1
```

1. Ask only once `arm` says **armed**. Then quote that time, the screen as it reads, and the one
   key: *"8:20 AM PT: armed. The Mini shows FSTV / ARMED / PULL CABLE / THEN UP. Pull the
   cable, then press UP."*
2. After the go, quote `go` and `next` from the same command. Never quote a start time that
   `arm.json` doesn't have.
3. Don't hold the bench for Jeff while he's away (12-08). Build, sign and stage everything, then
   submit the armed job when he says he's at the bench, or in his free hours. A 30-minute wait
   that ends with nothing sent is the normal way for a missed arm to end.
4. Before asking, check the rest: the battery, the bench channel claimed, the logger, and the
   Pluto's stub. The ask is the last step, with nothing left to prepare.
