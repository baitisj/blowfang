# blowfang on the Baofeng UV-5R Mini

Target: the UV-5R Mini whose hold-8 power-on screen shows `5RMINI NRFB`, with stock Firmware
`V0.05` and Hardware `V1.7` (sold as the "Mini 5"). For NRFB V0.04 hardware V1.7, use only
the [V0.04 packaging instructions](#nrfb-v004-trial-base) below. NRF V0.27 is unsupported.
**Never mix versions. A V0.05 radio accepts a V0.04 image and erases itself.**

Status (2026-12-06): `fw/` is the GPL-3 UV-5R Mini firmware vendored as it is (below). It is not
built by CI and has not been flashed. The bench runner can map the Mini's cable and back up its
codeplug and calibration over the cable (`serial.identify --assign uv5rmini=PORT`, then
`kplug.read` with `--model "UV-5R Mini"`; docs/bench-runner.md).

## The radio

From public reverse engineering (Open-UV5R-Mini's notes, used as facts only because that repository
has no licence; MM9PDY's documentation; CHIRP's UV5RMini driver). Each line is still to be checked
on our own radio:

- **MCU: JieLi AC695N** (BR23 family, JieLi's own pi32v2 instruction set, with BLE on chip). It
  is not ARM, so none of the K6 / UV-21 Rust or ATfE builds apply. Our C (the SURF core, the module
  ABI) has to be compiled with a pi32v2 compiler.
- Internal 1 MB flash inside the package, mapped at 0x01E00000. The app runs at 0x01E00100. An
  external SPI NOR holds the channels, the settings and the calibration (0xF000-0xF27F).
- **RF: a BK4819-family chip**, bit-banged 3-wire SPI. One V0.05 NRFB radio reported ID 0x4829,
  the same chip as our UV-21 Pro.
- Firmware files are JieLi `.ufw` containers (chip `AC695N`, JieLi's ENC cipher). Baofeng doesn't
  publish the Mini's stock firmware. A hash-checked third-party copy of stock V0.05 exists; it
  stays on hamlet in `~/blowfang-work/private/`, never in this repository.
- Programming cable: the Baofeng K1 USB cable (CH340). The battery's USB-C port only charges.

## The rule that matters most

**The cable update mode lives in the app, not in a boot ROM.** Stock enters it when PTT-A and the
`=` side key are held at power-on (`UPDATE...`, 9600 baud, JieLi's `uart_update` protocol; the
loader it receives rewrites internal flash 0x4000-0x7C000). An image that crashes or hangs before
it gets to its own update path can only be recovered with the case open and wires soldered to the
USB pads, which this project avoids at all costs. So every image built here must:

1. check PTT-A + `=` first, before the RF chip, the screen, Bluetooth or anything else starts,
   and go straight to the update path when they are held;
2. keep transmit off while PTT-A + `=` is held at power-on (with PTT-A held, a normally started
   radio can transmit);
3. stay inside the app area (internal 0x4000-0x7C000) and never write uboot, the VM / settings
   areas, the voice prompts or the calibration;
4. refuse to start on a board whose RF ID or version string it doesn't expect, falling back to
   update mode.

## What the backup can and can't cover (no case opening)

| What | By cable? |
| --- | --- |
| Codeplug (0x0000+0x8040, 0x9000+0x40, 0xA000+0x1C0) | yes, `kplug.read` (ident `color`, `R` reads only) |
| Calibration 0xF000-0xF27F (external NOR) | yes, `kplug.read --extra 0xF000:0xF280` |
| Stock firmware (internal flash) | no. Use the hash-checked stock file matching the factory version |
| Voice prompts / factory data (internal 0x7C000-0x94000), chip key (0xFF000) | no. Cable updates don't touch them |

## fw/: the vendored firmware

[jakegarrett13-afk/UV-5R_MINI_RADIO_MOD](https://github.com/jakegarrett13-afk/UV-5R_MINI_RADIO_MOD)
at commit `743e0c1` (build N39, 2026-11-21), GPL-3.0 ([fw/LICENSE](fw/LICENSE)). It is a C port of
the UV-5RM custom firmware's apps (bf-5rh-firmware-open, the base of our UV-21 port) and has run on
an NRFB V0.05 radio. Copied: `fw/native/` as `fw/src/`, `tools/` as `fw/tools/`, the README as
`fw/UPSTREAM-README.md`. Not copied: the prebuilt `.ufw`, which carries Baofeng's bootloader and
resources.

Upstream builds inside JieLi's AC695N soundbox SDK 3.1.0 with JieLi's Windows pi32v2 toolchain,
and packages against an image made from stock firmware. The SDK's licence isn't confirmed, so the
plan is to keep the radio code and move the build to the open
[pi32v2-llvm](https://github.com/jvitkauskas/pi32v2-llvm) (Apache-2.0 with LLVM exceptions) and
JieLi's Apache-2.0 BR23 libraries, with our own update stage. Stock-derived bytes are only ever
combined on hamlet, from Jeff's own stock file.

## platform/: the open AC695N layer (MIT)

Our own start-up (`crt0.S`, from the MIT-0 example in
[pi32v2-isa](https://github.com/jvitkauskas/pi32v2-isa)), linker script (`mini.ld`: code at
0x01E00100, RAM 0x1000-0x2BF00, nothing touched above the interrupt vectors at 0x2BF00 or the
update hand-over record at 0x2FF88), register header (`ac695n.h`, addresses from JieLi's
Apache-2.0 `br23.h` and the public Mini notes), P33 access with the watchdog clear, and GPIO with
the PTT-A + `=` chord read.

`bringup.c` is an **emulator-only** image: it has no cable update stage, so it must never be
packaged or flashed. CI (`.github/workflows/uv5rmini.yml`) builds it with the pinned pi32v2-llvm
and runs it in pi32v2-isa's simulator (MIT-0, `tools/llvm/sim.py`) with `emu_bringup.py`, a
small model of the Mini's GPIO ports and P33 interface. It checks the first watchdog clear comes
within 200 instructions and then at least every 20,000, that PB10 (power hold) goes high, and
that the update chord is seen when held and not otherwise.

## core/: the update core (MIT and Apache-2.0 sources, linked with JieLi's libraries)

The Mini has no separate bootloader for cable updates: update mode lives in the application, so
an image that fails before its own update check needs the case opened. The answer here is a
small **core** at the application entry (0x01E00100, 48 KB reserved) that is meant to change as
rarely as possible. It checks the PTT-A + `=` chord; if the chord is held, or no valid system
image follows it, it runs the cable update, and otherwise it jumps to the system image at
0x01E0C000 (header `BFSY`, entry, size, CRC). Everything else (radio, SURF, modules, later
Bluetooth) lives in the system image and can be wrong without costing the update path.

The update itself is JieLi's own code, not a re-implementation. JieLi's
[fw-AC63_BT_SDK](https://github.com/Jieli-Tech/fw-AC63_BT_SDK) (Apache-2.0, commit `fdc018d`)
ships the BR23 libraries as LLVM bitcode archives, and pi32v2-llvm's linker takes them:

| Part | From | Licence |
| --- | --- | --- |
| The download loop, loader store, hand-over record (`update.a`) | fetched at build time | Apache-2.0, closed bitcode |
| Flash driver `vm.c.o`, ENC cipher `encryption.c.o`, pins `gpio.c.o` (out of `cpu.a`) | fetched at build time | Apache-2.0, closed bitcode |
| `uart_update.c`: the cable protocol | adapted from the SDK's `apps/common/update/uart_update.c` and `update.c` | Apache-2.0 |
| `uart_poll.c`: UART1 by polling | restates the library's `uart_update_driver.c` | Apache-2.0 |
| `jl_boot.c`: the bootloader hand-off and flash set-up | restates `system.a`'s `boot_info_init` and the start of `sdfile_init` | Apache-2.0 |
| `jl_shim.c`, `core_main.c`, `crt0.S`, `core.ld`, `jl.h` | ours | MIT |

The archives are never committed; `core/Makefile` checks their SHA-256 and takes only the three
named objects from `cpu.a`. `core/NOTICE` and `core/LICENSE-APACHE-2.0` say what a build contains;
CI's artifact carries both, and a core pushed with a bench job stays inside this repository. The link closes with no undefined symbol at about 34 KB of code and
35 KB of RAM. An image that contains these libraries is not fully open source (GPL-3 code may
link Apache-2.0 code).

How it differs from the SDK's use of the same library:

- **No tasks and no interrupts.** The library's task hooks are a cooperative shim: its
  semaphore wait polls the UART. JieLi's interrupt handler is left out of the link.
- **A write guard.** Every flash write the library makes passes `sdfile_check_write_protect`;
  the core allows only the settings area (`VM`), where the library stores the loader, and counts
  refusals. The core cannot write over itself.
- **Flash routines run from RAM** with their constants. Far calls between RAM and flash need
  the linker option `-pi32v2-large-program`. JieLi's `.volatile_ram_code` runs while
  the flash controller is suspended, so nothing it touches may sit in flash. `core.ld` puts all
  read-only data except strings in RAM and the build fails if any other constant is left in
  flash (the simulator caught a compiler-made look-up table there).
- **Hand-over** is the SDK's: the record at 0x2FF88 (type 0x5A04, magic 0x5441, the cable's pins
  and baud rate, the loader's address), a copy in flash, then the P33 soft reset; the boot code
  runs the loader, which writes the image. Stock v0.27 jumps into the mask ROM instead.
- **The same image twice is refused.** The library compares the file table of the served image
  with the installed one and answers 0x97 if they are equal, writing nothing.
- **Update mode says so on the screen** (`platform/lcd.c`): white on black, `BLOWFANG`,
  `UPDATE`, the build (`CORE 1`, or `TRIAL n` with the trial image's stamp) and `READY`, or
  `FLASH ERR` if the flash is not laid out as expected. The backlight comes on after the
  picture. The panel is driven as the public GPL firmware drives it on this board (ST7735S on
  SPI1, PB0/PB1, select PB5, reset PB4, data/command on PR1 of the chip's RTC part, the
  settings flash's select PA3 held high), with SPI1 set up as JieLi's `spi_open` does it.
  Nothing in it can hang the update: a byte the SPI does not finish switches the display code
  off. The simulator's panel model checks the reset pulse and the panel's waits (the waits are
  noted and shortened there), the bus pins, every byte, and the picture against
  `core/screens/*.txt`.

### The bootloader's side

The SDK ships the bootloader too (`cpu/br23/tools/uboot.boot`), and it is the same code as the
bootloader inside the public Mini image: 8,168 bytes, three of them different (a build stamp
loaded at the entry and overwritten at once). So the library and the bootloader that reads its
record are a matched pair. Read from that file: the bootloader takes the 80-byte record from RAM
if its checksum holds and its type is not zero; failing that it looks in flash, 256 bytes below
each 4 KB boundary from the end of the chip downward, for the magic and a good checksum. It then
reads the 32-byte head at the record's loader address, checks the checksum of the loader's own
head behind it, unpacks the loader (LZ4 blocks) into RAM and starts it. Cable updates do not
rewrite the bootloader, so the one on a given radio is the factory's; whether a V0.05 radio's
matches is checked against the stock V0.05 file before any flash.

### The test (`emu_core.py`, GPL-3.0)

The linked core runs in pi32v2-isa's simulator against models of the flash chip (commands,
bus widths, status registers, busy time), the flash controller (no access while suspended),
UART1 and the P33 block, with the vendored flasher's own session logic (`fw/tools/
mini_fw_update.py`) as the host. `tools/mini_image.py` builds the test images from a public
Mini image that is fetched and never committed. It checks:

| Scenario | What must happen |
| --- | --- |
| no keys, no system image | update mode by itself, answers the flasher's ping |
| no keys, system image with a wrong checksum | the same |
| no keys, good system image | the system image starts, flash untouched |
| update (read modes 0, 2, 5, 6, 7; status registers to set or not; echoing cable; chip select on PA13) | the loader is stored in the settings area only, the record is right in RAM and in flash, the bootloader's steps above find the record and unpack the loader, the P33 soft reset ends it |
| the image already installed | refused with 0x97, nothing written |
| a damaged file, then a good one | the first is refused with an error, the second goes through |

All pass (a full update is 3.7 million instructions). What the simulator cannot show: that the
record in RAM survives the P33 soft reset on the radio (the copy in flash is the fallback), the
flash read mode and chip-select pin the factory bootloader leaves, and the CPU clock behind the
9600 baud divider. **Nothing here has been flashed, and nothing may be until Jeff says go.**
Update mode shows only the backlight so far; text on the screen comes with the first radio image.

### The trial image (`trial.S`, `make trial`, `mini_image.py trial`)

The first time the core runs on a radio should not be the time everything depends on it. The
trial image is the public GPL build (N39, known to run on V0.05 and to take cable updates at any
time) with the same core linked behind it in app.bin. Four bytes change in that firmware: its
first instruction, a call, becomes a jump to the trial's key check. With PTT-A + `=` held at
power-on the core runs as it would at the entry (the bootloader's `r0` and stack, nothing else
touched before); with the keys up the replaced call is made and the firmware starts as usual.
A core that fails on the radio then costs a power cycle, not a rescue. `mini_image.py trial`
checks every address against the base before it patches, `selftest` shows the packer rebuilds
the base image byte for byte, and the simulator runs the trial image with keys up (only the two
keys' pin registers are written before the firmware goes on), keys held, a full update to a
second trial image and a refused repeat.

A trial image with an odd stamp has a second way in, so that a bench run needs nobody at the
radio (`core/trial_auto.c`). The cable loader ends every update by leaving its result in the
hand-over record in RAM and restarting the chip. At the first start after an update that ended
in success, trial image 1 spoils that record and enters its core with no key held, once: the
next start, whatever the core did, is the firmware's again. Trial image 2, sent through that
core, has an even stamp and starts the firmware. If the record does not live through the
restart on a radio, nothing happens and the chord is the way in. The simulator runs each case:
success in the odd image (core entered, record spoiled first, a full update to trial image 2),
and a failed result, a bad checksum and the even image (firmware started, record untouched).

On the radio (2026-12-06, Jeff's V0.05, cable in, nobody at the radio after the first power-on):

| step | result |
| --- | --- |
| public build (N39) through stock's update mode | `RESULT 0x00 in loader`, 199 s, telemetry good |
| trial image 1 through the public build's listener | `RESULT 0x00 in loader`, 199 s |
| start with the keys up | the patched entry starts the firmware as before |
| first start after trial image 1's update | **our core, by itself**: the loader's result record lives through the restart; the first ping, sent 43 s after the loader's result (30 s of that the job's own wait), was answered |
| trial image 2 through our core | hand-over, bootloader, our stored loader: `RESULT 0x00 in loader`, 200 s |
| start after that (even stamp) | the firmware again, telemetry good, transmitter never keyed |

So the core's start-up, its cable update, the hand-over record and the stored loader are proven
on the radio. Later that day trial image 1 of 4dc95d6 (the first with the knob fix below) went
on the same way and came up in the core by itself; Jeff, at the radio, found the update screen
as drawn (BLOWFANG / UPDATE / TRIAL 1 / READY, lit), the knob switched the radio off, and
switching it on again started the firmware. That proves the display driver after the
bootloader (the SPI1 clock, the divider, the PR1 pin), the knob, and that the entry acts once.

The power knob. The knob feeds the radio, PB10 keeps it fed after the knob is turned off, and
PB11 reads high while the knob is off. The core holds PB10 so that an update cannot lose its
power to a bumped knob, which also meant that the knob could not switch the radio off in update
mode (the trial images up to e44e313 are like that: the battery has to come off). The
core now lets PB10 go when the knob has been off for 64 readings with no update running, takes
it back when the knob reads on, and takes it before every update. Letting go is all it does:
if the reading were wrong on some board, the knob itself keeps the radio fed and the core goes
on serving. The simulator turns the knob off and on before the ping (`--knob`).

Staging for the bench (`tools/stage_trial.py`, the bench runner's `mini.stage` step on hamlet):
it takes the trial core that CI built and tested (the artifact `uv5rmini-trial-core`, never a
full image; the build is reproducible, so a local build has the same checksum), fetches the
pinned base image, builds the two trial images there, checks each, and writes the flash jobs
(docs/bench-runner.md, "The UV-5R Mini"): the base firmware through stock's update mode, trial
image 1 through the base firmware's own listener, trial image 2 through our core, as three jobs
or as one. Every job identifies the radio before its first flash, as the runner's gate asks
(docs/bench-runner.md, "Identify before flash"): the armed base-firmware job first asks what
the radio runs now (`--now stock`: the CPS ident through `kplug.read`; `n39`: its telemetry;
`system`: the system image's report), and trial image 2 alone, for a radio waiting in our core,
starts with `mini.identify` as a recovery. CI runs the same script, compares its images with
the ones the simulator tested and checks the jobs with the runner's own check.

## system/: the first system image (MIT, with the core's Apache-2.0 cable UART)

`system/main.c` is the first of our own code that runs the radio's parts and not only the
update (images 0, 1 and 2 ran on a radio on 2026-12-06, below; image 3 added the screen grab
and was never flashed by itself). Image 4 (on a radio since 2026-12-07) is **a receiver, and a
RAM arena that takes signed modules over the cable**, so that after one flash a test is a module
sent into RAM, run once and dropped, instead of another flash. Images 4 and 5 cannot transmit
(image 6 has one guarded way, for a module's data; below), and none writes to either flash.

The source is now image 5: image 4 with the three things a module could not do for itself on
it, and nothing else (the band scan, SURF and every later idea stay modules). They are level 2
of the module table:

- **the receiver armed again for a module.** The chip takes a new frequency word only when
  receive is switched off and on through its state register (measured twice on the radio,
  `docs/uv5rmini-characteristics.md`), and image 4 kept that register from modules, so its own
  tune of about 50 ms was the only way to move: 20 bins a second. From image 5 on a module may
  write that register's two receive values (and no other value), and `hop` does the four
  writes for it, with the band switch when the frequency crosses 300 MHz;
- **a bus to the RF chip that is timed, not waited out.** Image 4 waited 60 loop passes a half
  bit (a register read 1.144 ms). Image 5 times the wait loop against the timer at its start,
  asks for 3 microseconds a half bit, then reads the chip's ID eight times and writes four
  words through the frequency register and reads them back; if one is wrong the bus stays as
  slow as it was. The report says which: `bus=` is the wait in loop passes (hex, `3C` the slow
  one) and `bop=` a register read in microseconds as the image timed it;
- **the cable while a module runs.** `BFID`, `BFRS` and, while no block of pixels is open,
  `BFSG` are answered from the module's `poll` (the report says `mod=5`), so a module's screen
  can be grabbed and the radio's state read without ending the module.

The source is now image 7. Image 6 was image 5 with **a guarded transmitter for a module's data
and tones** (level 3 of the module table), asked for by Jeff on 2026-12-07 so that data can pass
between a K6 and this radio (`mod/link.h`, below). Image 7 (level 4) adds **the radio's own
numbers** (`system/cal.c`): the battery in every report, and the factory's calibration, read
from the settings flash, whose low-power bias becomes the most a module may ask of the
amplifier. The image itself never keys for its own ends. All of the gate is in `system/rf.c`,
which stays the only file that writes the chip:

- `api->tx_on(max_ms, pa)` keys up where the receiver is tuned, and **only from 430 to 450
  MHz**. The image writes the frequency again from its own word, and while keyed a module
  cannot write the frequency, the deviation or the chip's state.
- **The microphone is never on the air.** The state is 0xC3FA, the stock firmware's state for
  its tones, with the microphone's converter off. A module makes the modulation: the chip's
  data modem and its tone generator.
- **The power.** `pa` 0 leaves the power amplifier, the board's transmit switches and PR0 off:
  only what leaks from the chip goes out, enough for a bench. `pa` 1 and up switch the UHF
  transmit path in, in the stock order, with the amplifier's bias at `pa`. Image 6 clamped
  it to 0x20 (`MM_TX_PA_MAX`), which turned out to be under the amplifier's turn-on point:
  steps 1 to 32 all read alike. From image 7 on the clamp is **the radio's own low power**:
  the bias the factory stored for the stock firmware's LOW power on that frequency
  (`api->tx_pa_max()`; 0xB4 on 70 cm on our radio, where full power is 0xF5 to 0xFA with
  another gain byte), so a module never gets more out of the amplifier than the stock
  firmware's low power does. A radio whose calibration cannot be read or believed (a place
  the factory left at 0x00 or 0xFF, or a low power over the full power) stays at 0x20.
  Finding a frequency's byte in the factory's tables, believing it or not, and making
  register 0x36's word of it is shared code, `c/common/bk_power.c` (the UV-21 Pro keeps its
  tables in the same layout; its host test runs both radios' tables as they were read).
  Measured on our radio with this gain byte: only the chip's leak up to bias 72, the
  amplifier on between 72 and 88, and about 11 dB more from 88 to 180.
- **A low battery keys with the amplifier off only** (image 7 on; Jeff's rule, 2026-12-07).
  The image reads the battery at every key-up that asks the amplifier (`pa` 1 and up), and
  under 6.31 V (6,310 mV on the stock firmware's scale: its own low-battery mark, where its
  icon starts to blink) it refuses, `tx_on` answers -3, before a register is touched. `pa` 0
  keys as ever. A converter that does not answer counts as a low battery. The reading is the
  battery at rest, a moment before the over; an over under way is not cut short.
- **What keying changes is put back** (image 7 on): the deviation and the sub-audio register
  (0x40, 0x52) are written again as they were before the key-up.
- **The time.** At most `max_ms`, clamped to the transmit timeout (image 16: 30 s unless
  SETTINGS says otherwise; 10 s, fixed, up to image 15). Everything a module can call looks at the
  clock first and keys down when the time is up; `tune` and `hop` key down; the image keys down
  when the module returns. A module that hangs keyed is ended by the watchdog after 4 s, and
  the first things the image does to the radio when it is back are PR0 low and the chip's
  reset.
- The speaker stays off while keyed. After `tx_off` the receiver listens again where it was.

Identification is the module's: `mod/link.h` ends every over with AG7EW in Morse, and the
simulator checks that it does. The simulator's chip model fails a run on any write outside
these rules (`emu_system.py`, the top of the file), `--tx` walks the gate's edges with
`mod/txtest.c` (and again with `--no-cal`, a settings flash with nothing in the calibration's
places), `--link` checks one over of the link, `--sweep` the link's power sweep, which must end
with the step that reaches the image's most, and `--tx-hang` the module that hangs keyed. `txtest.c` and the keyed build of `hang.c` key without identifying, so they are for the
simulator only and their builds say so.

| | |
| --- | --- |
| screen | `BLOWFANG 7` / the frequency (`440.8500` at the start; `RF` and register 0 when the RF chip is not a BK4829) / the level in dBm and `SHUT`, `OPEN` (the squelch) or `MON` / `UP DN MENU`, or the key that is down by name (`KEY MENU`, `KEY 6`, `KEY SIDE`, `KEY MANY`) or `PTT A`, `PTT B`, `PTT AB` |
| keys | UP and DOWN: 25 kHz, again and again while held. MENU: monitor (the speaker on whatever the squelch says). EXIT: back to 440.8500 |
| cable, 9600 baud | one line at the start, at every change of the keys, and in answer to `BFID`: `BFSY 7 rf=4829 r30=BFF1 spi=41BB07FF hz=440850000 lv=06C sq=0 mon=0 tune=1 tkf=0 bus=09 bop=240 ms=1157 wd=1C mod=0 key=FF ptt=0 lcdfault=0` (`tools/mini_system.py` explains every field; images 0 to 2 said other fields, which it still reads). Image 7 adds `bat=731 mv=7949 cal=1 nor=C46015 pam=B4`: the battery's divider through the converter (ten bits) and the same in millivolts on the stock firmware's scale (43.5 mV a count of its 8-bit number, so 87/8 mV a count here; a two-cell pack; not yet checked with a meter), whether the factory's amplifier tables were read from the settings flash, that flash's ID, and the most a module's transmission may ask of the amplifier where the radio listens. Images after main 7311f95 end the line with `icrc=7632`: the CRC-16 of the running image's body from its own head in the flash (bytes 12 and 13 of the system.img that was flashed), so the line tells which build runs even when the image's number stays the same |
| `BFTU` and a frequency in Hz, `BFMO0`/`BFMO1`, `BFRS` | tune (18 to 660 MHz), monitor off and on, and a short line for measuring: `BFSY 6 rx hz=440850000 lv=0A5 no=20 gl=05 sq=1 ms=1234` (the level, the chip's noise and glitch readings, the squelch). A signal generator and a script measure the receiver with nobody at the radio |
| `BFSG` | the screen as the panel holds it, in the shared screen-grab lines (`c/common/scrgrab.h`: `scr 1 128 128 1 256 8`, sixteen bands of eight rows packed with LZ4, a CRC-32 over all rows), about 150 lines and ten seconds for a screen of text. The image keeps no copy of the screen: it sets the window to one row at a time and reads the row back through SPI1 ("read memory", nine idle bits, three bytes a pixel, as the radio showed image 2) |
| `BFML`, `BFMD`, `BFMR`, `BFMX` | a RAM module: see "mod/" below |
| `BFUP` | answered with `BFSY 7 restart`, then a restart into the update core, with no key held |
| knob | off lets the power hold go, as in the core |

**It cannot key the transmitter.** `system/rf.c` is the only file that writes the RF chip: its
state register (0x30) gets idle and the two receive values and nothing else, the power
amplifier's register (0x36) only its idle value, the chip's two pins that switch this board's
transmit paths are always written driven and low, and PR0 (high only while the stock firmware
transmits) is driven low once. The simulator's model of the chip fails a run on any other
write. Time comes from timer 2 counting the 24 MHz crystal over 512, read by polling (`tick.c`;
the report's `ms=` lets the PC check the rate on a radio, `tkf=1` says the timer did not count).

Images 0 to 2 were there to find out, and did (`docs/uv5rmini-characteristics.md`): our code
reads the RF chip, the key matrix and both PTTs read as the public firmware's source says, and
the panel answers a read through SPI1. For the record, how image 0 asked the panel:

The panel has one data line, the one it is written
through (PB1); the image switches SPI1 off, sends the "read ID" command by hand, lets PB1 go and
clocks 25 bits, sampling PB1 and PB2. `lcd1` and `lcd2` are those bits; `1FFFFFF` is a pin
nothing drove.

On the radio (2026-12-06, image 0 in trial image 1 of 324fae3, nobody at the radio): the image
went on through the public firmware's listener (`RESULT 0x00 in loader`, 199 s), was started by
the trial core at the first start, and answered `BFID` on the first try:

    BFSY 0 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF key=FF ptt=0 lcdfault=0

So the whole chain to our own code works with no hands, our code reads the RF chip (and the
chip keeps the registers the firmware before left: 0x30 is the public build's receive state),
and no key reads as down at rest. The display did not answer the hand-clocked read on either
pin. Image 1 adds three probes to tell "nothing answers there" from "the command never left
the chip": `loop` (PB0 and PB1 driven and read back with SPI1 off), `id1` (command 0xDA by
hand, no idle bit) and `spi` (the command sent through SPI1 as the display code sends it, then
SPI1 switched to receive on its one data line, as JieLi's `spi.c` does for such a read).

The way back was run the same day (job `6-back.json`, nobody at the radio): image 0 gave its
report again, answered `BFUP` with `BFSY 0 restart` and reset the chip; 13 s later the public
firmware's telemetry was silent and our core answered the update ping on the first try, took
trial image 2 (`RESULT 0x00 in loader`, 200 s), and the public firmware's telemetry answered
after it. So the request record our own code leaves in RAM lives through the P33 soft reset on
the radio, and the round trip (public firmware, our image, our core, public firmware) is all
cable. Image 0's screen was seen at the radio before that and was as drawn.

Image 1 went on the same way that afternoon (trial image 1 of 97638fb, 199 s) and said:

    BFSY 1 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF loop=A key=FF ptt=0 lcdfault=0

- `spi=41BB07FF`: **the panel answers a read through SPI1.** JieLi's way of receiving on the
  one data line works here. The answer is one bit of 0 and then `83 76 0F`. That is `7C 89 F0`,
  the ID the UV-21's panel gave, with every bit turned over, which made us ask whether reads
  come back complemented here (image 2, below: they do not).
- `loop=A`: with SPI1 switched off, PB0 and PB1 read low whether they are driven high or low
  (image 2, below: so does any output pin).

Then the key watch (`7-keys.json`, a person at the radio, about 40 s of pressing): every key
and both PTTs once, each read as one clean press and release, 23 inputs in all.

| on the radio | keys, left to right | what the scan reads |
| --- | --- | --- |
| top row | VFO/MR, minus, A/B | direct keys D3, D2, D1 |
| second row | MENU, up, down, EXIT | column 0, rows 3, 2, 1, 0 |
| third row | 1, 2, 3, star | column 3, rows 3, 2, 1, 0 |
| fourth row | 4, 5, 6, 0 | column 2, rows 3, 2, 1, 0 |
| fifth row | 7, 8, 9, hash | column 1, rows 3, 2, 1, 0 |
| side | upper PTT, lower PTT, the side key | PTT-A (PA4), the second PTT (PA12), direct key D0 |

That is, position for position, the key table of the public firmware (`fw/src/mini_app.c`).

Image 2 asked the display for more, all through SPI1: the ID again sampled on the clock's other
edge (`spr`) and with SPI1 on two data lines, so that what comes in is what its input pin PB2
sees (`bid`); "read MADCTL", "read pixel format" and "read power mode" (`mad`, `col`, `pm`: we
wrote A8 and 05 ourselves); and three pixels written red, green and blue at the first corner
and read back with "read memory" (`px`), which is the read a screen grab needs. `loop` tests
the panel's select pin PB5 too, which SPI1 never owns. The screen is drawn again after the
probes, and it names the key that is down.

Image 2 on the radio (2026-12-06 23:36Z, job `8-next.json`: image 1 answered `BFUP`, our core
took trial image 1 of 049b42e in 200 s, image 2 started; one system image to the next with the
public firmware never running, and nobody at the radio):

    BFSY 2 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF spr=41BB07FF bid=FFFFFFFF mad=A8FF col=05FF pm=9CFF px=007C0000027E0200007C7C loop=2A key=FF ptt=0 lcdfault=0

- `mad=A8FF col=05FF pm=9CFF`: **a read brings back what was written.** Nothing is
  complemented, so `83 76 0F` is simply this module's ID (the UV-21's panel says `7C 89 F0`).
- `px`: **pixels read back.** Nine idle bits, then `F8 00 00`, `04 FC 04`, `00 00 F8` for the
  red, green and blue we wrote: three bytes a pixel, each colour's six bits in a byte's top
  bits, as on the UV-21's panel (red's and blue's sixth bit is green's lowest), and the read
  goes round inside the window. So a screen grab needs no copy of the screen in RAM here.
- `spr` equals `spi`: the clock edge SPI1 samples on makes no difference at this speed.
- `bid=FFFFFFFF`: the panel's line does not reach PB2; reads are on PB1, SPI1 on one line.
- `loop=2A`: PB5 reads low too when driven high, so the input register does not show a pin
  that is an output. `loop` therefore never said that SPI1 keeps PB0 and PB1; why a read
  clocked by hand gets no answer is not known, and nothing needs it.

How it gets onto a radio without risking the update path: it rides in the trial image. The
trial core is linked at 0x01E40000 and looks for a system image 48 KB further on, at 0x01E4C000
(`make -C system trial`; `mini_image.py join --trial CORE SYSTEM OUT` makes the blob that
`mini_image.py trial` and the staging script take in the core's place). The entry rules of a
trial image are then:

| at the start | what runs |
| --- | --- |
| PTT-A + `=` held | the core's update mode |
| first start after an update, odd stamp | the core, which starts the system image if its head and checksums are good, else update mode |
| the system image asked for it (`BFUP`) | the core's update mode, any stamp |
| anything else | the public firmware |

The system image asks by leaving a record like the cable loader's in RAM, with a result of its
own (0x5AB1, `core/jl.h`), and resetting the chip; the trial's entry takes it once, as it takes
the loader's success. So a system image under test runs once per flash, a power cycle always
gives the public firmware, and the next flash needs nobody at the radio either way: through the
public firmware's listener, or after `BFUP` through our core. The core at the real entry takes
the same request (it is how a later image will offer "update" in a menu).

The test (`system/emu_system.py`, GPL-3.0 like the core's harness, which it builds on): from the
bootloader's hand-off with the loader's success record in RAM, through the trial entry and the
core into the real system image, against models of the RF chip's bus, the key matrix and the
panel's reads, and timer 2. It checks the report line, six screens (`system/screens/`), a matrix
key, a direct key, both PTTs, two keys at once, `BFID`, the receiver (the stock start table
value for value, UP held up to a frequency where the model hears a signal: the level, the
squelch, the speaker's pins in their order; the other band over the cable and its band pin),
a screen grab (`BFSG`: the lines are decoded with `tools/screen_grab.py` and compared with the
panel model's glass, pixel for pixel), the RAM modules (below), the knob, then `BFUP`: the
record, the reset, and after the reset, with the same RAM, the core in update mode answering
the flasher's ping.
It also counts the instructions between the watchdog's feeds: at most 250,000 (the core takes
the system image's checksum in 2 KB pieces with a feed after each; in one piece, as up to image
2, the stretch grew with the image, 477,000 instructions for image 3).
The panel's model is the radio as measured: no answer to a read by hand, an input register that
does not show output pins, and through SPI1 the answers image 2 got, which the harness compares
with its model before every run. Shorter runs cover a board whose panel answers every read plainly, on both pins,
a panel that answers nothing, an absent RF chip and a cable that echoes. The models are our
reading of the board; the radio has the last word.

On the bench (`tools/mini_system.py`, the runner's `mini.system` step): `"ask": "id"` reads the
report line, `"ask": "update"` sends `BFUP`, `"ask": "tune"` with `"hz"` tunes, `"ask": "rx"`
reads the level, `"ask": "mod"` runs a RAM module (below), `"ask": "grab"` sends `BFSG` and passes when the
screen came whole with a good CRC (its lines are in the run's `mini-system.out`;
`python3 tools/screen_grab.py mini-system.out -o screen.png --scale 3` draws them, and
`mini_system.py PORT grab screen.png` does both at once). When the staged blob carries a system image the
staging script writes `5-system.json` (trial image 1 through the public firmware's listener,
then the report), `6-back.json` (report, `BFUP`, trial image 2 through our core, the public
firmware's telemetry) and `7-keys.json` (`"ask": "watch"`: armed for up to 40 minutes, it
writes down the lines the image says while a person presses each key, which gives the key
map; the radio is lit and says `PRESS KEYS`, and both PTTs held together end the watch).
`8-next.json` goes from one system image to the next without the public firmware in between:
report, `BFUP`, trial image 1 of the new build through our core, the new image's report.

### Image 10: straight to the arena, a launcher, apps in the settings flash

Asked by Jeff on 2026-12-12: the radio starts in `0 ARENA` (the receiver, taking RAM modules over
the cable as before), and MENU held a second, from anywhere, opens a launcher of apps kept in the
radio's own 2 MB SPI flash.

**Every power-on.** A trial image stamped 5 (odd, plus `TRIAL_BOOT_SYSTEM`, `core/jl.h`) starts
the system image at every power-on, not only after an update (`core/trial_auto.c`). The ways
back need no tools: EXIT held at power-on starts N39, and the trial entry leaves a `BOOTING`
record (0x5AB3) in RAM that the system image wipes once it has run three seconds, so an image
that dies or hangs into the watchdog before that leaves the record, and the restart after it
starts N39 once. Stamp 1 takes no notice of that record. Staging: `stage_trial.py --boot` makes
`trial5-SHA.ufw` in trial image 1's place.

**The launcher.** MENU held a second opens it, on the image's own screen or inside a running
module (the image keeps MENU from the module, asks it to stop, and opens the launcher when it
has ended); held again it closes. `0 ARENA` and every kept app are listed with a white bar on
the pick; UP and DOWN move it, a short MENU runs the pick, a digit runs that app, EXIT or `0`
goes back to `0 ARENA`. A short MENU on the arena screen is the monitor, as before.

**The store** (`system/store.c`): the upper megabyte of the settings flash (0x100000 on; N39
keeps below it), seven places of 128 KB. Before its first write the store checks that the
megabyte is blank (or already carries its mark) and writes nothing to a flash that is neither.
A place holds a 32-byte head (`BFAP`, the module's length, a name of up to 10 letters, a CRC),
the module as it came over the cable (signed: the key is checked when it is kept and again
every time it runs; the replay rule's serial is not, so a kept app runs again and again), and
optionally a data blob behind it (`mini_mod.py data`: `M5D`, length, serial, data, SipHash tag
with the same key), which the app reads with `api->app_data` (module level 7). Cable words:
`BFMS n NAME` keeps the module just loaded (or a data blob for app n), `BFMZ n` wipes a place,
`BFMQ` lists the places, `BFMA n` runs app n. Refusals: -4 a bad tag, -7 a flash that is not
the store's, -8 a flash error, -9 a read-back that differs, -10 no app there, -11 too big,
-12 data there already. Bench: `mini_system.py PORT store N NAME FILE [DATA]`, `PORT apps`,
`PORT app N [SECONDS] [stay]`, and the runner's `mini.system` asks `store`, `apps`, `app`.

The apps (Jeff's list): 1 SURF (`mod/surf.c`, the SURF_FFT build), 2 RAGTIME (`mod/chatimg.c`, the
keyboard chat on 440.850), 3 SOTTO (`mod/hsduplex.c`: the headset both ways, half duplex, with
the image's own squish encoder). SOTTO would not fit the arena as one module with the decoder's
constants in it (~36 KB of codebooks); it keeps them out of its image instead (`#pragma clang
section rodata=".mm_ovl"`, linked behind the statics by `mod/module.ld`; `mini_mod.py build --ovl
FILE` writes them out) and they go to the radio as its data, read into place before each heard
talk is decoded; while a talk of ours is coded the same place holds the encoder's state. Its
image is 30 KB, its statics 16.5 KB, the shared place 35.7 KB, and 7.7 KB of the arena are left.

The simulator (`--apps`) keeps two apps and a data blob, walks every refusal, runs the apps
by `BFMA` and from the launcher, stops one with MENU held, and wipes one; `--nor-dirty` gives a
megabyte that is neither blank nor the store's. The core's harness runs stamp 5 at power-on,
after a `BOOTING` record, and with EXIT held.

### Image 16: the transmit timeout

Asked by Jeff on 2026-12-24 ("transmission length should be checked as a timeout timer in the
Preference module for all radios"). SETTINGS has a third row, TX TIMEOUT: 15, 30, 45, 60, 90 or
120 S, default 30 S. It replaces the fixed 10 s: `tx_on` keys for at most this long, whatever a
module asks (`rf_tx_limit`). The plan for every radio is in `docs/tx-timeout.md`.

- The setting is `PREF_TOT` (`c/common/prefs.h`), 15 s steps, 1-8, never off. It sits in a sixth
  byte of the preferences record (an older record reads 0xFF there: the default).
- A module that sends for longer than 15 s reads it first (`setting(PREF_TOT, -1, 0)`) and fits
  its over, with the AG7EW at the end, inside it.
- A module asked to stop while it transmits still gets at most 12 s to finish, as before: that
  limit no longer follows the longest transmission.
- On the radio since 2026-12-25: `mod/totprobe.c` (amplifier off, AG7EW all through) asked for
  130 s and was keyed down at 30.03 s.
- `mini_system.py PORT update` stops a running module first: the image takes the update word only
  once no module runs, so under the idle SAVER it got no answer.

### Image 15: the screensaver in seconds, and a locked key wakes it

Asked by Jeff on 2026-12-19 after a day with image 14 ("Seems like the Mini isn't dimming its
backlight"; "I didn't realize the timeout on the saver was so long"; "if the screensaver is on,
pressing a button should show the screen. Right now the screen gets locked and the display
remains dark until you press unlock"). He chose one SAVER row and no separate backlight
timeout: SAVER 10 S, 20 S, 30 S, 60 S, 5 MIN, 10 MIN or ALWAYS ON, default 30 S. The screen
goes dark (backlight off, panel asleep: the SAVER app, `mod/saver.c`) and any key wakes it,
locked or not.

- The setting is a new id, `PREF_SAVER_10S` (`c/common/prefs.h`): tens of seconds with no key
  nor cable word, 0 never, 1-60. It sits in a fifth byte of the preferences record (an image 14
  record reads 0xFF there: the default). Image 15 refuses image 14's `PREF_SAVER` minutes, and
  the SETTINGS app (`mod/settings.c`) shows whichever row the image keeps, so the same app runs
  on both images.
- A key the keypad lock drops while the idle clock's SAVER app runs stops that app (the lock
  stays; the screen shows). Every module also sees such a key as `MM_KEY_LOCKED` (bit 10 of
  `keys()`, low byte none): enough to wake a dark screen, never to act on.
- PIGALARM (`mod/pignus.c`) owns the screen while it relays, so the idle clock never starts
  SAVER there; it reads the setting and goes dark itself (`mod/mm_dark.h`, shared with
  `saver.c`), waking on any key, PTT or `MM_KEY_LOCKED`.

Image 15 is 178,756 of 179,740 B.

### Image 14: the preferences, the auto-lock and the screensaver's start

Asked by Jeff on 2026-12-19 ("Let's get our new base image into the Mini, too": the K6's level
18 base; "Does the Mini also need a preferences module built?"). One preferences table for every
radio (`c/common/prefs.h`): the Mini keeps two, the keypad's auto-lock (seconds with no key
before it locks again, 0 off or 5-120, default 10) and the screensaver (minutes with no key nor
cable word before the image starts the app named SAVER from the settings flash, 0 off or 1-60,
default 10). They live in four bytes in slot 0's second sector of the settings flash (`store.c`
`store_prefs`: seconds, minutes, "PF"; a store claims the megabyte first, as an app does), read
at every start. Holding * 3 s still toggles the lock whatever the setting says.

Modules reach them through module level 8's `setting(id, value, save)` (`mod/mini_mod.h`), the
K6's call: -1 reads, 0 or more sets at once, save stores both (8 stores a power-on at most). The
SETTINGS app (`mod/settings.c`, built `--level 8`, kept in the launcher) is the shared menu
(`c/common/prefs_menu.h`, the K6's SETTINGS uses it too) on the Mini's four lines: the chosen
row, its value, MENU NEXT, EXIT SAVE.

**Room.** Image 13 left 132 B in the trial place. The image's own C is now built `-Oz` (screens,
cable words, store, keys, setup, and `bt.c`'s shim around JieLi's controller, whose `bt_run`
alone drops 1,159 B with its helpers kept out of line); the encoder and the cable's receive
path stay `-Os`. Image 14 is 178,712 of 179,740 B.

The simulator's `--settings` run takes the app through UP, MENU, DOWN and EXIT and checks the
record in the flash model.

### Image 13: the shared module checks and the permanent watchdog

Asked by Jeff on 2026-12-17 ("a Mini flash with a SPI module and module selector using MENU,
hopefully using common code"). The launcher and the store are image 10's; image 13 moves what
they share with the other radios into `c/common`, and brings the Mini under the watchdog rule
every blowfang base now follows (docs/watchdog.md, Jeff 2026-12-17).

**Shared checks.** The store checks a kept module with `mc_tag` (`c/common/mod_core.c`: the
head and the SipHash tag, without the replay rule) and a data blob with the shared streamed
SipHash (`mc_sip_init`/`mc_sip_feed`/`mc_sip_end`), in place of its own copies; `mc_check` and
`mc_siphash` are built on the same two. `cal.c` reads the factory table through the store's
SPI routine (`store_nor_in`) instead of its own inline one. Together 600 B smaller.

**The watchdog** (`c/common/wdog.c`, the K6's supervisor). P33's watchdog runs at 4 s from the
image's first lines (as JieLi's start leaves it on this radio), and only the supervisor feeds
it, every 32 ms at a clock read (`system/tick.c`), while the context running now checks in:
the main loop as it goes round, a store or a screen grab at each piece done, and a running
module at every module API call except `ms`, `ticks` and `delay_us`. Quiet for 13 s, the
image says `BFSY 13 wdog late mod|base|busy MS` and restarts at once; a module's record makes
the next start say `mod hung` with its serial, as before. A CPU that reads no clock at all
meets the hardware's 4 s. The waits (`tick_delay_us`, the LCD's, the cable's line out) no
longer feed; the core's own `uart_poll.c` and `lcd.c` keep feeding as they did, so `core.bin`
is the same bytes (the image builds them with `-DUART_TX_START` and `-DSYS_DOG`). The register
is set once at the start, no longer for each module, and put back as found before the update
core. Trial slot: 179,564 of 179,740 B.

On the radio since 2026-12-18 02:06Z. Hang tests (job `mini-dog13-b`, 07:47-07:48Z, `mod/doghang.c`
and `mod/hang.c`), each by `mini.system` `"ask": "mod"`:

| module | what it does | on the radio |
|---|---|---|
| `doghang.c -D DOGHANG=3` | checks in by `api->poll` every 5 s (longer than the hardware's 4 s) for 30 s | left alone, returned `0x600D` after 30.0 s |
| `doghang.c` | spins on `api->ms` (a clock read, no check-in) | restarted 13.9 s after it began (13 s quiet), `mod hung`, image back up |
| `hang.c` | spins calling nothing | restarted about 5 s after it began (the hardware's 4 s), `mod hung`, image back up |

The store kept its four apps through both restarts.

## mod/: RAM modules (MIT)

A module is a small C program for the running system image: `mm_main(api, ram, ram_len)` with
the table of calls in `mod/mini_mod.h` (the BK48xx prefix every BLOWFANG radio's modules share,
`c/common/radio_api.h`: say a line, clocks, read and write an RF register, tune; then this
radio's: poll, the keys, the speaker, the image's text screen, filled blocks and blocks of
pixels on the 128 x 128 glass). It is sent over the cable into 88 KB of RAM at 0x10000 (the
arena, `mod/mm_arena.h`), checked, run once and dropped. Nothing is flashed, and the next
restart forgets it.

| | |
| --- | --- |
| build | `python3 tools/mini_mod.py build mod/hello.c -o hello.m5u`, with the pi32v2 compiler (`--level 2` for a module that needs image 5's calls, `--level 3` for image 6's transmitter: an older image then refuses it with -102 instead of running it into a call that is not there). A module is linked for the arena's address (`mod/module.ld`), so, unlike the other radios' modules, it may have statics that change; `mod/mm_crt.c` clears them and the rest of the arena |
| image | `c/common/mod_core.h`'s: a 16-byte header (magic `M5M`, code length, entry, serial), the code, an 8-byte SipHash-2-4 tag under the radio's 16-byte module key. `build` writes it unsigned (serial 0, a tag of zeros) |
| key | The system image is built with a placeholder where the key belongs and refuses every module while it is there (`mod no -5`). `tools/stage_trial.py` writes the key in when the image is staged for a flash on hamlet (`mini_image.py key`, which also makes the system image's checksums right again), and `mini_system.py PORT mod FILE` signs a module with the same key file and the time as its serial. The key is in neither the repository nor CI: CI's tests use a test key |
| cable | `BFML llll` (the length), `BFMD oooo hex.. cccc` (up to 128 bytes for an offset, with their CRC16; each line is answered `BFSY 6 md ooooo ok` before the next is sent, and a line sent twice is taken once), `BFMR` (check and run: `BFSY 6 mod run ssssssss`, the module's own lines, `BFSY 6 mod end rrrrrrrr`), `BFMX` (ask it to stop). Refused: `BFSY 6 mod no -1` not all there, `-3` header, `-4` tag, `-5` no key in this image, `-6` its serial is not newer than the last one run since the image started |
| the chip | a module's register writes go through `rf.c`, which refuses the pin, power amplifier and power registers (0x33 0x36 0x37) for a module, and of the state register (0x30) everything but its two receive values (image 4 refused that register whole). `api->tune` moves with the audio off, every register of a tune and a 30 ms wait; `api->hop(hz, settle_us)` (level 2) writes the frequency and arms the receiver again, and the wait is the module's to choose. `api->tx_on(max_ms, pa)` and `api->tx_off()` (level 3) are the guarded transmitter above. When the module returns the image keys down, tunes back to where it listened and redraws its screen |
| a module that hangs | (Images 4 to 12. Image 13 keeps 4 s from its start and adds the supervisor: see "Image 13".) Before a module runs, the image sets the watchdog to 4 s and leaves a record where the update core looks (`UPDATA_AGAIN`, `core/jl.h`) with the module's serial and the watchdog's register as it was found. A module that runs long calls `api->poll` (it feeds the watchdog); one that neither returns nor polls is ended by the watchdog, the trial's entry and the core start the system image again instead of the public firmware, once, and the image says `BFSY 6 mod hung ssssssss`. The record is taken away when a module returns and when the knob switches the radio off. The watchdog is put back as it was found when a module returns, and from the record after one was ended, so that the update core and the loader behind it meet the watchdog they met in every update so far |

`mod/hello.c` says who it runs on, reads the RF chip, tries a register write that must be
refused, tunes away, and draws; `mod/hang.c` loops forever to prove the way back.
`mod/levels.c` is the first module with a job to do: for sixty seconds (`-D LV_S=n` for
another count) it says once a second the lowest, mean and highest level where the image
listens, with the chip's noise and glitch readings and the squelch bit, and counts along on
the screen. The cable tool stamps each of a module's lines with the UTC time it came, and the
bench runner can run a module in the background of a job, so a Pluto send at set gains
(`pluto` `steps`, which writes down its own times) lines up with the levels the radio read:
the receiver's level scale and floor, with nobody at the radio. `mod/batt.c` reads the
battery: the board's divider on PB3 through the chip's converter (channel 6), sixteen times,
and says one line, `batt raw=731 n8=182 mv=7949 min=730 max=732 n=16` (`n8` is the number the
stock firmware compares with the six thresholds in the calibration at 0xF200; `mv` is `raw`
in millivolts on the stock firmware's scale, `MM_BATT_MV`). It keys nothing and runs a tenth of a second, so the bench can
ask it between other jobs (`emu_system.py --batt` runs it against a model of the converter).
`mod/cal.c` reads the factory's calibration from the settings flash, which shares SPI1 with the
display: the chip's ID, then 0xF000 to 0xF27F twice, said sixteen bytes a line
(`cal f080 ...`, `cal end n=640 same=1 sum=....`). `platform/setflash.h` is the reader, for a
module and for the image: the ID command and the read command and no other, so nothing in it
can write that chip (`emu_system.py --cal` runs it against a model of the flash that fails the
run on any other command, or with the display selected too).
The simulator
(`system/emu_system.py --modules DIR --module-key HEX`) runs both from RAM: hello loaded line by
line and run, then refused when sent again (its serial), when signed with another key, and when
a part is missing; a line with a wrong bit is not taken; the module that hangs is ended by the
model's watchdog, the restart is followed with the same RAM, and the image must come back up,
say which module it was, and run hello again. The level module runs for two seconds by the
model's timer and must leave its screen as `system/screens/sys5-levels.txt`. An image without
a key must refuse
(`--modules` alone).

On the radio (2026-12-07, [docs/uv5rmini-characteristics.md](../../docs/uv5rmini-characteristics.md)):
code runs from this RAM (`hello` ran and returned), the watchdog's register holds `1C` when
our image starts (running, 4 s), and RAM lives through a watchdog reset: the module that hangs
was ended and our image was back up by itself 6.7 s later, saying which module it was. A
module that hangs costs no flash. `mod/hop.c` asks whether the receiver follows the frequency
registers alone, against a steady carrier (it does not), and times the bus. `mod/regs.c` reads every register of the RF chip (with
`-D RG_RETUNE`, again after a fresh tune), for looking at what the chip does on the radio.

`mod/scan.c` is the K6's fast two-stage sweep (its "ultra scan": [docs/k6-scan.md](../../docs/k6-scan.md))
on this radio. The sweep itself is the K6's module source, `c/k6/mod/scan.c`, included as it
stands: for each bin a tune, a read 1.5 ms later while the level still climbs, a look at that
bin's own floor, and only for a bin that stands out the wait for the settled level, a narrow
search for the carrier's middle, and a place on a list of ten signals that are looked at
again every 100 ms. The Mini's file gives it this radio's calls (`hop` to move, the keys, a
static block for its list), sends its lines on to the cable as they are, and puts three of
them on the screen: `350 BIN-S` (the last sweep's bins a second), the newest signal and its
level, and `KEY ENDS` (any key, either PTT or the cable's stop). The same module finds out at
its start whether it runs on image 5 or on image 4, where the image's tune is the only way to
move: there it sweeps at about 20 bins a second and its last line says so
(`uscan fast=0 slow=833 level=1`). `tools/mini_scan.py patch` sets a built module up for a
band with the K6 tool's parameter block (`70w`, `2m`, or `LO-HI/STEP` in MHz and kHz; 2,048
bins in all), `decode` reads a run, and `host` runs the C on the PC against a made-up band.
The simulator runs it on the real image over sixteen bins round the model's signal
(`emu_system.py --scan`): it must find that signal on its frequency at its level, show it,
and never move with the image's tune.

`mod/ble.c` is Bluetooth LE as a RAM module, with nothing flashed. The AC695N has its own
Bluetooth radio, and JieLi's controller for it is one of the SDK's Apache-2.0 archives
(`btctrler.a`, fetched at the pinned commit like the core's libraries and never committed).
`mini_mod.py build --jl-lib btctrler.a --jl-lib cpu.a:p33.c.o` links it behind the module.
The module's own C is then built as bitcode too, so the link-time optimiser sees the
controller's build choices (`config_btctler_*`: LE only, advertiser and slave) and drops
classic Bluetooth. What is left is about 30 KB of code, with 56 KB of the arena spare for the
controller's heap. JieLi runs the controller as a task of its RTOS, and the system image has
none, so the module gives it what it asks for, cooperatively:
- **Task and queue.** The controller's task loop is called once and left by `esc_out`, which
  unwinds to `esc_run`. Its queue is a ring in the module, and waiting on that queue is where
  the module does its own work: timers, the cable, keys and the host's steps.
- **Interrupts.** The controller asks for its two interrupts with `request_irq`. They go into
  JieLi's fixed table at RAM 0x2BF00, which the image leaves alone because it runs with
  interrupts off. Every other interrupt is held off while the module runs, and all of them are
  put back as they were at the end. The CPU takes an interrupt only with two gates in `icfg`
  open: bit 9, which `cli` and `sti` move, and bit 8, which only a write to `icfg` moves. Our
  core shuts both at its start, so the module opens bit 8 for its run and shuts it again. The
  first runs on the radio did not, and no interrupt ran: the radio still advertised, because the
  Bluetooth hardware repeats that by itself, but a connection request went unheard and the
  advertising stopped. The `ble irq` lines count the interrupts served and show `icfg`.
- **No API call from a handler.** The image's functions are written for one caller, the
  module's own loop. Its clock (`system/tick.c`) reads the timer and then its own last reading;
  a handler that asks the time between the two leaves the loop with a difference just under a
  whole turn of the timer's 16 bits, and the clock gains 1.4 s at once. JieLi's radio code calls
  `delay()` from its handlers, and the shim's `delay()` fed the watchdog by the clock, so on the
  radio (12-07) the clock made that jump 0.9 s into a link. Inside a handler the shim now calls
  nothing of the image, and `ck=` on the `ble irq` line counts those asks. The controller's
  timers do need the time in a handler (it restarts the link's supervision timer at each
  packet), so the module keeps a clock of its own from the same timer's count, read with
  interrupts held. `gap=` on the `ble why` line counts steps of the clock of over a second.
  Any module that takes interrupts has to keep to the same rule.
- **Received data goes back.** The controller hands data up in its own receive buffer and
  frees only what is not data; the host gives each one back (`ll_hci_private_free_dma_rx`,
  which JieLi's host calls). It has `config_btctler_le_rx_nums` of them, 7 here. Before the
  shim gave them back (12-07) every link took exactly seven requests: after that the radio kept
  answering the central, nothing came up, and the controller's supervision timer ended the
  link with reason 08. `back` on the last line counts them.
- **Quiet while a link is up.** A line on the cable holds the module's loop a millisecond a
  character, and the controller's task with it. Every received packet, an empty one too, holds
  one of the seven receive buffers until that task has seen it, so a third of a second later
  they are all taken, and from then on nothing restarts the link's supervision timer. BlueZ
  asks for a timeout of 420 ms. On the radio (12-07) echo worked, and the first link ended
  right behind the ten second state lines and the ATT trace said after them (the next two
  ended with no line near them: the next point). Now nothing is
  said while a link is up (the K6 link's one short line for a packet apart), the screen is
  redrawn at most once a second, and all of a link's lines come at its end.
- **A longer supervision timeout, asked for.** BlueZ starts a link with a supervision timeout
  of 420 ms, nine events at its 45 ms, and one bad half second on 2.4 GHz ends such a link
  (the bench's trace of one is below). The controller restarts its own timer on a damaged
  packet too, so the other side gives up first. A second into a link the host sends an L2CAP
  connection parameter update request for a timeout of `BLE_SUP_MS` (5 s; interval 30 to
  50 ms, no latency). `rx= bad= run=` on the `ble why` line count a link's packets received
  whole and damaged, and the most damaged in a row; `par=` the changes of timing the
  controller reported.
- **Its transmit power, set.** The controller's record of power steps starts with all of
  them 0, the lowest (about -16 dBm by the table in JieLi's `btcontroller_modules.h`), and
  nothing but `bt_max_pwr_set` changes that. LE has five steps, 0 to 4, and takes the smaller
  of the step given and 4. The module gives `BLE_TX_STEP` (7, so LE's most). `ble cfg` after
  `ble adv` lists what the controller asked the config store for (id:length, `r` read, `w`
  written, `h` asked of the factory's store; all of it fails here, so the crystal's factory
  frequency offset, id 110, is not applied either).
- **The crystal's load capacitors, set.** Bluetooth's carrier comes from the chip's 24 MHz
  crystal, whose two load capacitors are a setting (analog register `WLA_CON8`, 0 to 15 each).
  JieLi's controller asks for "the default" when it starts (`clk_set_default_osc_cap`), which
  in JieLi's firmware is what the board's start-up chose; here nothing had chosen, and the
  Mini's advertising measured 125 kHz above its channel on the Pluto (`tools/pluto_ble.py`),
  52 ppm, with the link layer allowing 150 kHz for both ends together. The bootloader leaves
  them at 3 and 3; JieLi's boards and the stock firmware set 10. The module sets
  `BLE_OSC_CAP` (11 each side, the nearest on our Mini: 5 kHz high, where 10 is 16 kHz high
  and 12 is 6 kHz low; -1 leaves them), says `ble osc was= l= r= now= cap=` and puts the
  register back at its end. `-D BLE_OSC_SWEEP=ms` steps through all sixteen values while
  advertising, the value in the advertising data, and `pluto_ble.py rx --by-data` reads the
  carrier at each: that is how the sixteen were measured (the table is in
  [docs/uv5rmini-characteristics.md](../../docs/uv5rmini-characteristics.md)).
- **No more to the controller than it has room for.** A packet handed down when the
  controller has no buffer left ends everything (`le_hw_send_packet` calls `cpu_reset`). The
  host keeps what it sends in a list of its own and hands down at most four at a time; the
  controller's "number of completed packets" events give the room back. `oq=` and `lost=` on
  the `ble why` line are the most that waited and what found the list full.
- **The rest.** A heap, the ADC for the controller's LDO trim, and silent logs.

Phase 1 advertises `BLOWFANG MINI`, with the BLE-KISS service in its scan response, for
`BLE_SECONDS` (120), then sends the controller its own shutdown message and returns. The
module reports its state on the cable as it runs (`ble up`, `ble adv`, `ble t=...`, `ble end`).
It ran on the radio on 12-07 (image 4): hamlet's scanner saw `BLOWFANG MINI` with the service
at -82 dBm 0.4 s after `ble adv`, and the controller took about 10 KB of heap. Phase 2 takes
one connection and serves the service over ATT (MTU 23, no pairing): a write to `...0002`
comes back as a notification on `...0003` once notifications are on. `mod/host/ble_host.c`
plays the controller's side on the PC, with discovery as BlueZ does it, writes and a
disconnection, and checks every answer byte for byte.
On the radio (image 5, 12-07) hamlet's connection was taken and seven requests answered before
the link dropped (the receive buffers, above). The module keeps what is asked and answered on a
link in RAM and says it afterwards (`ble att +ms < op n= handles type`, `> op n=`), with the reason
the controller gives for a link's end (`ble why 08` lost, `13` ended by the other side) and the
link layer's control PDUs as the other side sent them (`ble ll +ms n= bytes`). Those, and the
other lines for a lost link (`ble st`, `ble rp`, `ble ep`, `ble hw`, `ble map`, and `ble ch`:
a link's packets by channel, good, damaged, the good ones' mean level), come from the
block of memory a link shares with the radio hardware: the module keeps that block's packet
words at every interrupt, and while a link is up two of the handlers the controller hangs on
the block (a packet received, the event) are the module's own, which note what passes and
call the controller's. The link record also has a hook for received packets (+328), and that
one is no tap: with it set the controller gives data packets to the hook and frees them, so
no request reached the host (12-07, three links). The lists stand still from a link's end
until they are said. With the buffers given back (12-07)
frames written came back exactly, seven single ones and 40 of a burst of 50, and after a link's
end the radio advertised and connected again.
After a link it sets advertising up whole again a moment later,
and again whenever the controller has gone silent with no link (`ble adv again`).

<!-- SITE-SPECIFIC: begin -->

The bench's 2.4 GHz is busy and the link is weak: hamlet's adapter saw the Mini at -82 dBm,
cut its channel map from 37 channels to 10 or 11 within seconds of a link's start and sent a
new map every 3 s. In one run (12-07, the build with the receive buffers given back, quiet
while linked) the first link lived 82 s through 62 echoes (a burst of 50 among them, all
back in order within 2.6 s) and an idle minute, and ended when hamlet ended it. The third was
lost 11 s old: its `ble rp` lines show a quarter of the central's packets arriving damaged for
seconds, then eight in a row on the channels around 2.44 GHz, hamlet's side reporting the
loss at that moment and the module's timer 0.4 s behind it.

With the 5 s timeout asked for (and still at the lowest power step) a link lived 245 s to its
clean end with 38 % of the central's packets damaged at the Mini, up to 12 in a row. With the
power step set, hamlet's adapter saw the Mini at -62 and -56 dBm (-84 dBm with the step at 0
the same quarter of an hour), and over three links 5 % were damaged, at most 3 in a row.
By channel (`ble ch`, a link of 124 s, 2,774 packets): the damaged ones sit on a few
channels, 81 of the 142 on data channels 10 to 12 (2.424 to 2.430 GHz, one in nine there) and
most of the rest on 15 to 19, while channels 0 to 9 had 2 damaged in 535 packets. The
level of the good packets is 9 to 11 steps lower from channel 12 to 21 than at the band's
ends. So it is the band (a neighbour on the Wi-Fi channels around 2.43 GHz), not the
receiver.

<!-- SITE-SPECIFIC: end -->

Hamlet's `ble_serial_probe.py scan` is the check from the outside. The simulator has no model
of the Bluetooth hardware, so it runs a build with `-D BLE_DRY`, where a stand-in task replaces
the controller (`emu_system.py --ble`). That checks the queue, a timer, the shutdown and the way
out, and that every interrupt register is put back.

### Compiler faults (`tools/pi32_lint.py`)

The first pinned compiler (pi32v2-llvm 23.1.6-2, `-Os`) was caught on 2026-12-09 making code that
is right on a PC and wrong on the radio, in two shapes, both proven on the radio. Neither shows
in a PC twin of the same C, so a bit-exact twin does not prove a module's 64-bit arithmetic.
The compiler's author had fixed both by then
([carry](https://github.com/jvitkauskas/pi32v2-llvm/commit/59a21a966aa4),
[spill](https://github.com/jvitkauskas/pi32v2-llvm/commit/65677045b126)); the release pinned
since 2026-12-24, 23.1.8-5, has the fixes, and the check stays as a guard.

| | what the compiler does | seen in | proof on the radio |
| --- | --- | --- | --- |
| carry | adds the low words of a 64-bit sum, then runs a 64-bit pair shift before the add-with-carry of the high words: `r2 = r0 + r2` / `r7_r6 >>= 15` / `r0 = r1 + r4 + c`. The shift changes the carry, so the sum is off by a multiple of 2^32 | a loop summing four squares, compiled without LTO | bench job `mini-carryt-d7744bf-a`: 30 of 40 sums wrong, low words right, high words off by 1 or 2 |
| spill | keeps a 64-bit pair on the stack, brings back only its low half and stores both again: `r8 = [sp+80]` / `[sp+80] = r8` / `[sp+84] = r9`. The high half is whatever the register held | sotto's harmonic fit with its loop unrolled, under LTO | bench job `mini-hssquish-55f6329-a`: the coded speech hashed 0bfb9159, the PC's d3072cf0 |

`tools/pi32_lint.py` reads the disassembly of linked code and finds both, and a pair
stored twice with nothing written between (seen only beside a spill). Its rules are narrow on
purpose: between an add and its add-with-carry only loads, stores, moves and constants may
stand, and no branch may land there. It ran clean over image 8 and every module build of this
workflow on the day the faults were found.

A third rule, "unset", was dropped on 2026-12-24 as a false alarm. It flagged a pair stored to the
stack whose high register nothing had written (sotto's pitch decision with `fold_step` inlined).
The compiler does save that half, but no computation uses it: in the simulator the function left
the same encoder state whether the register came in as 0 or as garbage (104 made-up states).

| | |
| --- | --- |
| modules | `mini_mod.py build` looks over every module it links and writes no file when it finds a fault. `--lint expect` is for a test module that carries a fault on purpose: it builds only while the fault is still found (23.1.6-2 with `mod/carryt.c`). `--lint off` is for looking at a bad build; `--elf FILE` keeps the linked ELF |
| images | `core/Makefile` and `system/Makefile` run it on the ELF they link and take the ELF away when it fails, so no image is made from it |
| by hand | `python3 tools/pi32_lint.py a.elf`, or `--listing a.lst` for the text of `llvm-objdump -d --no-show-raw-insn` |

When it fails, change the shape of the C (the unrolled loop went back to one square a pass) and
look again; do not switch the check off for a build that goes to a radio. A change to 64-bit
arithmetic in a module also wants a hash from the radio against the PC's, because the checker
knows only the shapes seen so far, and a hash from one talker does not reach every branch.

### The data link with a K6 (`mod/link.h`, `mod/linkrx.c`)

Jeff's goal of 2026-12-07: data between a K6 and a computer by way of this radio's Bluetooth
serial. The radio half is a 64-byte packet on 440.850 MHz through the chip's own FSK modem, set
as the K6 pager's "PHY D" at 2400 baud (plain 2-FSK). The packet is `c/k6/mod/minilink.h`,
shared by both ends: a type (data or echo), a sequence number, up to 40 bytes, the call, a CRC,
all of it whitened. The K6's end is `c/k6/mod/minilink.c` (`tests/test_k6_minilink.py`): it
says what it hears on its cable, answers a data packet with an echo, and can send beacons of
its own.

The whole test is one bench job: `python3 tools/mini_link_job.py write` builds the battery
module and the Bluetooth module with the link in it, and writes `JOB.json` for the bench runner
(`docs/bench-runner.md`). The job starts the K6's `minilink` over the K6's cable and waits for
its `ml start`; arms the runner's `ble.kiss` step (`tools/bench_ble.py`, hamlet's Bluetooth
adapter as the central), which waits for this radio's `ble link on` line; loads the Bluetooth
module; and passes only when every `PING nn` written over Bluetooth came back as `E:PING nn`,
which is the data gone radio to radio and back. The battery is read before and after. Both
radios key with the amplifier off, on 440.850 only, with AG7EW in Morse on every over. The K6's
module is built with `ML_QUIET_S=90`, so it returns 90 s after the last packet it heard and the
job does not wait out its listening time. The test first ran as one job on 2026-12-07 (job
`mini-link-358c5e2-a`: nine minutes, three and a half of them the Bluetooth module's upload at
9600 baud, and as many waiting for the K6, which that run did not yet end early). With the
quiet end the same test took 6.2 minutes (job `mini-link-a7ac27c-a`).

A link's own record in the controller may hold the central's address (hamlet's adapter, a
phone), and a bench job's lines go back to a public branch. So the module says the record
(`ble cs`) only when it is built with `-D BLE_SAY_CS`, and such a build's lines stay on hamlet.

The first version used the K6's default, "PHY F" (1200/1800 Hz tones at 1800 baud, as
`c/k6/mod/gw.c`). On the bench (12-07) the K6's overs reached this radio at -53 dBm and the
BK4829 never raised a sync interrupt, in 76 packets, with the UV-21's audio path settings and
six preamble settings: the same as the UV-21's BK4829 in November (`docs/uv21-sotto1200.md`),
which reads D/2400 and not the tones. That chip also misses the first packet after silence
when its preamble is the 16 bytes a chip sends by itself, and here every packet is a first
packet. So a sender sets its chip's sync word to 55 55 55 55 and puts 44 more bytes of 0x55,
the real sync and the packet in the FIFO: 64 bytes of preamble on the air. `linkrx.c -D
LINK_TRY=n` steps the receiver's control word (preamble field, bit inversion) for the bench.

On this radio `mod/link.h` receives with the UV-21's receiver for the same chip family
(`radios/uv21/mod/sottorx_core.h`, included as it is) and, built `--level 3`, sends an over:
it waits for a clear channel, keys through the image's gate with the amplifier off, sends the
packet twice, identifies as AG7EW in Morse and listens again. `mod/linkrx.c` is the link on the
cable without Bluetooth: what it hears is said line by line (`link rx D q=01 n=0c r=-52 w=1`,
`link d` and the bytes), and with `-D LINK_PING=n` it sends `n` packets of its own. Built
`--level 2` it only listens, which image 5 runs.

Faster than 2400 (Jeff, 2026-12-08: "see if you can get 4800 and then 9600 baud" in a 25 kHz
channel). The chip's makers name 1200 and 2400 baud for this modem; its rate register (REG_72,
the rate x 10.32444) has 16 bits, so 6347 baud is its end and 9600 is not a number it can hold.
`-D LINK_BAUD=4800` builds the link at another rate both ways (`-D LINK_REG72` gives the word
itself), and `linkrx.c -D LINK_TRY=n -D LINK_TRY_RX=1` steps the receiver through ten settings
while it listens: REG_58's bandwidth field, and the receive audio's 3 kHz low-pass and
de-emphasis off (REG_2B), since a 4800 baud signal has its strongest part at 2.4 kHz.
`tools/bench_tnc.py rate tx|rx --baud N` writes the bench job for one direction, with the
Pluto's modem at the same rate as the far end and the instrument (`pluto_bench.py tnc --baud`:
the rate it finds in a burst, the deviation, the width holding 99 % of the power, the bits
wrong). What was measured is in docs/uv5rmini-characteristics.md: the radio sends and receives
at 4800 and at 6347 baud with the chip's settings for 2400 and only the rate changed. At those
rates a module must do nothing slow between the packets of an over (`linkrx.c -D LINK_LATE`:
at 4800 baud, with a line said and the screen drawn after each packet, every second one was
lost).

Gears. `-D LINK_GEARS=1` makes the rate a thing a module changes while it runs:
`link_gear(baud, reg72, txgain)` between overs, then `link_arm`, and `LINK_GEAR[]` has the four
that were measured (1200, 2400, 4800, 6347 baud) with the gain that gives each about 3 kHz of
deviation. `link_many_now()` says how many packets an over may carry at the rate now (three at
1200 baud, where five would pass the image's ten seconds). Without the option a build is what
it was. The far end has to follow: `pluto_bench.py tnc --baud auto` tries every burst at each
gear and answers at the one it heard, and `--echo` makes it answer by itself;
`tools/bench_tnc.py rate gears` is the bench job in which the radio goes round the four rates
and reads the Pluto's answer at each (`linkrx.c -D LINK_GEAR_PING=1`).

### Ragtime through the radio (`tools/bench_tnc.py`)

Jeff, 2026-12-07: "My interest is in connecting the Ragtime application to the UV-5R mini."
Ragtime talks to its modem over two TCP connections, KISS frames on one port and the modem's
command lines on the other, and to a modem that answers `WRONG` to its `BCAST OPEN` it speaks
plain KISS: it cuts each of its frames (255 bytes at most) into KISS data frames of the size set
in Settings > Station, 24 bytes at least, and writes a whole broadcast at once. A link packet
carries 40 bytes. So nothing in Ragtime changes: its frame bytes are set to 40, and
`tools/bench_tnc.py serve` is the modem it connects to, with this radio's Bluetooth module
behind it:

    python3 tools/bench_tnc.py serve                    # KISS on 127.0.0.1:8100, commands on :8300
    python3 tools/bench_tnc.py serve --radio pair       # no radio: two modems that hear each other

In Ragtime: host 127.0.0.1, the two ports, frame bytes 40. `serve` answers `OK` to `MYCALL`,
`CHAT`, `LISTEN`, `BWnnnn` and `MODES` and `WRONG` to the rest, hands each KISS data frame to
the radio, says `PTT ON` when the radio keys and `PTT OFF` when all it was given is out (which
is when Ragtime counts a broadcast as sent), and passes on what the radio hears. It logs sizes,
never a frame's bytes. `--radio pair` lets two Ragtimes on one computer be tried against it
with nothing keyed (the second modem on the ports + 10).

For this the Bluetooth module (`mod/ble.c -D BLE_LINK`) keeps 16 frames waiting instead of 3,
and an over takes with it what waits: up to five packets on one carrier, each twice as before,
and AG7EW in Morse once at the end (`mod/link.h` `link_tx_many`, `link_tx_add`; 9.3 s of the 10
the image allows a key-up). A 255-byte Ragtime frame is seven packets, two overs, about 16
seconds; a chat line of 20 characters is one packet and one over of 4.4 s. The module says how
its list stands in KISS frames of its own, command 6 ("set hardware", which is each TNC's to
define) with six bytes: `M`, keyed, free places, the last packet's number, the overs so far, how
the last over ended. It says so when an over keys, when it ends, and when asked with a command 6
frame holding `M`. `serve` feeds the list from that and keeps the rest itself (240 frames). The
simulator runs seven frames waiting at once (`emu_system.py --ble-link M --ble-link-frames 7`):
an over of five packets and one of two.

What this is not yet: a link packet has no forward error correction and Ragtime's plain KISS
has no repeats, so one lost packet loses its Ragtime frame; the power is the bench's (amplifier
off, `BLE_LINK_PA 0`); the far end must be another radio with this link (a second Mini, or the
Pluto as a software modem, below); and the Bluetooth module is a RAM module
sent over the cable, so the radio forgets it at power-off. Ragtime's Android build speaks TCP
only, so a phone needs `serve` running somewhere it can reach, or Bluetooth in Ragtime itself.

`python3 tools/bench_tnc.py job` writes the bench test as one runner job (steps `tnc.serve` and
`tnc.plain`, `docs/bench-runner.md`): `plain` stands in for Ragtime, opens the two ports with
Ragtime's own opening lines and hands over a frame of 30 bytes and one of 255, cut as Ragtime
cuts them; the Mini sends the eight pieces in two overs; a K6 listens (`minilink` with
`ML_ECHO_ON=0`), and the job passes only when `plain` saw `PTT ON` and `PTT OFF` and the K6's
log has every piece. It passed before the tools were on main (job mini-tnc-trial-ba4c638-a,
2026-12-07 22:55Z): eight pieces in two overs of five and three, the K6 a hand's width away
heard all eight at -86 dBm.

The far end, until there is a second radio with this link, is the Pluto:
`python3 tools/pluto_bench.py tnc --kiss-port 8130 --cmd-port 8330` (`tools/pluto_minilink.py`)
is the same kind of modem with the Pluto as its radio. It sends what it is given as link packets
the way this radio's module does (five an over, each twice, 64 bytes of preamble, AG7EW in
Morse before and after), and reads the radio's overs out of the bursts it hears with the
bench's own FSK demodulator. `python3 tools/bench_tnc.py job --far pluto` writes the two-way
test as one job with no K6 in it: `plain` on this radio's modem hands over its two frames, a
second `plain` on the Pluto's modem (`--after-heard 2`) answers with two of its own once it has
both whole, and the job passes only when each has the other's frames, checked by the frames'
own CRCs. The Pluto on its stub does not see this radio with the amplifier off, so that job's
module is built with `-D BLE_LINK_PA=104`: the amplifier just on, about 9 dB under the radio's
own low power (docs/uv5rmini-characteristics.md). It passed on the bench as well (job
mini-tnc2-trial-510e3dc-a, 2026-12-07 23:19Z): 8 of 8 pieces each way, both frames whole at
both ends, the radio hearing the Pluto at -79 to -83 dBm. Two things it showed: this radio's
data deviation is about 5.9 kHz (wide; `ML_TXGAIN` wants turning down), and with the amplifier
on the eight pieces went out in three overs where they took two with it off.

And Ragtime itself (job mini-ragtime-510e3dc-a, 2026-12-07 23:54Z): two copies of the
application, each started with `--config` on a settings file of its own (calls AG7EW and
AG7EW-2: a copy ignores records from its own call, and the comparison is of the whole string),
frame bytes 40, one on this radio's modem and one on the Pluto's. Chat lines went both ways,
short ones and lines of about 100 characters, in 6 to 18 seconds, each marked sent at its
sender, with nothing in Ragtime changed. The same two copies on `serve --radio pair` do it with
no radio in 4 to 5 seconds, which is the way to try a Ragtime setting before anything keys.

`mod/stripes.c` asks the one thing no read-back can tell: which way the panel's colour stripes
run. The UV-21 draws its small text on them (two stripes a font column, 32 characters across
128 pixels), and the Mini's panel is driven turned, so its stripes may lie side by side or above
one another. The module draws the same text four ways (side by side red first and blue first,
above one another red first and blue first), says on the screen which keys answer, and waits
with no end of its own for 1 to 4, or 0 for none. On Jeff's radio the answer was 4: the stripes
lie above one another, blue on top. So text can gain rows, not columns, and narrower text takes
narrower letters: `-D STRIPES_TEST=2` shows three widths with their rows on the stripes (32, 25
and 21 letters a line; he picked the 32), and `-D STRIPES_TEST=3` shows level bars a pixel row,
two stripes and one stripe thick. The module says `pick N`, returns N, and leaves N in
the arena's last words, where the same source built with `-D STRIPES_PEEK -D MM_KEEP_ARENA`
finds it (`peek test T pick N`): a module built with `MM_KEEP_ARENA` gets the arena as the module
before it left it. So the answer keeps when nobody was listening on the cable at the press, and
asking for it does not disturb a test that still waits, because the image refuses a load while
a module runs.

### SURF (`mod/surf.c`)

Band surfing, the UV-21's main screen, as a module on the Mini: a bargraph of signal strength
across frequency around the listening frequency, on the K6's logarithmic "lens" scale, with
carets over the peaks heard lately, a history strip of the last sweeps, the squelch, and the
CW wake on 440.850. The frequency axis runs down the screen with the highest frequency at the
top (Jeff, 2026-12-07: "Since we only have up and down keys, the frequency axis needs to run
vertically here"). `mod/surf.c` includes the UV-21's `radios/uv21/surf/uv21_surf.c` as it is
(and through it the shared `c/common/surf_core.inc`), with that file's screen layout set for
128 x 128, and adds what is the Mini's own:

| | |
| --- | --- |
| screen | drawn on the panel's colour stripes, which lie above one another, blue on top (measured with `mod/stripes.c`): a pixel row is three rows of stripes. A bin is two stripes, so the 85 rows of bars hold 127 bins (the UV-21: 63 bins of two pixel rows), and a bar lights its two stripes only: its colour says where in its row it lies, its length how strong it is. The history strip has the same 127 bins, each stripe as bright as its bin's signal was strong, so a wide signal is grey to white and a narrow one has the colour of its stripes. Jeff chose both by key on the radio ("I'm willing to sacrifice color fidelity to gain resolution"). The scale's two tables for 127 bins are from `tools/surf_lens.py`. The frequency is in the 10 x 20 digits. The title, the bottom line and the axis's labels are 32 letters a line, as on the UV-21, by its means turned a quarter: the UV-21 puts its letters' columns on its stripes; here the rows go on the stripes, two a font row, in letters three dots wide (a cell of 4 x 6 pixels). `mod/surf_fonts.h` is written by `tools/gen_surf_fonts.py` (`mod/NOTICE` says where the two larger fonts come from) |
| keys | the keypad as on the UV-21 (the list at the top of `uv21_surf.c`: UP and DOWN tune, 1 and 3 zoom, 4 the demodulator, * the squelch and the waterfall, # the step, a held # types a frequency, 0 holds, MENU says the bar). Down the side: the upper PTT jumps to the next peak up, the lower PTT is the next band (held: CUSTOM centred here), the side key jumps to the next peak down. In the top row minus is the next band too. This image cannot transmit, so the PTT keys are free |
| receiver | the image's tune is the only way a module may move the chip; it takes 30 ms and switches the audio off, so the module puts the audio back after a tune and looks at the listening frequency and the wake channel less often than the UV-21 does. A full sweep of the 127 bins takes about 17 seconds on the radio (the UV-21: 0.6 s). `mod/hop.c` measured why and that a module cannot help itself: the chip does not follow its two frequency registers until receive is armed again (a register a module may not write), and a register read or write takes 1.15 ms on this image's bus, so the image's tune is about 50 ms. A quick hop for modules and a quicker bus are the next image's to give |
| end | on `BFMX`, or with `-D SURF_RUN_S=n` after n seconds by itself; it returns the listening frequency in kHz. `mini_system.py PORT mod surf.m5u 90 stay` leaves it running as the radio's screen (`MODULE RUNNING`), `mini_system.py PORT stop` sends `BFMX` and waits for its end; the runner's words are `"expect": "running"` and `"ask": "stop"`. While it runs the image answers only the module lines, so a job that follows begins with the stop |

Tests: `python3 tools/mini_surf_host.py check` builds the module's C with the PC's compiler
against `mod/host/mod_host.c`, which stands in for the image (a screen kept as pixels, a
clock, scripted keys, a made-up band), and compares eight screens of three scenes pixel for
pixel with `mod/host/screens/` (`shots DIR` writes them large, `update` keeps new ones):
the sweep with its bars, history and `WAKE HEARD`; a jump to a peak, a zoom and a typed
frequency; UP held, the band key, MENU. `system/emu_system.py --surf surf3.m5u` runs the real
module on the real image in the instruction simulator: it must start, write the whole glass
in its layout, tune only inside its window, end after its three seconds with the right
return, and the image must tune back.

On the radio (2026-12-07, job mini-surf-1, no flash): 14.9 KB, 64 s to send, then
`surf 70cm 440.850 25k`; the Pluto's burst on 440.850 was reported `wake 440.8500 -74 -109`
2.4 s after it began; `end sw=28` after its 300 s, and the image came back by itself.

## Plan

1. Back up the codeplug and calibration over the cable (runner), and keep the stock V0.05 file on
   hamlet after checking its SHA-256.
2. Open build: pi32v2-llvm, linker script for 0x01E00100, the update check first, CI on a
   pinned toolchain (done: `platform/`, emulator-only), then the update core from JieLi's
   Apache-2.0 parts (`core/`), tested in the simulator against a flasher model (done).
3. Port 1: boot, the update check, screen and keys, RF ID read (`system/`: image 0 ran on the
   radio 2026-12-06), then receive only. Flash on Jeff's go.
4. Signed RAM modules over the cable (`mod/`: in the simulator), then as modules: the
   receiver's level against a signal generator, SURF on `c/common/surf_core.inc`, CW wake on
   440.850.
5. **Bluetooth keyboard (Jeff, 2026-12-06: a porting goal).** The radio as a BLE central and
   HID-over-GATT host for a BLE keyboard, for text entry (messages, callsigns, Glissando-style
   text sends). The parts exist under Apache-2.0 for BR23: the link layer with central
   connections in `btctrler.a` (`ll_hci_create_conn`), and the GATT client
   (`gatt_client_discover_*`) and pairing (`sm_*`, about 50 entry points) in `btstack.a`, with
   `le_gatt_client.c` in the SDK as the central example. JieLi's own HID examples are the
   keyboard side, so the host side (find the HID service 0x1812, subscribe to the boot or report
   input, decode key reports) is ours. Classic-Bluetooth-only keyboards are out of scope at first:
   `btstack.a`'s classic HID is the device role. Bluetooth costs RAM and flash (Open-UV5R-Mini's
   BLE build adds about 25 KB of code) and needs the update stage working first.
6. **Wireless KISS TNC over BLE serial (Jeff, 2026-12-06: planned, before the headset audio).** Prefer BLE
   serial over classic SPP: it rides the same BLE stack as the keyboard (step 5), so it adds only
   a GATT service of a few KB. Open-UV5R-Mini's measured data point: JieLi's BLE controller with
   no OS is about 25 KB after link-time optimisation, about 40 KB of code with its glue. Follow the
   KISS-over-BLE spec ([hessu/aprs-specs](https://github.com/hessu/aprs-specs) `BLE-KISS-API.md`, what the aprs.fi app expects) and offer a
   Nordic-UART-style service too (APRSwift lists those). BLE also reaches iPhones, which have no
   SPP. Classic SPP alone needs the whole BR/EDR controller and RFCOMM (Gemini's estimate: over
   100 KB); with step 7's HFP already in, RFCOMM is there and SPP costs a few KB more. The KISS
   layer: port Tyler's MIT K6 TNC module from
   [tcarwash/flux_radio](https://github.com/tcarwash/flux_radio) (`c/k6/mod/fluxtnc.c`,
   `flux_kiss_mux.h`: KISS framing, the mode-aware SET_HARDWARE control plane, guarded APRS 1200
   transmit), with its cable UART swapped for the BLE pipe. State 2026-12-07: the BLE-KISS
   service runs as a RAM module and carries the K6 link's packets both ways; Jeff's use for it
   is Ragtime, not APRS ("Ragtime through the radio" above). Open: the service in the flashed
   image, a far end, error correction.
7. **Bluetooth headset mic into sotto (Jeff, 2026-12-06: digital input only, not the FM path).**
   The radio as an HFP Audio Gateway (the phone's side of a call) takes the headset's mic over
   eSCO (16 kHz mSBC or 8 kHz CVSD), resamples to 8 kHz and feeds the sotto encoder; the frames
   go out as FuSotto through the BK4819's FSK modem, as the K6 already does. JieLi's Apache-2.0
   BR23 libraries carry the AG role (`btstack.a`: `hfp_ag_buf_init`, `setup_hfp_ag_esco_link`)
   and the codecs (`media.a`). Gemini's estimate (not measured): 180-275 KB flash, 67-112 KB RAM,
   18-40 MHz, probably with JieLi's task layer (`system.a`). Watch: eSCO interrupts against the
   modem's symbol timing, RAM beside SURF, and a pairing menu.

   **2026-12-08:** steps 5-7 now share one design, [docs/uv5rmini-bluetooth.md](../../docs/uv5rmini-bluetooth.md):
   one Bluetooth source set (`mod/bt/`) and set-up module for serial, keyboard and audio, and the
   parts that move into the base image (interrupts, the clock, the controller). It also corrects
   "BR23 has no LE Audio": the controller library has isochronous channels, untested.

   **2026-12-08, the headset:** Jeff chose a classic HFP headset carrying CVSD (8 kHz, which
   every HFP headset must support). [docs/uv5rmini-headset.md](../../docs/uv5rmini-headset.md):
   JieLi's controller with our own small host (not `btstack.a`: measured 143 KB), the classic
   controller measured at 71 KB of code with its pairing crypto (so it goes into the image, not a
   module), our own CVSD (`mod/bt/cvsd.c`), and `mod/hsenc.c`, the chain from CVSD to slim sotto
   1200 as a RAM module whose frames match the PC's bit for bit in the simulator.

## NRFB V0.04 trial base

Experimental, tested on one 5RMINI NRFB V0.04 HW V1.7. Its resources start at
`0x7BE1C`, 48 bytes earlier than on V0.05. Keep the V0.04 layout and UART loader
and copy only the application from N39. **Do not flash the donor or the default
V0.05 trial images on V0.04.** The cable handshake cannot identify the factory version.

From the repo root, save these inputs in `build/mini/` under the names shown.
The packer checks their SHA-256 hashes and verifies the resulting base.

- [stock-nrfb-v0.04-hw1.7.ufw](https://github.com/MegaTheLEGEND/Open-UV5R-Mini#which-radio) (select NRFB V0.04)
- [v004.patch.json](https://raw.githubusercontent.com/MegaTheLEGEND/Open-UV5R-Mini/main/web/vendor/mm9pdy/uv5rmini-fw-to-stock-nrfb-v0.04-hw1.7-1.0.0.patch.json) (MM9PDY 1.0.0)
- [mini-native-n39.ufw](https://raw.githubusercontent.com/jakegarrett13-afk/UV-5R_MINI_RADIO_MOD/743e0c10e98eb677c8e93c51d9e440e45d152890/firmware/mini-native-n39.ufw)

Use the usual joined trial binary with your private module key already applied
(`keyed.bin` below). Keep keyed images private.

```sh
cd build/mini
tool=../../radios/uv5rmini/tools/mini_image.py
python3 "$tool" v004-base stock-nrfb-v0.04-hw1.7.ufw v004.patch.json mini-native-n39.ufw v004.ufw
python3 "$tool" selftest v004.ufw
python3 "$tool" trial v004.ufw keyed.bin v004-trial.ufw v004-trial.flash --stamp 5
python3 "$tool" check-trial v004.ufw v004-trial.ufw
```
