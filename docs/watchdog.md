# The permanent watchdog

Jeff, 2026-12-17: "I prefer the permanent watchdog included in base firmware for all radios", and
"Coordinator should feed the dog". On the rule below: "I'm assuming that at some point the base
API will be called every 13 sec and if that doesn't happen it's either a design fault in a
greedy module or a failure".

Why: the K6's everyday image had no watchdog at rest. A fault while not transmitting drops into
the stock bootloader's HardFault handler, a `b .`, and the radio stays frozen until its battery
comes out (receive modules froze it 2026-12-16 and twice on 12-17). `hal::txdog` only catches a
fault while keyed.

## The rule (every radio)

- The radio's hardware watchdog starts at boot and is never stopped. Only a reset stops it.
- **One supervisor in the base firmware feeds it, and nothing else does.** No interrupt, no clock
  read and no module feeds the hardware directly.
- The supervisor feeds only while the context running now keeps checking in:
  - with no module running: the base's own loops (its main loop going round, a keypad scan, a
    cable frame handled);
  - while a RAM module runs: the module calling the base API. Every call counts except the clock
    reads and waits (`ms`, `ticks`, `delay_us`, `clock_get`) and level 18's plain arithmetic
    (`udiv`, `dec`), so a module that spins on the clock and does nothing else is caught.
