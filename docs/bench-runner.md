# The hamlet bench runner

`tools/bench_runner.py` is one long-lived service on hamlet that runs the threads' staged bench
jobs (flashes, module uploads, Pluto and IC-7100 sends, loggers) one at a time, under Jeff's bench
rules, checked in code. Jeff approves it once; after that a thread's hamlet session only drops a
job in the queue, and no thread needs Jeff's typed go for each flash or key-up (Jeff, 2026-11-17).

Why: every thread's hamlet session is a fresh Claude Code session in auto mode, and auto mode
won't let a session flash or key a radio until Jeff has typed an OK in that thread. The runner
is a systemd user service like the CW ID keeper (`k6-idkeeper`), not a Claude session: it never
sleeps, survives reboots (linger is on), and refuses anything outside the rules below.

## Start it (once)

From a checkout of this branch (or main once merged), on hamlet:

    python3 tools/bench_runner.py install --unit          # bin/bench_runner.py, bin/k6_bench.py, the unit
    ~/blowfang-work/bin/bench_runner.py selftest          # must end PASS
    systemctl --user daemon-reload
    systemctl --user enable --now blowfang-bench-runner

`selftest` runs 33 sample jobs through the checks (10 that must pass, 23 that must be refused),
then reports this machine's setup: the module key, the K6 cable by its by-id name, rigctld and the
IC-7100's power, Aura's flash.py, the PTT lock and the cable's reader. Setup problems are warnings
(the steps that need the missing piece refuse); a wrong check is a FAIL. So is a missing module
compiler: `uv380.send`, `uv380.m17`, `uv380.ysf` and `uv380.voice` build their module from the checkout at send time, and the
service's PATH has no clang, so the runner puts `$K6_ATFE`, else the newest
`BLOWFANG_WORK/toolchains/ATfE-*/bin`, on the steps' PATH (as `tools/uv380_dfu.py` does).

Stop it any time: `systemctl --user stop blowfang-bench-runner` (the running step gets SIGTERM:
the keying tools unkey on it, and the job is marked cancelled). Reinstall after a merge with the
same `install` line from the new checkout, then `systemctl --user restart blowfang-bench-runner`.

## For threads: submit a job

Stage everything first (images, bundle, modules, WAVs under `~/blowfang-work`, a clean worktree
under `~/blowfang-work/worktrees`), then, from the thread's hamlet session:

    ~/blowfang-work/bin/bench_runner.py check  ~/blowfang-work/runs/NAME/job.json    # the checks only
    ~/blowfang-work/bin/bench_runner.py submit ~/blowfang-work/runs/NAME/job.json
    ~/blowfang-work/bin/bench_runner.py status
    ~/blowfang-work/bin/bench_runner.py show JOB-ID          # result.json and the log's tail

Results land in `~/blowfang-work/runs/queue/JOB-ID/` (`runner.log`: every command and its output
with UTC times; `result.json`: each step's rc and times; loggers' files). The runner's own log is
`~/blowfang-work/logs/bench-runner.txt`. A job is checked at `submit`, again when it starts, and
each step's files again right before the step.

A job (JSON):

```json
{
 "id": "fsk24-flash-8a78fb5",
 "who": "fsk24",
 "freq_mhz": 440.850,
 "minutes": 20,
 "checkout": "/home/baitisj/blowfang-work/worktrees/main",
 "take_serial": true,
 "steps": [
  {"do": "k6.install", "bundle": "/home/baitisj/blowfang-work/runs/fsk24-flash/bundle",
   "manifest_sha256": "…", "commit": "8a78fb5", "args": ["--no-backup", "--verify"]},
  {"do": "logger", "seconds": 1800, "file": "k6.log"},
  {"do": "wait", "pattern": "K6 (BOOT|CFG)", "seconds": 120},
  {"do": "pluto", "args": ["send", "/home/baitisj/blowfang-work/runs/fsk24-flash/wake.wav", "--gain", "-30"]}
 ]
}
```

| field | |
|---|---|
| `id` | lower case, digits, `.` `_` `-`, unique |
| `who` | the thread, one word: the k6_bench claim's name and `K6_BENCH_AS` for every step |
| `freq_mhz` | the channel the runner claims for the job (default 440.850), or `"bench"` for all of it. Every transmit step must stay within 100 kHz of it |
| `minutes` | the claim and the job's time limit (1-240) |
| `checkout` | a clean worktree under `~/blowfang-work/worktrees`, or `~/blowfang`; the tools run from it |
| `wait_bench_min` | how long the job may wait for its channel (60) before it fails |
| `borrow` | radios in service (`mini.resident`, `k6.resident`) this job may use although another project keeps them: `["uv5rmini"]`, `["k6"]`; the runner puts the resident back after the job |
| `not_before` | UTC, `2026-11-17T10:00:00Z`: don't start earlier |
| `repeat` | `{"every_min": 45, "until": "2026-11-17T18:00:00Z"}`: queue itself again (within 24 h) |
| `take_serial` | a cable step may ask the serial-hold logger to let go of its cable (else it refuses); a logger on the other radio's cable keeps reading |
| `ic7100_power_max` | the IC-7100 RF power the job accepts (0 default, 0.5 at most) |

Steps (`timeout` and `continue_on_error` on any of them):

| `do` | runs | checks |
|---|---|---|
| `k6.install` | `k6_install.py --port CABLE --key-file KEY install BUNDLE [--no-backup] [--verify]` | manifest sha256, every file against the manifest, image unkeyed or keyed with our key, commit = manifest build, not never-flash; an update only (no `--fresh`, no `--yes`); from the inbox only a CI artifact's zip ("A K6 flash from the inbox") |
| `k6.flash` | `k6_install.py … flash IMAGE` (the cable session; keys it with our key) | sha256, our key or the placeholder, commit |
| `k6.update` | `k6_update.py IMAGE --port CABLE --aura … --trigger "sh bin/k6-reset-trigger.sh" --window 0.6` | the image itself keyed with our key (no placeholder), sha256, commit; IC-7100 rules (the reset packet) |
| `k6.upload` | `k6_upload.py MODULE --key-file KEY ARGS` | `--freq` in the claim, `--pluto-gain` ≤ -30, no `--key-file` from the job; IC-7100 rules (it sets the rig's mode and records its audio) |
| `mod.run` | a RAM module on any radio, over its own cable, the same way (Jeff 11-30: "parity with all our radio targets"): `{"do": "mod.run", "radio": R, "args": [NAME, NAME=number...], "seconds": S}`, NAME the module's source in that radio's folder of the job's sources or checkout, built and signed by the runner. `k6`: `k6_install.py --port CABLE --key-file KEY run c/k6/mod/NAME.c [-D …] --log RUNDIR/k6mod.log --seconds S`: the image's cable session (protocol 2, images from 2026-11-30) checks the chunks as over the air and runs the module in the arena; the tool then only reads (that wire is the PTT line) until `K6 MOD ret=`. `uv21`: `python3 -m modem.uv21mod run CABLE radios/uv21/mod/NAME.c [-D …]` (as `uv21.mod`). `uv380`: `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/NAME.c --key-file KEY` over OpenRTX's USB serial. `rt950`: refused, no module loader in its image yet. Over the air: `k6.upload` on the K6, `mod.air` on the UV-21 (cable-out tests: the speaker, the mic) | radio one of those; NAME a plain name whose source exists; -D settings (as `uv21.mod`'s, 16 at most) only on `k6` and `uv21`; `seconds` 1 up to the radio's cap (K6 600, with 180 the default; UV-21 180, UV-380 200; a foreground K6 step over 180 needs a `timeout` 30 s longer); on the UV-380 only a module that never keys (the `uv380.rx` plans' modules and bootinfo; its sends go through the `uv380.*` steps and their power checks); `"background": true` for any K6 or UV-380 module (their transmit gates hold) and the UV-21's receive-only ones (`sottorx`, and `rssimon`: the level on one frequency every 100 ms); the K6 and UV-21 runs hold their cable (`take_serial` frees it from a logger); on the K6, `"install": N` (a module slot, 0-8 or 16-31; never in the background) adds `--install N`: the module goes into that library slot over the cable session and nothing runs, so it is a row of the radio's MENU list (Jeff 2026-12-15; over the air, `k6.upload --install`, the radio in EXPLORE never hears it). N is the slot, not the MENU's row (slot 18 is `MODULES 15/28` when every module slot is full; docs/k6-modules.md, "What the slots really hold"). With it goes `"replaces": "NAME"`, what the slot holds now: the module's name exactly as the MENU shows it, or `empty`, `unnamed` or `bad` (adds `--replaces=NAME`). `k6_install.py` reads and lists all 32 slots first, and if N holds anything else, or the step doesn't say, the step fails with nothing written and the log says what is there (Jeff 2026-12-27: a load should know without asking). To look without installing, run `"args": ["libls"]`. An install is refused at submit when the checkout's `k6_install.py` is older than that check (2026-12-28); on the K6, `"quiet_on": REGEX` (1-60 characters, not with `install`) adds `--quiet-on REGEX`: once a line of the running module matches, `k6_install.py` writes `PIG QUIET` on the cable, a byte every 50 ms (USART1 holds one byte; back to back they overrun), every 2 s (5 times at most) until the module says `... serial`, never after its return. `c/k6/mod/pigalarm.c` silences a latched alarm on it (Jeff 2026-12-18: "a serial message"; PTT, the same wire, never does). Each byte is low at most 0.09 ms, and the core counts PTT only after about 50 ms low, so it can't key the radio |
| `mod.air` | the same module as audio for the radio's own receiver, for a speaker or mic test with the cable out (Jeff 11-30): `{"do": "mod.air", "radio": "uv21", "args": [NAME, NAME=number...]}` runs `python3 -m modem.uv21mod air radios/uv21/mod/NAME.c [-D …] --key-file KEY -o RUNDIR/mod-air.wav`: the signed image as the K6's 0xAB chunks in XL packets at D/2400, for the port's sotto receiver (armed by `uv21.sotto` with SECONDS 0, or SURF's long 0). It never transmits: a later `pluto send` step of `run:mod-air.wav` (or that path) sends it, with that step's checks | radio `uv21` only (the K6: `k6.upload`; the UV-380: `uv380.air`); NAME and -D as `mod.run`; no `seconds`; never in the background; the checkout's `modem/uv21mod.py` must have `air` |
| `pluto` | `pluto_bench.py --as WHO ARGS`; with `"background": true` an `rx` runs beside the next steps (to hear a UV-380 send) | `send` / `steps` / `fsk24` / `parrot` / `cw` (a keyed carrier for a BFO receiver, its text must carry AG7EW): `--hz` in the claim, every gain ≤ -30 dB; `parrot` (tools/pluto_parrot.py: each YSF or M17 sotto message heard goes back in the same mode) names its `--hz`, runs `--minutes` ≤ 25, no `--save`; `rx` anywhere; `tnc` (tools/pluto_minilink.py: the Pluto as the far end's KISS modem on the K6 and Mini's data link, for a `tnc.plain` of its own) gives `--kiss-port` and `--cmd-port` once each in the bench's ranges (8110-8199, 8310-8399), runs `--minutes` ≤ 25, `--out` a plain `NAME.json` (it lands in the run folder), no `--rf-off` or `--rate`; `relay` (docs/pigfsk.md: a WAV at each of `--gains=` on `--hz` while the Pluto's RX hears `--rx-hz`, a cross-band repeater's output) claims the whole bench (`freq_mhz` `"bench"`), names `--hz` and `--rx-hz`, 1-24 gains, `--decode pigfsk:fast|slow|slower`, `--out` a plain `NAME.json`, no `--rf-off` or `--rate`, and its sends must fit 180 s each and the step; `pigcap` (docs/pigfsk.md: the 16-FSK at a ladder of levels into the K6's chirpcap built with `CAP_HZ`, on the standing 2 m channel) claims the whole bench there; only `rx` and `tnc` may run in the background; checkout has the keeper fix |
| `pluto.fw` | `pluto_fw.py --as WHO ARGS`: the Pluto's boot image and earshot's channelizer (doctor, info, backup, ramboot, fpga, psd, riq, reboot; see the tool's docstring) | args[0] one of those; every image, script and producer it puts on the Pluto is pinned by sha256 in pluto_fw.py; receive only |
| `pluto.flash` | `pluto_fw.py --as WHO flash IMAGE.itb BACKUPDIR`: a pinned FIT into the firmware partition, read back and compared | exactly two args; local submit only, never the inbox |
| `pluto.ble` | `pluto_ble.py --as WHO rx OUT.json --addr ADDRESS [--channel 37\|38\|39] [--seconds S] [--gain DB] [--by-data]`: the Pluto reads Bluetooth LE advertising at 4 MS/s and writes one advertiser's carrier error, deviation and level (and with `--by-data` the same for each advertising data it sent: a radio that steps a setting says its value there). Receive only; with `"background": true` it runs beside the next steps (a `wait` must cover its seconds: a capture still running at the job's end is stopped and writes nothing) | `--addr` one of our own radios (`PLUTO_BLE_ADDRS`: the Mini's Bluetooth module); OUT a `NAME.json` in the job's run folder (`run:NAME.json`); `--seconds` 1 to 300; no other option, so no `--keep` (a raw capture holds the neighbours' advertising, and the JSON names nobody but the asked address) |
| `ble.kiss` | `bench_ble.py link OUT.json [--addr ADDRESS] [--frames N] [--every S] [--text "PING %02d"] [--expect "E:PING %02d"] [--after S] [--seconds S] [--scan S] [--first-scan S] [--start-file NAME --start-pattern REGEX [--start-wait S]]`: hamlet's own Bluetooth adapter as the central of one of our BLE-KISS radios (the Mini's `mod/ble.c`). It has BlueZ forget the radio, scans for its address, connects, turns notifications on, writes N numbered KISS data frames S seconds apart and writes down every notification until each expected answer is back or `--after` seconds have passed behind the last frame; a lost link is taken up again; at the end, whatever happened, it disconnects and has BlueZ forget the radio. It exits 0 only when every frame was written and every expected answer came back, and OUT.json has what was sent, every notification, the KISS frames, the links and drops, `"pass"` and `"why"`. With `--start-file` (a file in the run folder, such as `mini-system.out`) and `--start-pattern` it scans only once the radio's module has said that line, so with `"background": true` it can be armed before the `mini.system` step that loads the module; a later `wait` for `"pass": true` in OUT.json then makes the job fail unless the answers came. The runner runs it with `~/blowfang-work/venvs/ble/bin/python` (the one with bleak) when that exists. `python3 radios/uv5rmini/tools/mini_link_job.py write` writes the whole K6, Mini and Bluetooth link test as one job around this step. `--service nus` (2026-12-15) makes hamlet the ESP32-P4 PigAlarm instead: the central of the Mini's Nordic UART Service (pigalarm's `mini/pignus.c`, address `C2:46:4E:55:53:02`), each frame a text line written with its newline in 20-byte pieces as the P4 writes it, and `--expect` looked for in the lines that come back (`--text "ALERT TEMP=1.%02d THRESH=2.00" --expect "TX OK q=%02d"`: the relay's word that its over went out) | `--addr` one of our own radios (`PLUTO_BLE_ADDRS`), and the tool masks every other address in what it logs, the adapter's own included; `--service` `kiss` (default) or `nus`; the radio sends what it is written on 440.850, so the job must claim that channel (`freq_mhz` 440.850, not `"bench"`); OUT a `NAME.json` in the run folder; `--frames` 1 to 20, `--every` 5 to 120 s, `--seconds` up to 900; `--text` and `--expect` plain text of 40 characters at most with one `%d` place; `--start-file` a plain name in the run folder; a foreground step's `timeout` must cover `--seconds`, `--start-wait` and 30 s; a background one is waited for at the job's end, never left running |
| `ble.kbd` | `bench_kbd.py standin OUT.json --log NAME [--text "AG7EW 73" \| --keys "hi{ENTER}{WAIT5}{UP}"] [--seconds S] [--start-pattern REGEX] [--start-wait S]`: hamlet's own Bluetooth adapter as a stand-in BLE keyboard for one of our radios' keyboard host (the Mini's `mod/bt/bt_kbd.c`, `ble.c -D BT_KBD`). Once the radio's module scans (`kbd st=1` in NAME, default pattern) it advertises as a keyboard over BlueZ's D-Bus (HID service, look 0x03C1, discoverable), answers the pairing with the passkey the radio says on its line (`kbd st=4 ... passkey NNNNNN`, as a person reads it off the screen; the agent is KeyboardOnly), types the text and Caps Lock twice once the radio has notifications on, and waits for the radio's `kbd typed` line. `--keys` takes the place of `--text` for an application module (the chat module's Enter and gear keys): printable characters, `{ENTER}` `{ESC}` `{BS}` `{TAB}` `{DEL}` `{HOME}` `{END}` `{PGUP}` `{PGDN}` `{UP}` `{DOWN}` `{LEFT}` `{RIGHT}`, `{WAITn}` for a pause of n seconds (1-60), `{{` for a brace; the check is on its printable part, the only part the radio's line keeps. It exits 0 only when the passkey was given, the text typed, and the radio's line ends with it; OUT.json has the steps, the radio's light writes, `"pass"` and `"why"`. At the end, whatever happened, it takes its advertisement, application and agent away and has BlueZ forget the radio. Run with the Bluetooth venv's Python (dbus-fast comes with bleak) | only our own radios get an answer from its agent (`bench_ble.OURS`), and it masks every other address in what it logs, the adapter's own included; Bluetooth only, nothing on 70 cm, so no channel claim; OUT a `NAME.json` and `--log` a plain name in the run folder; `--text` up to 32 printable characters; `--keys` instead of `--text`, up to 200 characters as written (96 keys, 1-32 printable); `--seconds` up to 900; a foreground step's `timeout` must cover `--seconds`, `--start-wait` and 30 s; a background one is waited for at the job's end |
| `ble.bms` | `bench_bms.py read OUT.json --name NAME [--scan S] [--listen S] [--reads N] [--every S]`: hamlet's own Bluetooth adapter reads one of Jeff's own batteries' BMS (PigAlarm's battery alarm). It scans up to `--scan` seconds (default 30) for the battery by its advertised name, connects, writes down its advertising, every service and characteristic with its properties, reads every readable characteristic, turns on every notification and listens `--listen` seconds (default 5) writing nothing. When the battery has the JBD service (FF00 with FF01/FF02, or FF06 with FF07/FF08) it asks for the basic information (`DD A5 03 00 FF FD 77`) `--reads` times `--every` seconds apart (default 3, 5 s), then the cell voltages (0x04) and the hardware name (0x05), and decodes them (state of charge, voltage, current, remaining and full Ah, cycles, protection flags, MOSFETs, temperatures). A battery with Eco-Worthy's newer BMC service instead (0001 with 0002 write / 0003 notify, advertising as `ECOxxxx`) gets that protocol's read requests (`AA cmd 00 sum`): handshake, model, firmware and pack once, battery (0x21) and status (0x20) `--reads` times, cells (0x22) once. It exits 0 when the GATT table was read and, with a JBD service, a state of charge came back; OUT.json has `adv`, `gatt`, `reads`, `notifications`, `jbd` or `eco` (raw hex kept), `soc`, `pass` and `why`. At the end BlueZ forgets the battery. Run with the Bluetooth venv's Python (bleak) | `--name` one of Jeff's own batteries (`BLE_BMS_NAMES`: `BATT_29C3`, `BATT_46B0`, labels for addresses kept as sha256 in `bench_bms.ADDR_SHA256`, since these batteries advertise their BMS model); read only: the JBD and Eco-Worthy read requests (`READS`, `ECO_READS`) are the only bytes it writes, never a write, MOSFET or factory command; only the maker's prefix of the battery's address is kept, every other address masked, other advertisers only counted; a phone with the battery's app open holds its one link (the battery is then not found); Bluetooth only, nothing on the air, so no channel claim; OUT a `NAME.json` in the run folder; a foreground step's `timeout` (default 300) must cover the scan, the listen, the reads and 60 s |
| `bt.hf` | `bench_hfp.py headset OUT.json --log NAME [--seconds S] [--start-pattern REGEX] [--start-wait S]`: hamlet's own Bluetooth adapter as a stand-in Hands-Free headset for one of our radios' Audio Gateway host (the Mini's `mod/hshost.c` with `mod/bt/hfp_ag.c`). Once the radio's module looks for a headset (`hag st=00000001` in NAME, default pattern) it registers a NoInputNoOutput agent over BlueZ's D-Bus, finds the radio by classic discovery, opens RFCOMM to its Audio Gateway (channel 2) with security asked, which pairs them (Just Works), runs HFP's service level connection (`AT+BRSF`, `AT+CIND=?`, `AT+CIND?`, `AT+CMER`), sends `AT+BVRA=1`, takes the voice link the radio opens on an SCO socket, writes two tones with a gap (1 kHz 3 s, silence 3 s, 400 Hz 3 s, 8 kHz samples; the adapter codes CVSD), then `AT+BVRA=0`. It exits 0 only when every AT command got OK, the voice link came up, and the radio's lines show `hs ev ready`, `hs ev talk`, about 8000 samples a second with loud seconds and a quiet one (`hs pcm ...`) and `hs ev stop`; OUT.json has the steps, the AT answers, the voice link's numbers, `"pass"` and `"why"`. At the end BlueZ forgets the radio. Run with the Bluetooth venv's Python (dbus-fast) | only our own radios get an answer from its agent (`bench_ble.OURS`), every other address masked; the adapter is never powered or reconfigured, pairable only for the job if it was off; Bluetooth only, nothing on 70 cm, so no channel claim; OUT a `NAME.json` and `--log` a plain name in the run folder; `--seconds` up to 900; a foreground step's `timeout` must cover `--seconds`, `--start-wait` and 30 s; a background one is waited for at the job's end |
| `tnc.serve` | `bench_tnc.py serve --radio ble --kiss-port P --cmd-port Q --seconds S [--leave-after S] [--over-s S] [--out NAME.json] [--addr ADDRESS] [--start-file NAME --start-pattern REGEX [--start-wait S]]`: one of our BLE-KISS radios (the Mini's `mod/ble.c -D BLE_LINK`) as the KISS modem on two TCP ports that Ragtime wants: KISS data frames of up to 40 bytes on P go to the radio, which sends each as a link packet on 440.850 (five an over), and what the radio hears comes back; the modem's command lines on Q (`OK` to `MYCALL`, `CHAT`, `LISTEN`, `BWnnnn`, `MODES`, `WRONG` to the rest, and `PTT ON`, `PTT OFF` as the radio keys and finishes). The ports open at once and what a program hands over waits; with `--start-file` and `--start-pattern` the radio is scanned for only once its module has said that line. It ends after `--seconds`, or with `--leave-after` that long after the last program has left with nothing waiting; it then disconnects, has BlueZ forget the radio and writes its counts to `--out`. Logs give sizes, never a frame's bytes. Run with the Bluetooth venv's Python, as `ble.kiss` | `--kiss-port` 8110 to 8199 and `--cmd-port` 8310 to 8399, both given: the bench's own ports on 127.0.0.1, never Ragtime's defaults 8100 and 8300 (Jeff's own Ragtime and its modem may be there); `--seconds` given, up to 3600; `--addr` one of our own radios; `--out` and `--start-file` plain names in the run folder; no `--bind`, no `--radio pair`; the job must claim 440.850; a foreground step's `timeout` must cover `--seconds`, `--start-wait` and 30 s; a background one is waited for at the job's end |
| `tnc.plain` | `bench_tnc.py plain OUT.json --kiss-port P --cmd-port Q --seconds S [--send BYTES,BYTES...] [--frame 40] [--every S] [--first-wait S] [--expect N] [--after-heard N] [--first N] [--connect-s S] [--call AG7EW]`: a stand-in for Ragtime's side of a `tnc.serve`: Ragtime's opening lines on the command port, then test frames of the given sizes cut into KISS frames the way Ragtime's plain KISS cuts them (two bytes of number, index and count, then the piece), all written at once. It puts together what it hears, and a test frame carries its own CRC, so a far end's `tnc.plain` counts whole frames without being told what to expect. It exits 0 when the modem's answers were a plain KISS modem's, `PTT OFF` came behind what it sent, and `--expect` whole frames were heard; OUT.json has what was sent (sizes, pieces), what was heard, the `PTT` lines with their times, `"pass"` and `"why"`. With `--after-heard N` it is an answering end: it sends only once N whole frames have come in, numbered from `--first`, and fails with "nothing sent" when they never do. `python3 tools/bench_tnc.py job` writes the whole test (a K6 listening, `tnc.serve`, `tnc.plain`, the Mini's module) as one job, and `job --far pluto` the two-way one (a `pluto tnc` and a second `tnc.plain` as the far end, no K6) | the same ports as `tnc.serve`, both given, and `--seconds` up to 1800; `--call` AG7EW only (a test frame names its sender and goes out on the air); `--send` up to 8 frames of 20 to 255 bytes, each 15 pieces at most; `--frame` 24 to 40; `--after-heard` up to 20, `--first` 1 to 80; OUT a `NAME.json` in the run folder; the job must claim 440.850; a foreground step's `timeout` must cover `--seconds` and 30 s |
| `ic7100` | `k6_bench.py --as WHO send WAV --freq HZ` / `id` / `stop` | `--freq` required for send and in the claim, no `--no-id`; IC-7100 rules |
| `ic7100.tune` | rigctl `F HZ`, `M PKTFM 12000`, `L RFPOWER 0`, read back | 70 cm in the claim; not while held |
| `ic7100.power0` | rigctl `L RFPOWER 0`, read back | |
| `ic7100.af` | rigctl `L AF LEVEL`, read back: the IC-7100's speaker as a sound source at the bench (it plays what it receives); `"level": "restore"` puts back what the job's first `ic7100.af` found, and the job's end does that anyway, even after a failed step | level 0..0.3; not while held |
| `ic7100.tot` | rigctld's raw `w` (on its socket, :4532) CI-V `1A 05 0013` (Set mode, Function > Time-Out Timer): read it, set `"minutes"` (0 = OFF, 3, 5, 10, 20 or 30), read it back; `"minutes": "read"` only reads. Never keys, touches no other setting (no power or frequency rules, any band) | minutes one of those; not while held |
| `ic7100.rec` | `timeout -s INT SECONDS parec --device=<the IC-7100 USB codec> --rate=16000 --channels=1 --file-format=wav RUN/FILE`: the IC-7100's receive audio to a WAV in the run folder, which stays on hamlet (somebody's voice may be in it; `decode` `wavstats` reduces it to levels). Never keys and sends the radio nothing (no rigctld, no CI-V), so it may run while Jeff has the radio (Jeff, 2026-12-25: "Go ahead and use the icom 7100 for the next test") | `"seconds"` 1..1800, `"file"` a plain NAME.wav, `"no_operator": true` (a take where someone talks or keys by hand uses `voice.take`); no args; may run in the background |
| `voice.take` | `python3 tools/bench_voicetake.py RUN/FILE --seconds S --idle-s I --cw-hz HZ --cw-gain DB --as WHO`: a take where the operator talks or keys by hand (Jeff, 2026-12-25: "start with a 30 second recording ring buffer, with state triggering on a statistically significant increase in signal level over a rolling five second interval. At state transition to 'test recording,' a CW ident is sent by the receiving station to confirm start of recording"). ARMED: the IC-7100's receive audio goes through a 30 s ring; a rise over the rolling 5 s baseline's median by max(6 dB, 5 x its spread) for 0.5 s starts TEST RECORDING, and the ring goes into the WAV first. At the operator's first pause the Pluto sends AG7EW in CW (his choice on the card). DONE after `idle_s` with no signal, or at `seconds`. RUN/FILE's .json beside it: the states' times, the baseline, the ident's result and the stretches of signal. Receive only on the IC-7100 (no rigctld, no CI-V) | `"seconds"` 1..1800 (armed included), `"file"` a plain NAME.wav, `"idle_s"` 10..600 (60), `"cw_hz"` and `"cw_gain"` (-10): the ident, checked as the same `pluto cw` step would be; `"module_ready"` (a regex, required): the radio's line in `"module_log"` (`k6mod.log`) that its module runs. The take is ARMED (`arm.json`, which the inbox pushes at once) only once that line shows within `"ready_s"` (10..600, 90), and it stops with a reason when `"module_exit"` (`K6 MOD ret=`) shows after it. On 2026-12-25 a take sat armed while its module had never loaded; no args; never in the background |
| `logger` | `k6_bench.py serial-hold WHO -- timeout -s INT SECONDS python3 -m modem.k6_harness listen --k6 CABLE --log RUNDIR/FILE`, in the background; the K6's cable, or the UV-21's with `"radio": "uv21"` | ≤ 6 h; one serial-hold reader at a time, on either cable |
| `logger.stop` | `k6_bench.py serial-release WHO` | |
| `wait` | `seconds`, or until `pattern` (regex) shows in the run folder's `file` (default k6.log) | ≤ 1 h |
| `arm` | the runner itself (docs/armed-tests.md): the armed module's `ARM ready` line (c/common/arm.h) in the run folder's `file` (default k6.log; a Mini module's is `mini-system.out`) within `ready_s`, then its `ARM go` within `seconds`. `arm.json` in the run folder keeps the times the runner saw them, the go's way (key, DTMF, or the cue a later `pluto cue` heard) and when the next step started; the inbox pushes it within seconds, and `bench_inbox.py arm ID` prints it in LA time. `"until": "ready"` stops at the ready line (a test with its cable out, a `pluto cue` next). `ARM no` or no go in time fails the step, so nothing after it is sent | `seconds` 10..2400 (default 2400), `ready_s` 10..300, `until` ready or go; in a job with an `arm` step that waits for the go, no Pluto send may come before it unless it is the go itself (`"go": true`) or a `cue` |
| `uv380.flash` | `uv380_dfu.py flash DEV IMAGE --sha256 … --radio-tool …` | sha256, commit |
| `uv380.cmd` | `uv380_i2sprobe.py cmd DEV ARGS… tune listen`: the UV-380's bench settings over USB, e.g. `["listen 0", "power 0", "zero 2"]` | only `tune`, `listen [0\|1]`, `power 0`, `zero 1\|2`, `phy fsk\|rng\|m17\|ysf\|dmr` (PAGER's sub-mode: in M17 and YSF the image listens for sotto, milestone 5), `emph 0\|1`, `trim N` (±8000), `gain N` (-12..15), `freq 441850\|440850` (in the claim); nothing that writes memory or registers; every setting read back after |
| `uv380.send` | `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/txreq.c` (the checkout's own module, signed by the runner): one send of the stored message as PTT sends it, ident first | no args; right before, the radio itself must read `pwr=0` and a `freq=` of its two channels inside the claim (an image without `freq=`, from before the 441.850 move, is refused) |
| `uv380.m17` | `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/c6m17tx_PLAN.c` (the checkout's own module, signed by the runner): one M17 transmission through the C6000's physical layer mode, tx_tone's Morse ident first (docs/uv380-m17-scope.md) | args: one plan, `bert`, `sms` or `voice`; the same read-back as `uv380.send` (`pwr=0`, a `freq=` of its two channels inside the claim) |
| `uv380.ysf` | `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/c6ysftx_PLAN.c` (the checkout's own module, signed by the runner): one YSF (C4FM, Yaesu framing) transmission through the C6000's physical layer mode, tx_tone's Morse ident first (docs/uv380-ysf.md). `echo` = c6ysftx_echo.c, the FTM parrot: it listens on the radio's FM tap for up to 15 min and sends each C4FM call it hears back as it came (up to 3 calls, about 2.5 s each; its lines give counts and the caller's callsign, never voice); give the step `"timeout": 1000` | args: one plan, `dn`, `data` or `echo`; the same read-back as `uv380.send` (`pwr=0`, a `freq=` of its two channels inside the claim) |
| `uv380.voice` | `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/MODULE` (the checkout's own module, signed by the runner): DMR voice bursts over the C6000's voice port (docs/uv380-c6000-modem.md, "Voice bursts (V0-V2)"). `check` = c6vcheck.c and `dry` = c6dvtx.c never key; `pn`, `live`, `msg` = c6dvtx_pn/live/msg.c send one voice call, tx_tone's Morse ident first | args: one plan, `check`, `dry`, `pn`, `live` or `msg`; the same read-back as `uv380.send` (`pwr=0`, a `freq=` of its two channels inside the claim), for every plan |
| `uv380.rx` | `uv380_i2sprobe.py mod DEV firmware/uv380-openrtx/mod/MODULE` (the checkout's own module, signed by the runner): a receive-only module (docs/uv380-m17-rx.md). `tap` = c6fmtap.c (the C6000's 8 kHz FM tap as audio lines, 0x34 stepped), `tap1c` = c6fmtap_1c.c (0x34 held at 0x1C, 150 s), `phy` = c6phyrx.c (the chip's own 4FSK demodulator's windows), `m17` = c6m17rx.c (M17 decoded on the radio from the tap: LSF callsigns, SMS, stream frames, BERT errors, 150 s), `m17tap` = c6m17rx_tap.c (the same plus the tap's audio lines), `scan` = atscan.c (an RSSI sweep: the AT1846S's receive frequency stepped across 400-480 MHz and put back; never sets its tx bit), `dmr` = c6dmrrx_long.c (the C6000 as a DMR receiver for 60 s: `b` lines with each burst's sync, data type and payload, for `tools/uv380_dmrburst.py rx`; the K6's DMR stream, docs/k6-c4fm.md); none keys. `"background": true` lets a Pluto `send` come while it listens; the job waits for it before it ends. Its lines go to the run folder's `uv380.log` | args: one plan, `tap`, `tap1c`, `phy`, `m17`, `m17tap`, `scan`, `ysf`, `ysftap`, `dmr`, `m17sotto` or `ysfsotto` |
| `kplug.read` | `bench_kplug.py read --port CABLE --out RUNDIR --private ~/blowfang-work/private/kplug/ID ARGS`: a read-only clone of a stock Baofeng on the UV-21's cable (`"radio": "k6"`: the K6's) that speaks the UV-17 Pro family's programming protocol (UV-21 Pro, UV-17 Pro, UV-5RM, ...): the ident handshake, the F / M / SEND replies, the codeplug as CHIRP reads it, and any `--extra` 64-byte blocks. It sends only the handshake and `R` reads, never a write. It listens first and refuses if it hears the K6's report lines. The codeplug (`clone.img`, CHIRP opens it) holds the channel list, so it stays in the private folder on hamlet; the run folder gets `ident.json`, `summary.json` (channel counts per band, region hashes, strings) and the regions outside the channel memories | only `--ident normal\|color\|gmrs5rh\|f8hppro`, `--model` (CHIRP's tag), `--extra 0xADDR[:0xEND]` (0x40-aligned, ≤ 512 blocks), `--listen-s` ≤ 10; never in the background; the cable's serial-hold logger must let go first (`take_serial`) |
| `kdh.identify` | `uv21_kdh.py identify --port CABLE --out RUNDIR --radio RADIO --state ~/blowfang-work/state/identity.json ARGS`: asks the radio on the cable who it is, before any flash (Jeff, 2026-12-07). It listens first and sends nothing to a line that is talking; on a quiet line it sends `?` and `T` (our images answer with a banner naming the radio, `blowfang uv32 …`), then the stock CPS ident and `M` (a stock radio answers with its model). Nothing is written to the radio's memory. `identity-RADIO.json` in the run folder says whether it was confirmed, how, and on which port; exit 0 only when it was (radios/uv32/README.md, "The radio says who it is before a flash") | only `--listen-s` ≤ 10; never in the background; the cable's logger must let go first |
| `radio.identify` | `bench_identify.py RADIO --port PORT --out RUNDIR`: the radio named answers on the port its flash step uses, before any flash ("Identify before flash" below). `k6`: a `K6 ` line, the K6's cable opened read only (`O_RDONLY`: nothing reaches it); `uv21`: its banner or its answer to `um ?` (`um abi=2 room=3000 ...`), asked after 2 s of listening, so a K6 heard first is never written to; `uv380`: the probe image's `bootinfo` (`uv380_dfu.py info`, read only: an STM32F405 with 1 MB flash); `rt950`: SURF2's `diag ... chip 0\|1` line heard read only, else the stock firmware's CPS handshake naming the RT-950. A line naming another radio fails it at once. `identify-RADIO.json` in the run folder says how, with what it heard; exit 0 only when that radio answered | `"radio"`: `k6`, `uv21`, `uv380` or `rt950` (the UV-32 uses `kdh.identify`, the Mini its own steps); `"seconds"` 2..120 to listen; `"recovery": "why"` (uv21, uv380 only) for an image that no longer answers: the KDH bootloader's ACK (after command 42 for `"wait_boot_s"` 5..120) or TYT's DFU device stands in, and the record says recovery; `"cable"` (rt950 only) as for `rt950.listen`; no args; never in the background; on the K6's cable its logger must let go first (`take_serial`) |
| `kdh.probe` | `uv21_kdh.py probe --port CABLE --out RUNDIR ARGS`: the UV-21 Pro's KDH bootloader handshake, nothing else (with `--wait-boot-s S` the tool sends command 42 every 50 ms until someone switches the radio off and on, which puts it in flash mode with no keys; proven on the UV-21 Pro). Nothing is erased or written. `probe.json` says whether it answered | only `--listen-s` ≤ 10, `--wait-boot-s` ≤ 200; never in the background; the cable's logger must let go first |
| `kdh.dump` | `uv21_kdh.py dump --port CABLE --out RUNDIR --private ~/blowfang-work/private/uv21/ID ARGS`: captures what the one-page dumper (`radios/uv21/dumper`) sends: a taste of the SPI flash first (`T`: JEDEC ID and 256 bytes per SPI mode; no chip answering ends the step with exit 4), then passes asked for with `D` until enough complete ones agree. The MCU flash, unique ID and SPI flash stay in the private folder; the run folder gets `summary.json` (sizes, hashes, agreement, the JEDEC ID) | only `--passes 1\|2\|3`, `--timeout-s` 60..3000; never in the background |
| `kdh.console` | `uv21_kdh.py console --port CABLE --out RUNDIR ARGS`: reads the UV-21's cable for `--seconds` into `console.txt`, after sending `--send` (the bring-up image's commands that change nothing; its default is `i`). With `--send ""` it sends nothing, and only then may it run in the background, so a later Pluto step can send while it reads what the image says (SURF's `wake 440.8500 ...` on a CW wake); the job keeps the cable until it ends | `--send` 0-8 of `?irlp`, `--seconds` up to its cap, `--listen-s`, `--baud`; `"background": true` only with `--send ""` |
| `serial.list` | the runner itself: every USB serial tty (`ttyUSB*`, `ttyACM*`) with its USB ids, maker, product, by-id and by-path names, whether it shares its by-id name with another adapter, and the radio `cables.json` keys to it, into `ports.json` and the log. It opens no port. Serial numbers are masked (`<serial>`), since inbox results land on a public branch | no args; never in the background |
| `serial.identify` | the runner itself: which K-plug cable is on which radio ("The radios' cables" below). It listens to every `ttyUSB` port except the IC-7100's and any port a process has open, `seconds` long (25), opened read-only (`O_RDONLY`, so nothing reaches a radio), raw 115200 8N1: `K6 ` lines are the K6, an `alive` line (every 10 s) the UV-21; with the UV-21 heard and exactly one other PL2303, silent, that one is the K6. `--save` writes the answer to `~/blowfang-work/state/cables.json`; `identify.json` in the run folder has it either way, masked. A stock UV-5R Mini says nothing, so a job names its port: `--assign uv5rmini=BY-PATH-NAME` (the name `serial.list` shows), kept only if that port was listened to, heard silent and is no other radio's (a named port is never taken for the K6 by elimination). `--reassign` beside it lets the named port be the one `cables.json` gives the UV-21, when the Mini now sits on that cable: the UV-21's image says `alive` every 10 s, so that port heard silent has no UV-21 on it, and the UV-21's entry is dropped. The K6's port is never given away (the K6 is silent between events) | only `--save`, `--assign uv5rmini=PORT` and `--reassign`; `seconds` 5..60; never in the background |
| `decode` | a named decoder (`DECODERS` in bench_runner.py) over files in the job's folder and run folder, on hamlet, so a capture (audio, IQ, a tap log) is reduced to text there and never has to leave it (the inbox sends back small text files only). `uv380.tap`: `python3 tools/bench_decode.py uv380tap LOG OUT.wav` in the checkout (the UV-380 FM tap's log to an 8 kHz WAV; its length, lines lost and level in the log). `watermark`: in a sotto worktree, `make lib`, `make -C watermark/c full`, then `python3 watermark/ota.py read WAV LAYOUT --tracker c --json OUT` (the voice watermark's raw bit errors and time to ID per clip; numpy and scipy only). `afsk`: `python3 tools/bench_afsk.py IN.wav OUT.json` in the checkout (a Pluto `rx OUT.wav --wav-only --wav-rate 48000` capture's Bell 202 AFSK bursts: frames read, mark and space frequency and deviation, twist, bit clock lock and jitter, CTCSS; a line per burst in the log). `pigfsk`: `python3 tools/bench_pigfsk.py IN.wav OUT.json` in the checkout (a Pluto `rx OUT.wav --wav-only` capture's PigAlarm 16-FSK packets of every profile, the data tones' deviation, the CTCSS and the time on air; a line a packet in the log). `flac`: `python3 tools/bench_flac.py IN.wav OUT.flac` in the checkout (lossless, through ffmpeg or `flac`; the one audio the inbox sends back, so a take of our own transmissions can be heard off hamlet: Jeff, 2026-12-25, "I don't mind my voice out there") | `args`: the decoder's name, then its files in order: inputs as `job:NAME` / `run:NAME`, or `done:JOB/NAME` for a file in an earlier job's run folder (local: paths under `~/blowfang-work`), outputs a plain name in the run folder (`run:NAME`). A decoder from sotto needs `sotto_commit` (inbox: a commit on sotto's `main`, checked out under `worktrees/sotto-*` from a bare clone in `inbox/sotto.git`) or `sotto` (local: a worktree). Never in the background; no radio, no claim needed (`"freq_mhz": "bench"` is fine) |
| `rt950.info` | `radios/rt950/tools/rt950_backup.py info PORT ARGS`: the RT-950 Pro's CPS handshake on its programming cable, and its identity and model | `cable` (required): the cable's USB ids, such as `1a86:7523`, from `serial.list`; exactly one by-id port may have them, and the runner refuses the K6 cable (PL2303), the IC-7100, any ttyACM port (Pluto, UV-380) and any port a process has open (`RT950_CABLE` in the unit overrides the lookup). Only `--addr 2\|3`, `--timeout` 0.5-10; never in the background |
| `rt950.read` | `rt950_backup.py read PORT ~/blowfang-work/private/rt950/ID --summary RUNDIR -v ARGS`: the read-only backup (docs/rt950-backup.md). The tool has no write command and refuses CPS write opcodes; `--addr 2` checks the radio says `RT-950` first, `--addr 3` that it runs the dump-only image. The bytes (Radtel's data, the radio's calibration) stay in the private folder on hamlet; the run folder gets `manifest.json` (identity, each pass's sha256, and the sha256 of each CPS region, calibration included) and `SHA256SUMS` | `cable` as for `rt950.info`; only `--addr 2\|3`, `--passes 1\|2\|3\|4` (1: one pass, for the dump image's 4 MB read at ~95 min a pass: run two jobs and compare their manifests), `--block 16\|32\|64\|128`, `--timeout` 0.5-10, `--cps-regions`; never in the background. Use `"freq_mhz": "bench"` |
| `rt950.compare` | `rt950_backup.py compare STAGE_A ~/blowfang-work/private/rt950/BACKUP/cps64k.bin --json RUNDIR/compare.json`: an earlier `rt950.read`'s 64 KB against Stage A's Bluetooth read (`~/blowfang-work/rt950/runs/rt950-backup-20261117/stageA/cps64k.bin`), per CPS region and 4 KB page: how many bytes differ and the first and last offset, never the bytes. Opens no port | `backup` (required): the earlier job's id; `against`: another `rt950.read` job's id instead of Stage A; only `--keys` (for each differing region, which pair of CPS session-key indexes, -1 for none, makes the two reads agree: a region the stock firmware sends without the session XOR is scrambled by each read's own key); never in the background |
| `rt950.files` | the runner itself: every `.BTF` in `~/blowfang-work/rt950/stock` (Radtel's) and `ci-image` (the dump-only image), with size and sha256 into `rt950-files.json`, and jm's `firmware_upload.py verify` on each stock one. Opens no port | no args; never in the background |
| `rt950.flash` | jm's `firmware_upload.py upload PORT IMAGE ARGS` (docs/rt950-backup.md, Stage B): one `.BTF` onto the RT-950 Pro over its cable, the radio in its bootloader's update mode. A stock image must pass `verify` first; the dump-only image goes up only while a stock `.BTF` in `stock/` passes `verify`, so there is always a way back | `image`: `stock/NAME.BTF` or `ci-image/NAME.BTF` (under `~/blowfang-work/rt950`), `sha256` (required, rechecked right before), `cable` as for `rt950.info`; only `--ptt`; never in the background; a local submit only, never the inbox |
| `esp32.identify` | `bench_esp32.py identify --port PORT --out RUNDIR`: esptool's `flash_id` on an ESP32 board's own USB serial port ("ESP32 boards" below): the ROM's answer, reached through the board's auto-reset lines with no button held. `identify-esp32.json` has the chip, its revision, the flash size and `board` (a hash of the MAC; the MAC itself never reaches a log or a result). The first esp32 step on hamlet makes `~/blowfang-work/venvs/esp` with the pinned esptool | `usb`: the board's USB ids from `serial.list`, never a K-plug cable's, the Pluto's, the UV-380's or the IC-7100's; the runner finds the one port with them (never ttyUSB2, never a port someone has open; `ESP32_PORT` in the unit overrides); no args, never in the background |
| `esp32.console` | `bench_esp32.py console --port PORT --out RUNDIR --seconds S [--no-reset]`: the board's console for S seconds into `console.txt`, after a reset through the RTS line (a normal boot: the boot pin's line is held high), or read only with `"reset": false`. MAC addresses masked. Nothing is written to the port but the `send` lines: each written with CR LF, 1 s apart, starting `send_after` seconds in (default 2), for an app's own console commands (PigAlarm: `pig show`, `pig thresh C`) | `usb` as above; `seconds` 1..120; `reset` true or false; `send` a list of 1-4 lines (letters, digits, spaces and `= . , _ : + -`, 48 characters at most); `send_after` 0 up to `seconds` |
| `esp32.backup` | `bench_esp32.py backup --port PORT --out RUNDIR --private ~/blowfang-work/private/esp32/ID --state ~/blowfang-work/state/esp32-backups.json`: the whole flash read (`read_flash`), then `verify_flash` against the board. The image stays in the private folder on hamlet (a vendor's firmware); the run folder gets `backup.json`: size, sha256, the partition table, each app's description (project, version, ESP-IDF, build date) and counts of the frameworks it was built with (ESP-Brookesia and any version it names, LVGL 8 or 9, NimBLE, ESP-Hosted, a JavaScript runtime). A verified backup goes into the state under the board's hash | `usb` as above; an `esp32.identify` of the same job on the same port first; `baud` one of 115200 to 2000000 (921600 default); never in the background |
| `esp32.flash` | `bench_esp32.py flash --port PORT --out RUNDIR --state … (--image IMG --sha256 H \| --restore JOB)`: esptool's `write_flash` at 0x0 (`--flash_mode keep`), which checks the written flash's MD5, then a reset into the new image. `"image"`: a merged image (`idf.py merge-bin`, pushed as `job:NAME`) with its `"sha256"`; `"restore"`: an earlier `esp32.backup` job's id, which puts that whole backup back. Allowed from the inbox ("ESP32 boards" below) | `usb` as above; an `esp32.identify` of the same job on the same port within 30 minutes; a verified backup of this very board on hamlet (no way back, no flash); a built image must have an ESP32-P4 bootloader at 0x2000 (magic 0xE9, chip id 18) whose chip-revision range takes the board's revision, and fit in its 32 MB; no battery (USB powered); never in the background |
| `sim.soapyfang` | `python3 -m sim.soapyfang --source pluto --host 127.0.0.1 --port 5058 ARGS`: the UV-21 image (the base in C) on the emulated board, its RF chip fed by the Pluto's live I/Q (sim/soapyfang/README.md); with `--radio rt950`, `python3 -m sim.rt950` instead: the RT-950 SURF image (the CI artifact `rt950-surf2`) with both BK4829s fed; the workbench page on hamlet's 127.0.0.1:5058 (`ssh -L 5058:127.0.0.1:5058 hamlet`). Receive only: the source sets the Pluto up through pluto_bench (quiet first, TX LO down) and opens only `iio_readdev`; the LO is parked at 2.4 GHz at the end | `--minutes` ≤ 55 (required), `--image` and `--syms` (required: a prebuilt base.bin, the `uv21-base` CI artifact, and its `llvm-nm` listing), `--gain` 0..71, `--center` 70 MHz-6 GHz, `--rate` 0.6-4 MS/s, `--dbm-offset`, `--radio uv21` (the default) or `rt950`, `--drive STEPS` (a headless drive: `w<seconds>`, `s<name>`, key names; the runner adds `--out` the run folder, and the session ends when the drive does; sim/soapyfang/README.md); nothing else (the runner sets source, host and port); never in the background. Use `"freq_mhz": "bench"`: it holds the Pluto for its minutes |
| `kdh.flash` | `uv21_kdh.py flash --port CABLE --out RUNDIR --image IMAGE --sha256 … --key-file KEY`: the module key goes over the image's placeholder after the sha256 check (an image without one, from before signed modules, goes as it is; an older checkout's tool gets no `--key-file`); writes a staged image to the UV-21 Pro's app area through its bootloader, one 1 KB package per page from 0x08001000, region 1 only (never region 2). A local submit, or from the inbox only as a UV-21 base CI built (below, "A UV-21 flash from the inbox"). It doesn't enter flash mode itself: put a `kdh.probe --wait-boot-s 60` step first (radios/uv21/README.md, "Reflashing the port hands-free"). With `"radio": "uv32"` the tool also gets `--identity RUNDIR/identity-uv32.json` and refuses unless that says a UV-32 was confirmed on this port in the last 30 minutes; with `"recovery": "why"` (a radio stuck in its bootloader, which can't answer) it gets `--recovery` and the kept state instead, and refuses unless a UV-32 was last confirmed on this hub socket | image staged under `~/blowfang-work` or the checkout, ≤ 60 KB (UV-32: ≤ 120 KB), sha256 pinned, commit; no args; never in the background. A UV-32 flash needs a `kdh.identify` step for the UV-32 before it in the job (or `"recovery"`), and `"battery"`: what was seen, in a line (the monitor can't read this radio) |

There is no step that runs a script. A script could do anything; the runner's worth is that it
checks every key-up before it happens. A test that needs a new kind of step gets one here, with
its checks and a test. A decoder is the same: a new one is a line in `DECODERS` (where it runs, what it
builds, its argv), with a test, never a command the job sends.

## ESP32 boards

The Waveshare ESP32-P4-WIFI6-Touch-LCD-5 (PigAlarm's P4, 2026-12-15) sits on hamlet's hub by its
"USB TO UART" port. Its steps (`esp32.identify`, `esp32.console`, `esp32.backup`, `esp32.flash`)
run `tools/bench_esp32.py` from the job's checkout and find the board by the USB ids the job names
(`"usb"`, from `serial.list`), like the RT-950's cable, so no job names a device.

Why a flash may come from the inbox here, when the radios' flashes are a local submit: the P4's
download mode is in mask ROM, which no write can reach, and the board's auto-reset lines get to it
with no hands. Every flash job proves that path first (`esp32.identify` talks to the ROM through
it), and a flash is refused unless hamlet holds a verified whole-flash backup of that very board,
so the stock firmware can always go back on with `"restore"`. That is the "hands-free way back"
Jeff's bench rules ask of an unattended flash. A first backup:

```json
{"id": "p4-backup-1", "who": "pigalarm", "freq_mhz": "bench", "minutes": 30, "steps": [
 {"do": "esp32.identify", "usb": "1a86:55d3"},
 {"do": "esp32.console", "usb": "1a86:55d3", "seconds": 20},
 {"do": "esp32.backup", "usb": "1a86:55d3"}]}
```

## The rules, in code

- Transmit only in 430.010-449.990 MHz and within the job's claimed channel. Receive anywhere.
  The one exception: a job named in tools/bench_jeff_ok.py (Jeff's one-off OK, by PR) may send its
  entry's frequency with a Pluto step, under a whole-bench claim, until the entry's last day.
  Standing channels (CHANNELS there, now 145.750 MHz on 2 m and 223.440 MHz on 1.25 m) are open to any job the same way.
  A standing band (PREFIX_OK there, now 2400-2450 MHz at -10 to 2027-01-31) is open the same way to
  any job whose id begins with its prefix (`mini-13cm-`).
- K6 images keyed with `~/.config/sotto/k6-mod.key` (k6_install writes it over the placeholder;
  k6_update needs the keyed build); modules signed with it (`--key-file` comes from the runner).
- Never flash acd06ba, a1a86f9 or 35e982f. Every staged file's sha256 is in the job and checked
  again right before its step, so a file restaged after the check is refused.
- No flash to a radio that hasn't said who it is, in the same job, on the same port, in the last
  30 minutes ("Identify before flash" below).
- Modules and programming go over the cable by default, on every radio (Jeff 11-30): `mod.run`
  for a RAM module, the flash steps for images. Over the air (`k6.upload`, `mod.air` then a
  `pluto send`) only for a test that involves the speaker or microphone audio, which needs the
  cable out. Every module signed with the module key, on every radio (the UV-21's too, from
  2026-11-30: `uv21.mod`, `mod.run` and `mod.air` get `--key-file`, `kdh.flash` keys the image).
- The K-plug cables only through the steps above, each radio's on its own port ("The radios'
  cables"). No job argument may name a device.
- UV-380: power 0 only (Jeff 11-16: 0 W bench sends are fine while he's away; anything above
  waits for him), on 441.850 or 440.850 inside the claim, read back from the radio before every
  send. The port is found by its USB ids 0483:5740 (`UV380_DEV` in the unit overrides), never
  guessed: ttyACM0 on hamlet is the Pluto's console.
- Pluto gain at most -30 dB; Pluto steps only from a checkout with `note_self_ided` (3a72067 on).
- IC-7100: no step while `bench_runner.py hold-ic7100 WHY` is set (Jeff on HF or Ragtime;
  `free-ic7100` ends it); before each IC-7100 step the RF power is read back and, if above the
  job's limit, set to 0 and read again; the rig must read 70 cm inside the claim.
- One job at a time, under a k6_bench channel claim the other threads see (a job whose channel is
  busy waits; a job on another free channel may go first).
- Files only under `~/blowfang-work` or the checkout; the checkout must have no changed tracked
  files (the commit it ran at is in result.json).
- Ident is the tools' own: Pluto MCW first and last, IC-7100 sends through k6_bench (ID first
  when due, the keeper's IDs), k6_upload's closing CW ID.

`pause [WHY]` / `resume`: start no new job. `cancel ID`: a waiting job never starts; the running
one gets SIGTERM at once.

## Identify before flash

Jeff, 2026-12-07: "we must confirm the presence of a given radio via communication/handshake
identification prior to flashing". Every step that writes a radio's flash (`k6.install`,
`k6.flash`, `k6.update`, `kdh.flash`, `uv380.flash`, `rt950.flash`, `mini.flash`, `mini.next`) and the Mini's
restart into its update core (`mini.system` `"ask": "update"`) needs an earlier step of the same
job that heard that radio answer:

| radio | identified by |
| --- | --- |
| K6 | `radio.identify` `k6` (its `K6 ` lines, read only) |
| UV-21 Pro | `radio.identify` `uv21` (SURF answers `um ?`), or `kdh.identify` |
| UV-32 | `kdh.identify` `"radio": "uv32"` (our images' banners, else the stock CPS ident and model) |
| UV-380 | `radio.identify` `uv380` (the probe image's bootinfo) |
| RT-950 Pro | `radio.identify` `rt950` (SURF2's diag line, else the stock CPS model) |
| ESP32 board (the PigAlarm P4) | `esp32.identify` (the ROM's answer to esptool's `flash_id`, through the auto-reset lines); it gates `esp32.backup` too |
| UV-5R Mini | `mini.system` `"ask": "id"` (the system image's `BFSY` report with `rf=`), `mini.diag` (N39's telemetry with its magic, build and RF chip), or `kplug.read` with `"radio": "uv5rmini"` (the stock firmware's CPS ident). In our update core, which answers only pings: a `mini.flash` of the same job that passed (its loader's `RESULT 0x00`) counts for the flash after it, and `mini.identify` with `"recovery": "why"` counts as a recovery (an interrupted flash, a system image whose check fails) |

`check_job` refuses a job where such a step has no identification before it. At run time the
step is refused unless that identification passed, is at most 30 minutes old when the step
starts (before any armed wait inside it), and was heard on
the port the step uses (the realpath; `identity.json` in the run folder lists them). A flash uses
its identification up, so a job that flashes a radio twice identifies it again in between (the
image just flashed answers: the UV-32 dumper answers `T`, the UV-21's base `um ?`). A radio is
identified while its image runs, before it goes to its bootloader (`kdh.probe --wait-boot-s`,
the RT-950's side keys, the Mini's keys-held update mode): the KDH bootloader's handshake can't
tell a UV-21 from a UV-32, and the Mini's update mode answers pings without a model. For a radio
whose image no longer answers, `radio.identify` takes `"recovery": "why"` on the UV-21 (the KDH
bootloader's ACK) and the UV-380 (TYT's DFU device), `mini.identify` on the Mini (its update
core's pong), and a UV-32 `kdh.flash` takes `"recovery"`,
which its tool checks against the hub socket the UV-32 was last confirmed on. The K6 and the
RT-950 have no recovery here; their recovery stays a hands-on job. The Pluto's own firmware
(`pluto.fw`, `pluto.flash`) is pinned by sha256 in `pluto_fw.py` and is not a radio here.

A UV-21 flash job, for example:

```json
{"steps": [
  {"do": "radio.identify", "radio": "uv21"},
  {"do": "kdh.probe", "args": ["--wait-boot-s", "60"]},
  {"do": "kdh.flash", "image": "~/blowfang-work/images/uv21-c1/base.bin", "sha256": "...", "commit": "..."}
]}
```

## The radios' cables

Each radio with a K-plug has its own cable on hamlet's USB hub (11-27; before that one cable moved
between the K6 and the UV-21). The K6's is a Prolific PL2303 and the UV-21's a CH340, the same
chip as the RT-950's Radtel cable; none has a serial number. Two adapters of one kind with no
serial get one shared `/dev/serial/by-id` name that points at only one of them, and `ttyUSB`
numbers move on every reboot. The runner keys each radio to its hub port instead, in
`~/blowfang-work/state/cables.json`:

```json
{"k6":   {"link": "/dev/serial/by-path/pci-…-usb-0:3.1:1.0-port0", "ids": "067b:2303", "how": "heard", "job": "…", "at": "…"},
 "uv21": {"link": "/dev/serial/by-path/pci-…-usb-0:3.2:1.0-port0", "ids": "067b:2303", "how": "heard", "job": "…", "at": "…"}}
```

A cable with a serial number of its own is saved by its by-id name instead, which follows it to
any port. A `serial.identify` job with `--save` writes the file from what the radios themselves
say, so nobody types a port name: inbox or local, `{"id": "cables-1", "who": "me", "freq_mhz":
"bench", "minutes": 3, "steps": [{"do": "serial.identify", "args": ["--save"]}]}`. Run it again
after moving a cable to another hub port.

A radio that prints nothing on its cable (a stock UV-5R Mini) can't be heard, so the job names its
hub port, as `serial.list` shows it after the cable is plugged in: `{"do": "serial.identify",
"args": ["--assign", "uv5rmini=pci-…-usb-0:2.3:1.0-port0", "--save"]}`. `kplug.read` with
`"radio": "uv5rmini"` and `--model "UV-5R Mini"` then reads it on that cable; its ident proves the
port. With no `cables.json` the Mini has no cable (never the machine's one PL2303, which is the K6's).

A stock UV-32 is as silent, and gets its port the same way: `--assign uv32=PORT --save`, then
`kplug.read` with `"radio": "uv32"`, `--ident color` and `--model UV-32`. The `kdh.*` steps take
`"radio": "uv32"` too (the UV-32 has the UV-21's bootloader with a 120 KB app area): the step then
uses the UV-32's cable, passes `--radio uv32` to `uv21_kdh.py`, and `kdh.dump` keeps what it reads
under `~/blowfang-work/private/uv32/ID`. `kdh.dump` also takes the UV-32 dumper's two flags:
`--extras` (after the passes, the memory outside the flash) and `--reset` (last, the dumper resets
the chip; a `kdh.probe --wait-boot-s` after it does the same by itself, since the dumper resets
on command 42's byte too). A UV-32 `kdh.flash` needs a `kdh.identify` step before it. The plan
is in [radios/uv32/README.md](../radios/uv32/README.md).

How each step finds its cable:

| | |
|---|---|
| the K6's | `k6.install`, `k6.flash`, `k6.update`, `logger` |
| the UV-21's | `kdh.identify`, `kdh.probe`, `kdh.dump`, `kdh.flash`, `kdh.console`, `uv21.mod`, `kplug.read` |
| the UV-32's (`"radio": "uv32"`) | `kdh.identify`, `kdh.probe`, `kdh.dump`, `kdh.flash`, `kdh.console`, `kplug.read` |
| either (`"radio": "k6"` or `"uv21"`) | `logger`, `kplug.read`, `mod.run` (its `"radio"`; the UV-380's is its USB port) |

1. `K6_CABLE` / `UV21_CABLE` in the unit, if set.
2. Else the radio's entry in `cables.json`. Refused when the radio has no entry, when its port is
   empty (unplugged or moved), when the port now holds a different kind of adapter, or when both
   radios name the same port.
3. Else, with no `cables.json` at all, the machine's one PL2303 (counted from `/sys`, not from the
   by-id names) is both radios' cable, as before the hub; two refuse.

The RT-950 Pro's cable (`rt950.*`) is found by its USB ids among the ports left once the radios'
cables in `cables.json` are taken out, so the UV-21's CH340 never gets the CPS handshake. One
serial-hold reader runs at a time, on either cable; a cable step frees only its own cable, and a
logger on the other one keeps reading.

## The UV-5R Mini

Three steps (`mini.diag`, `mini.identify`, `mini.flash`) run the vendored GPL firmware's own tools (`radios/uv5rmini/fw/tools`) on the Mini's
cable (`uv5rmini` in `state/cables.json`):

| Step | What goes to the radio |
| --- | --- |
| `mini.diag` | the public N39 build's one telemetry request; passes when N39 answers |
| `mini.identify` | N39's telemetry request, then update-mode pings; passes when a radio in update mode answers the pings **while N39's telemetry stays silent**. N39 answers pings at any time, so a pong alone would not tell stock's update mode or our trial core from N39. With `"wait_s"` (30 to 2400) it is armed: it keeps trying, and the go is one action on the radio (switch off, hold PTT-A and `=`, switch on) |
| `mini.flash` | one `.ufw`, by the vendored flasher. A local submit only, never the inbox |
| `mini.system` | four letters to a BLOWFANG system image, by our own `radios/uv5rmini/tools/mini_system.py`: `"ask": "id"` sends `BFID` and passes when the image's report line comes back (RF chip ID, display read-back, keys); `"ask": "update"` sends `BFUP`, on which the image restarts into the update core, so a `mini.flash` can follow with no key held; `"ask": "watch"` with `"seconds"` (10 to 2400, and a `"timeout"` 30 s longer) sends `BFID` once and then writes down the line the image says at every change of its keys, so a person pressing the keys is the whole test: it is armed like the other waits (the radio is lit and says `PRESS KEYS`), and both PTTs held together end it; `"ask": "grab"` sends `BFSG`, on which the image (3 on) reads its panel back and says the screen in the shared screen-grab lines (`c/common/scrgrab.h`): the step passes when every band and the CRC-32 are right, the lines come back in the run's `mini-system.out`, and `tools/screen_grab.py mini-system.out -o screen.png --scale 3` draws them; `"ask": "tune"` with `"hz"` (image 4 on) sends `BFTU` and the frequency and passes when the report that follows names it; `"ask": "rx"` sends `BFRS` and passes when the short measuring line comes back (the level where the image listens, in `mini-system.out`); `"ask": "mod"` with `"module"` (what `radios/uv5rmini/tools/mini_mod.py build` wrote, pushed with an inbox job as `job:NAME`) and its `"sha256"` sends a RAM module and runs it: the tool signs it with the module key on hamlet, the module's own lines are in `mini-system.out`, each with the UTC time it came, and the step passes when the module returned, or, with `"expect": "hung"`, when the watchdog ended it and the image came back up (`"seconds"`, 5 to 2400, default 30, is how long the run may take, with a `"timeout"` 30 s longer: 40 minutes at most, as the armed waits, so that a module that waits for a person at the radio is read for its whole run). With `"expect": "running"` the step passes when the module is still running after its `"seconds"` and leaves it running (SURF as the radio's screen); the image answers only module lines while one runs, so the next job on that radio begins with `"ask": "stop"`, which sends `BFMX` and passes when the module's end comes back (its last lines and what it returned are in `mini-system.out`). A module that is expected to return may run with `"background": true` while later steps go on, for a level test: `mod/levels.c` says the level each second while a `pluto` `steps` send comes at set gains (the system image cannot key the radio, whatever a module does); the Mini's cable is then the module's until the job ends, so no other `mini.` step may follow, and the job waits for the module before it ends. A module lives in RAM and is gone at the next restart: it is not a flash, so the inbox takes it. None of the above writes anything to the radio's flash. Image 10 on, three asks keep apps in the settings flash's upper megabyte (the image's store, `radios/uv5rmini/README.md`, "Image 10"; N39 keeps below it, and the store writes nothing to a megabyte that is neither blank nor its own): `"ask": "store"` with `"slot"` (1 to 7), `"name"` (up to 10 letters and digits), `"module"` and its `"sha256"`, and optionally `"data"` (a blob from `mini_mod.py data`) and its `"data_sha256"`, uploads the signed module and keeps it, then its data behind it, and passes on `APP KEPT`; `"ask": "apps"` lists the places; `"ask": "app"` with `"slot"` runs a kept app as `"mod"` runs a module (`"seconds"`, `"expect"`, `"timeout"` the same). An app is the signed module as it came: the image checks its tag when it is kept and every time it runs |
| `mini.saver` | the Mini's idle screensaver (Jeff, 2026-12-09: "run when the mini is not busy"): `"set": "on"` with `"module"` (`radios/uv5rmini/mod/saver.c` as `tools/mini_mod.py build` wrote it, pushed as `job:NAME`), its `"sha256"` and `"idle_min"` (2 to 240, default 10) keeps the module in `state/mini-saver.m5u` and switches it on; `"set": "off"` switches it off and wakes one that runs. While on and the runner has no job, the runner asks the Mini's report (`BFID`) once a minute; once nothing has changed for `idle_min` (no key or PTT, no new frequency or monitor, no job of the Mini's, the screensaver not just woken by a key, nobody else's module running, the runner not paused) it sends the module with `mini_system.py mod FILE 10 stay` and leaves it running: the backlight off, the panel asleep, the receiver and speaker as before. A key on the radio wakes it, and before any job with a `mini.` step the runner wakes it itself (`stop`, `BFMX`). `bench_runner.py saver` shows its state, the inbox's `status.json` carries it as `saver` (on, idle minutes, running, the last look and since when), and `bench_runner.py saver off` switches it off. Nothing is flashed and nothing transmits, so the inbox takes it |
| `mini.resident` | the Mini in service (Jeff, 2026-12-15: "I anticipate multiple projects using the bench at once"; that day another project's `mini.system` `stop` ended PigAlarm's live relay and nothing put it back): `"set": "on"` with `"module"` (a `.m5u` as `tools/mini_mod.py build` wrote it, pushed as `job:NAME`), its `"sha256"` and a `"name"` (what it is for) keeps that module in `state/` and starts it now (whatever module ran is stopped first), for the job's `who`. While it is on: a job by anyone else that touches the Mini is refused unless it says `"borrow": ["uv5rmini"]`; after every job that touched the Mini (a borrower's or the owner's, unless its last Mini step was this `mini.resident`), the runner stops what runs and starts the resident again; while idle it asks the Mini's report every 5 minutes and restarts the resident when no module runs (`status.json` `"resident"`: the last look and the restarts); the idle screensaver stays off. `"set": "off"` (the owner's only) ends the service, `"stop": true` also stops the module | `"name"` up to 40 plain characters; only the owner sets or ends it; never in the background |
| `k6.resident` | the K6 in service (12-15: another project's `mod.run` jobs reached for the K6 while PigAlarm's live receiver ran there): `"set": "on"` with `"args"` (a `c/k6/mod` module and its `NAME=number` settings, as `mod.run`) and a `"name"` starts it now from the job's sources over the cable (`"start": false`: it runs already, only the service is recorded), for the job's `who`. While it is on: a job by anyone else that touches the K6 (`k6.*`, and `mod.run`, `radio.identify`, `logger`, `arm` on it) is refused unless it says `"borrow": ["k6"]`; after every job that touched the K6 (unless its last K6 step was this `k6.resident`) the runner sends the module again (`status.json` `"k6_resident"`). A module that stays (pigrx `-D PIG_STAY=1`) ends only by MENU at the radio, so a borrower has it ended there first; a start with no cable session is reported, not retried. `"set": "off"` (the owner's only) ends the service | `"name"` up to 40 plain characters; only the owner sets or ends it; never in the background |
| `mini.stage` | nothing: `radios/uv5rmini/tools/stage_trial.py` on hamlet. It takes the trial build's core (`"core"`: from the inbox `job:core.bin`, CI's artifact `uv5rmini-trial-core`; with its `"sha256"` and `"commit"`) and `"battery"` (Jeff's word, which goes into the flash jobs), fetches the pinned N39 image if hamlet has none, builds the two trial images under `~/blowfang-work/uv5rmini/images`, checks each, and writes the flash jobs under `~/blowfang-work/runs/mini-trial-COMMIT`: `0-all.json` (all three flashes in one job), or `1-n39.json`, `2-trial1.json`, `3-trial2.json`, or `4-trials.json` (the two trial images in one job, for a radio that runs N39). Trial image 1 enters our core by itself at the first start after its update, so the armed wait before trial image 2 ends without a power-on when the loader's result record lives through the restart. Each is a local submit, on Jeff's go. When the staged core carries a system image behind it (`mini_image.py join --trial`), the jobs after `1-n39.json` are instead `5-system.json` (trial image 1 through N39's listener; the system image starts by itself and its report is read), `6-back.json` (report, `BFUP`, trial image 2 through our core, N39's telemetry), `7-keys.json` (armed for up to 40 minutes, watching the keys; it only listens, and both PTTs together end it) and `8-next.json` (for a radio that runs a system image now: report, `BFUP`, trial image 1 through our core, the new system image's report). `"boot": true` (image 10 on) stamps the odd image 5 (`trial5-COMMIT.ufw` in trial image 1's place): the system image then starts at every power-on, EXIT held at power-on starts N39 |
| `mini.next` | a keyed, in-band flash the inbox may send (Jeff, 2026-12-15: no overnight blocks): the trial image that a `mini.stage` step earlier in the same job staged (`trial1-COMMIT.ufw`, or `trial5-` with `"boot": true`; keyed by `stage_trial.py`, which the runner never asks for an unkeyed image), onto a Mini that runs a BLOWFANG system image now. Like `8-next.json`, with no hands: the image's report (`BFSY`, `rf=`, and `mv=`, which must be at least `"min_mv"`, default 7400 and never lower, up to 8600), `BFUP`, the update through our core (checked as `mini.flash` checks it), then the new image's report. It needs an identification earlier in the job, as every flash does (`mini.system` `"ask": "id"`), and takes nothing else: no image name, no args, never in the background. A radio left in the update core (no report after the flash) takes `mini.next` again, or the way back by a local submit |

`mini.flash` takes `"kind"`, `"image"`, `"sha256"`, `"battery"` and optionally `"via"` and `"wait_s"`:

- `"kind": "n39"`: the public N39 build, `images/mini-native-n39.ufw` under `~/blowfang-work/uv5rmini`,
  by its known hash. `"kind": "stock"`: stock NRFB V0.05, `"image": "stock"`
  (`~/blowfang-work/private/uv5rmini/stock-nrfb-v0.05.ufw`), by its known hash. `"kind": "trial"`: a
  trial image (`radios/uv5rmini/README.md`), with its `"commit"`; the runner runs
  `mini_image.py check-trial` first, which passes only an image that is N39 plus one trial blob and
  nothing else. No other Mini image goes to a radio from the runner.
- `"via": "update"` (the default) needs a radio in update mode as `mini.identify` does, armed with
  `"wait_s"`; `"via": "n39"` needs N39's telemetry answering and the transmitter not keyed, and
  sends through N39's own listener.
- `"battery"`: Jeff's word on the battery. A stock Mini cannot report it over the cable, and an
  update takes about four minutes and must not lose power.

The step passes only on the loader's result 0x00. The flasher's log (`mini_fw_update.log`) and the
tools' output stay in the job's folder; the log says whether the stock file, the way back, is on
hamlet.

## Batteries

Jeff's standard (2026-11-30): every active bench radio's battery is read every 10 minutes, logged
per radio, warned on early, and nothing is flashed on a low battery. `tools/bench_battery.py` does
the reading, from what each radio already prints on its cable (the UV-380 is asked with `tune`,
the UV-5R Mini with `BFID`),
read only and only when no other process has the port open:

| Radio | Line | Until then |
|---|---|---|
| K6 | `K6 CFG ... batt=MV`, every 10 s while VOICE MSG idles; `K6 BATT mv=MV bars=B in=EX`, every 10 s in EXPLORE, from the image after 2026-12-02 | UNKNOWN, "in EXPLORE", on an older image left in EXPLORE |
| UV-21 | `bat_adc=N bars=B` on its `alive` lines (every 10 s, in SURF and while sotto is armed): ADC counts and the radio's own bars; bars 0 is LOW, 1 WARN. Beside them `est_mv`, an estimate in volts through the firmware's default calibration point (2,537 counts = 7.60 V), not measured on this radio: `"uv21": {"cal_raw": N}` in `state/battery-limits.json` sets its own | UNKNOWN; SILENT when no line comes at all |
| RT-950 | `bat X.X V` from its SURF image, on `$RT950_CABLE` | UNKNOWN |
| UV-380 | `tune ... batt=MV`, its probe image's answer to `tune` (a query that changes nothing; the battery tool writes it once, as the radio prints nothing on its own), OpenRTX's own low-passed reading; a job's `uv380.cmd` steps put the same line in its logs | UNKNOWN on an image from before 2026-11-30 (no `batt=`); MISSING when it answered before and is no longer on USB (off, flat or unplugged; the why says when it last answered, or that it sits in its DFU bootloader) |
| UV-5R Mini | `BFSY n rf=... bat=N`, its BLOWFANG system image's report, asked with `BFID` at 9600 baud (image 7 on): the battery's divider through the chip's 10-bit converter, in millivolts on the stock firmware's own scale (N x 87 / 8: 43.5 mV a count of its 8-bit number; a two-cell pack; not yet checked with a meter). The state goes by N >> 2, the stock firmware's scale, LOW under 150 (6.53 V) and WARN under 160 (6.96 V) (`state/battery-limits.json` `"uv5rmini": {"low_n8": N, "warn_n8": N}` sets others). A `mini.flash` step is refused on a LOW reading. Under 6.31 V the Mini's image itself keys with the amplifier off only, and the reading's text says so | UNKNOWN on an image before 7 (no `bat=`), and when nothing answers `BFID` (off, in its update core, or on another firmware) |

The runner reads every radio every 10 minutes while it is idle, and the radios a job touches right
before and right after it (`res["battery"]` in its result). While a job runs (an armed job can wait
an hour for Jeff's key), a watch thread keeps the 10 minutes going: a radio the job touches is
read only from the lines its own logs already hold in the run folder (`*.log`, `*.txt`, what came
since the last look; UNKNOWN when nothing did, e.g. cable out), never from its port; every other
radio from its cable when no process has it open, without k6_bench's serial lock (a job step's
`free_cable` would take the lock's owner for a logger in its way). A K6, UV-21, RT-950 or UV-380 flash
step is refused when that radio's reading is LOW. With no reading, an UNKNOWN or SILENT one (a
radio left in its bootloader prints nothing, and a recovery flash must still go) or one older than
30 minutes, it goes ahead with a note in the job's log. UNKNOWN is never taken as OK.

States: OK; CHARGER (above 8,300 mV: on the charger or just off it, so it says little about the
battery); WARN (under 7,200 mV, or falling fast enough to be under 7,000 within an hour, from a
least-squares fit over the last hour's readings); LOW (under 7,000 mV); UNKNOWN; SILENT; MISSING
(the UV-380 gone from USB since it last answered: `seen` in `state/battery.json`; a flash still goes,
as for UNKNOWN). The
UV-21 goes by its bars until its counts are calibrated to volts. All four
radios run on 7.4 V two-cell packs; `state/battery-limits.json` overrides `warn_mv`, `low_mv` and
`charger_mv` per radio. The log is `state/battery/RADIO.csv` (utc, mV, state, why, ADC counts,
bars), the last
reading of each radio is `state/battery.json`, and the inbox's `status.json` carries it as
`battery`, so `bench_inbox.py status` shows it from any checkout. `bench_battery.py show` prints
the same on hamlet, with the hour's trend.

## The inbox: jobs from cloud threads

Cloud threads have no hamlet shell, so the runner also takes jobs from a branch (Jeff, 2026-11-17:
"Yes, build the jobs inbox", accepting that whoever can push to this repository can queue a
transmission). `tools/bench_inbox.py` is both sides:

    python3 tools/bench_inbox.py submit runs/m17/job.json     # from any checkout, cloud or hamlet
    python3 tools/bench_inbox.py show m17-bert-1118a          # result.json, files, the log's tail
    python3 tools/bench_inbox.py get m17-bert-1118a out/      # the files that came back
    python3 tools/bench_inbox.py status                       # the runner's status.json, last results
    python3 tools/bench_inbox.py cancel m17-bert-1118a

The branch is `claude/bench-jobs` (an orphan branch; it never merges):

| path | written by | |
|---|---|---|
| `jobs/ID/job.json` | the thread | the job, as above, with the inbox's differences below |
| `jobs/ID/NAME` | the thread | a file the job names as `job:NAME` (WAVs, built modules), ≤ 16 MB, ≤ 64 files, ≤ 32 MB in all |
| `jobs/ID/cancel` | the thread | drop a waiting job, or stop a running one within about a minute. For a `repeat`, `cancel ID-rN` stops that run (it has only `results/ID-rN`), and `cancel ID` (the first id) stops the whole series |
| `results/ID/result.json` | the runner | `queued`, `refused` (with `problems`), `running`, then `done` / `failed` / `cancelled`, as `show` prints it locally |
| `results/ID/runner.log` | the runner | the run's log (its last 512 KB) |
| `results/ID/files/…`, `files.json` | the runner | the run folder's small text files (`.json`, `.jsonl`, `.log`, `.txt`, `.out`, `.md`, `.csv`, `.tsv`; ≤ 512 KB each, ≤ 4 MB a job) and the `flac` decoder's `.flac` (≤ 16 MB each, ≤ 32 MB a job). Other audio, IQ, images, dumps and anything bigger stay in `~/blowfang-work/runs/queue/ID` on hamlet: the branch is public and every clone carries it. `files.json` lists every file with its size, sha256 and hamlet path, and says why one stayed (`kept`) |
| `status.json` | the runner | its installed commit, the running job, the queue, pause and IC-7100 hold, the last error and self-update; pushed when it changes and at least hourly |

The runner fetches the branch every minute while idle (a bare clone in
`~/blowfang-work/inbox/blowfang.git`), and every two minutes while a job runs, so a job pushed
during someone else's run shows `queued` within three minutes (Jeff, 2026-11-30) and runs after it.
`status.json` changes only when something does (the battery readings every 10 minutes), so its
`last_poll` is not the poll cadence. It checks each new job twice: the inbox's own rules, then
`submit` (every check above, unchanged). What an inbox job may name differs, because the people
who can push are not the people with a hamlet shell:

- **Files** only as `job:NAME` (pushed in the job's folder; staged in `~/blowfang-work/runs/inbox/ID`)
  or `run:NAME` (the job's run folder, for outputs such as `["rx", "run:m.cf32", …]`). No hamlet paths.
- **Tools from main.** No `checkout`: the job runs from a runner-made worktree
  `~/blowfang-work/worktrees/inbox-<commit>` of main's tip, or of `tools_commit` (a commit on main).
  A branch's tools run only as the next point allows.
- **A branch's per-radio tools, one commit** (Jeff, 2026-12-07: "Make it so. Let's make building and
  iterating on ram modules quick"). `branch_tools_commit` names one commit on a pushed `claude/`
  branch. The job then runs from a worktree `tools-<commit>` of a commit the runner makes itself:
  main's tree (at `tools_commit` or main's tip) with the files that branch changed since it left
  main laid over it, and only those among
  - `radios/*/tools/*.py` (a radio's own host tools, such as the Mini's `mini_system.py`),
  - `modem/*mod.py` (the module builders),
  - `tools/uv380_i2sprobe.py`.

  Everything else stays main's whatever the branch holds: the runner and its limits, `tools/bench_*`,
  `tools/pluto_*`, the IC-7100's code, the senders (`k6_upload.py`), the flashers, and the Mini's
  `stage_trial.py` and `mini_image.py`. A file the branch deleted stays too. The job is refused
  when the commit is on no `claude/` branch, when the branch changed none of those files, on a
  link, or on a file over 1 MB. `result.json` records it under `inbox.branch_tools` (the commit,
  its branches, each file with its blob and main's, and `left_as_main`: the tool files the branch
  changed that did not come along), and the run's log says it in its first lines.
  **What this trusts:** that code runs unattended as the bench user, like any tool, so it can read
  the module key and reach the radios' cables. The list above keeps a branch's work in progress
  away from the bench's limits; it is not a wall against someone who can push to this repository
  and means harm (they could already queue a transmission). Flashes stay refused all the same.
- **UV-380 module sources from any pushed commit.** `sources_commit` (with `uv380.send`, `uv380.m17`,
  `uv380.ysf`, `uv380.voice`, `uv380.rx`) builds the module from a worktree `src-<commit>` of that commit, after a check that
  the module and every file it `#include`s stay inside that tree (no absolute or climbing includes,
  no `#embed`, `.incbin` or asm `.include`: those could put a hamlet file on the air or in the
  public log).
- **No flashes** (`k6.flash`, `k6.update`, `uv380.flash`, `pluto.flash`, `kdh.flash`) and no `.c` K6 modules
  (push the built `.bin`; the runner signs it). Flashes stay a local `submit`, except `mini.next`,
  `esp32.flash` and a `k6.install` of a bundle CI built (below).
- **A K6 flash from the inbox** (Jeff, 2026-12-15: no overnight blocks): `k6.install` with
  `"bundle": "job:NAME.zip"` (the artifact's zip exactly as GitHub gives it), `"ci_artifact"` (its
  id) and `"commit"` (all 40 hex). Before anything is queued the runner asks GitHub (no token: the
  repository is public) that the zip's sha256 is the artifact's digest, that the artifact is
  `blowfang-k6-<commit's first 7>`, unexpired, from a passed `K6 pager firmware` run
  (`.github/workflows/k6-firmware.yml`) of that commit in this repository (not a fork), and that
  the commit is on a pushed branch. Then it unpacks the zip beside it (plain files only, 64 at
  most, 16 MB) and fills in `bundle` and `manifest_sha256`, and the local `k6.install` checks
  follow unchanged: every file against the manifest, the image unkeyed or keyed with our key (the
  runner keys it), the manifest's build = the commit, not never-flash, an update only, a
  `radio.identify` of the K6 earlier in the job, and no flash on a LOW battery. What was checked
  goes into the job's `inbox.ci` and the runner's log. Nothing transmits. The way back is another
  `k6.install` while the new image's cable session answers (no write reaches the
  bootloader); a K6 that no longer answers its cable
  needs Jeff (`k6_update.py --manual`). A job:

```json
{"id": "k6-wdog-2", "who": "watchdog", "freq_mhz": "bench", "minutes": 25, "steps": [
  {"do": "radio.identify", "radio": "k6"},
  {"do": "k6.install", "bundle": "job:blowfang-k6-396c2b6.zip", "ci_artifact": 17131388890,
   "commit": "396c2b61e165282c2379f5ad44903496e69215df", "args": ["--no-backup", "--verify"]},
  {"do": "mod.run", "radio": "k6", "args": ["hello"], "seconds": 60}]}
```

  The zip: `gh api repos/baitisj/blowfang/actions/runs/RUN/artifacts --jq '.artifacts[] | [.id,
  .name] | @tsv'` for the id, then `gh api repos/baitisj/blowfang/actions/artifacts/ID/zip >
  blowfang-k6-396c2b6.zip` beside `job.json`.
  Or add `"fetch": true` to the step and leave the zip out: the runner downloads it on hamlet
  with `gh api repos/baitisj/blowfang/actions/artifacts/ID/zip` (gh signed in there) and checks it
  the same way. GitHub serves each artifact's zip from its own numbered storage host
  (`productionresultssaN.blob.core.windows.net`), which a cloud session's network may refuse.
- `submit` fills in a `job:` module's or image's `sha256` and lints the job before it pushes; the
  runner's checks still decide.

Each run of a `repeat` gets its own run folder (`run:NAME` moves to `runs/queue/ID-rN`), so every run's outputs come back in its own `results/ID-rN`. An id already used on hamlet is refused in the branch, untouched locally. The results are public
(the repository is): runner logs carry commands, paths and rig readings, never keys.

Jeff's switches: `bench_runner.py inbox off|on` (state/inbox.off; the runner stops fetching and
pushing), and `pause` as before.

## Self-update

While idle (no job running or due within two minutes, not paused, no job's logger left running),
every five minutes the runner compares main's `tools/bench_runner.py`, `bench_inbox.py`,
`k6_bench.py` and `k6-reset-trigger.sh` with its installed copies. When they differ it makes a
worktree of main, runs that main's own `selftest --checkout WORKTREE` (it must end `PASS`), keeps
the old copies in `bin/previous/`, runs main's `install` (`--unit` too when the unit exists), and
re-executes itself (same pid; a changed unit means `daemon-reload` and an exit so systemd restarts
it). A main whose selftest fails is not tried again; `status.json` and the runner log say why.
`bin/.installed.json` records the commit installed.

`bench_runner.py autoupdate off|on` turns it off and on; `bench_runner.py rollback` puts
`bin/previous/` back and turns self-update off (then restart the unit).

## Allow rules

None new. Jeff's rules from 11-17 (`Bash(~/blowfang-work/bin/*)` and
`Bash(/home/baitisj/blowfang-work/bin/*)`) already cover `bench_runner.py submit`, `check`,
`status` and `show`. Starting the service is the one step that needs Jeff's typed line, and the
inbox and self-update need it once more (install this version and restart); after that main's
runner changes install themselves.

## A UV-21 flash from the inbox

From 2026-12-25 the inbox takes a `kdh.flash` of the UV-21 Pro's base the way it takes a K6
bundle: only a build CI made. The step names the `uv21-base` artifact's zip (`"image":
"job:uv21-base.zip"`), its id (`"ci_artifact"`) and the whole commit (`"commit"`), and with
`"fetch": true` the runner downloads the zip on hamlet. The runner asks GitHub that the zip is
that artifact's, made by a passed `.github/workflows/uv21.yml` run of that commit on a pushed
branch, unpacks it, and points the step at its `base.bin` with that file's sha256; then the
runner's own checks run as for a local submit (the identify gate, the key, the app area). The
UV-32 stays a local submit. A job:

```json
{"id": "uv21-flash-x", "who": "me", "freq_mhz": "bench", "minutes": 15,
 "steps": [{"do": "radio.identify", "radio": "uv21"},
           {"do": "kdh.probe", "args": ["--wait-boot-s", "60"]},
           {"do": "kdh.flash", "image": "job:uv21-base.zip", "ci_artifact": 123, "commit": "<40 hex>",
            "fetch": true},
           {"do": "wait", "seconds": 10},
           {"do": "radio.identify", "radio": "uv21"}]}
```