- The window is 13 s for both (Jeff's number). A context quiet for longer is late: the supervisor
  notes who (base or module) and for how long, and reboots the radio at once. The next boot
  reports it.
- A long operation of the base itself (a key-up, a coded receive session, the boot) declares how
  long it may run with `wdog_busy(ms)`; until then the supervisor feeds without check-ins.
- A CPU that runs nothing at all (a fault into a `b .`, a lock-up) never asks the supervisor, so
  the hardware watchdog runs out and resets the radio.
- The supervisor is called from the clock reads (rate-limited to a few times a second), but a
  clock read only asks; the answer depends on the check-ins.

## The shared part

`c/common/wdog.h` and `wdog.c` (MIT): the supervisor's state machine, with no clock or hardware of
its own, like `keylock.c`.

- `wdog_init(&w, now_ms, base_ms, mod_ms)`: 0 takes the 13 s defaults.
- `wdog_seen(&w)`: the running context made progress (one store; cheap enough for every base API
  call).
- `wdog_who(&w, now_ms, WDOG_MOD | WDOG_BASE)`: a module starts, or the base takes over again.
- `wdog_busy(&w, now_ms, ms)` / `wdog_busy_end(&w, now_ms, token)`: a declared long operation
  (they nest).
- `wdog_service(&w, now_ms)`: `WDOG_FEED` (0) means feed the hardware now; anything else is who
  was late (`WDOG_LATE_BASE`, `WDOG_LATE_MOD`, `WDOG_LATE_BUSY`), and it stays late for the rest
  of the boot.

Host test: `tests/test_k6_wdog.py` (on `c/common/wdog_host.c`).

## Per-model plan

Each radio gets the supervisor in its next base flash. None needs a flash for the watchdog alone,
except where Jeff asks (the K6 keeps freezing).

| Radio | Base image | Hardware dog today | Plan | Status |
| --- | --- | --- | --- | --- |
| UV-K6 | `radios/k6/fw` (Rust, calls the C core) | IWDG only in the boot-trace build | IWDG at boot, `hal::dog` adapter | built in this change |
| UV-21 Pro | `radios/uv21/base` (C) | none | AT32F421 WDT at boot, check-ins in `main.c`, `keys.c`, `umod.c` | next base flash |
| UV-32 | `radios/uv32/base` (C) | kicked everywhere, never started | start it at boot; route every `wdt_kick()` through the supervisor | next base flash |
| UV-5R Mini | `radios/uv5rmini/system` (C) | P33 watchdog always on (4 s while a module runs), fed by delays and polls | feed only from the supervisor; delays stop feeding | on the radio: system image 13 (2026-12-18), hang tests pass |
| RT-950 Pro | `radios/rt950` SURF image (GPL-3 base) | the bootloader starts the IWDG; the base and the SURF glue's `key()` feed it | the glue's `key()` and the base's scheduler feed only through the supervisor | next SURF image (nothing of ours on the radio yet) |
| MD-UV380 | `firmware/uv380-openrtx` (OpenRTX) | IWDG armed at each key-up, a top-priority kicker thread | arm it at boot; the kicker feeds only when the UI and main threads and a running module have checked in | next image |

### UV-K6 (built)

`radios/k6/fw/src/hal/dog.rs` is the adapter.

- IWDG from the first lines of `main` (right after the uptime timer starts): LSI / 256, reload
  4095. The K6's LSI ran about 35 kHz in the boot-trace build's resets (10 in 150 s at / 128,
  2026-11-19), so about 30 s here: the net for a CPU that runs nothing. The supervisor's own
  13 s windows do the rest.
- After any reset the bootloader runs with the IWDG stopped. Measured 2026-11-19: right after
  the boot-trace image (IWDG running) the release image went in through the bootloader in 43 s,
  longer than that image's 13 s. So a flash through the UPDATE window is never cut short.
- `hal::uptime::now` asks the supervisor every 200 ms (thread mode only, never from an interrupt);
  the cable sessions ask on every byte they take.
- Check-ins: both main loops, `Keypad::poll` (the playback loop and the help viewer scan the
  keypad), every byte of a cable or CPS session, the boot's wait for released keys, and every
  module API call but `ms`, `ticks`, `delay_us`, `clock_get`, `udiv` and `dec`.
- Busy: the boot (60 s until the main loop starts), every key-up (`hal::txdog::keyed_for`: its
  limit plus 10 s; txdog's own clock ends an overlong key-up first), a coded 4FSK session
  (its wait plus its length plus 5 s), and Aura's first-boot format in the full image.
- Late: `K6 WDOG late who ms` straight to USART1, a note at 0x2000_5FF0 (hal::txdog's), and a
  reset. The next boot reports `K6 WDOG last boot: module quiet 13xxx ms: rebooted` (or `base`,
  `busy`). Every boot reports `K6 WDOG on csr=xxxxxxxx`, with ` iwdg-reset` when the IWDG ended
  the last one (RCC_CSR's flags, cleared after the read).
- Not in the `lean` images (the one-time codebook installers): no room, and they run no modules.
- An image on an unformatted radio (`NOT FORMATTED`, run the installer) reboots every minute
  or so now, which opens the bootloader's window each time.
- Bench test module `c/k6/mod/doghang.c`: `-D DOGHANG=1` spins on `ms()` (expect the 13 s
  supervisor reboot), `2` spins on nothing (expect the IWDG reset), `3` calls `key_poll` every 5 s
  for a minute (expect it to finish). `dogfault.c` (a HardFault at rest) now ends in the IWDG's
  reset instead of a freeze.

### UV-21 Pro

The C base (`radios/uv21/base`) has no watchdog at all. Start the AT32F421's WDT (same register
map as the STM32 IWDG at 0x40003000) in `main.c` after the clock switch; check in from `main.c`'s
loop, `keys.c`'s scan and `umod.c`'s session, and from the module API's calls; ask the supervisor
from `uptime.c`. `tests/test_uv21_base.py` and the equivalence record need the new peripheral
writes accepted.

### UV-32

`radios/uv32/base/plat.c` already kicks the IWDG from the SysTick reads, the console, the panel and
SURF, "in case the bootloader started it", but never starts it. Start it in `start.c` and turn
`wdt_kick()` into a check-in plus a supervisor ask; the panel's long redraw is a check-in. The
base has not run on a radio yet.

### UV-5R Mini (on the radio)

System image 13 (PR #567, on the radio since 2026-12-18 02:06Z); `radios/uv5rmini/system/tick.c`
is the adapter.

- P33's watchdog is set to 4 s once at the start (it was already on; JieLi's start leaves it on),
  and put back as found before the update core.
- The supervisor looks every 32 ms at a clock read (`tick_count`) and is the only feed. The
  delays, the LCD and the cable's line out no longer feed (the core's own `uart_poll.c` and
  `lcd.c` still do, so `core.bin` is unchanged).
- Check-ins: the main loop, each piece of a store write or a screen grab, and every module API
  call except `ms`, `ticks` and `delay_us`.
- Late: `BFSY 13 wdog late mod|base|busy MS`, then a soft reset; a module's record makes the next
  start say `mod hung` and its serial.
- Hang tests (job `mini-dog13-b`, `mod/doghang.c`, PR #571): a module checking in every 5 s ran
  its 30 s and returned; a spin on `ms` restarted the radio 13.9 s in; a loop calling nothing met
  the hardware's 4 s (about 5 s).
- Still open: a module can write the P33 register itself (`surf.c` and the b13 modules do, by
  hand). Those should become calls through the API when they are next built.

### RT-950 Pro

The bootloader leaves the IWDG running and the GPL-3 base feeds it; SURF's glue feeds it in
`key()`. In the next SURF image, the glue's feed becomes a check-in plus a supervisor ask, and the
base's own feed goes through the same supervisor (the glue is GPL-3; `c/common/wdog.c` stays MIT
and is linked in). No blowfang image has run on the RT-950 yet.

### MD-UV380

Today the IWDG is armed at the first key-up and fed by a top-priority kicker thread, which stops
feeding when a key-up outlives its length (the transmit guard, `firmware/uv380-openrtx/README.md`).
At rest a hang is not caught. Next image: arm it at boot; the kicker feeds only when the UI thread,
the main thread and a running module have checked in, keeping the transmit guard's rule as a busy
window; the guard's breadcrumbs in the RTC backup registers get the supervisor's late note too.
