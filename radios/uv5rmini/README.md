# blowfang on the Baofeng UV-5R Mini

Target: the UV-5R Mini whose hold-8 power-on screen shows `5RMINI NRFB`, with stock Firmware
`V0.05` and Hardware `V1.7` (sold as the "Mini 5"). Other Minis (`NRF` V0.27, `NRFB` V0.04) keep
their data at other offsets, and **a V0.05 radio accepts a V0.04 image and erases itself**, so
nothing here is for them.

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
| Stock firmware (internal flash) | no. Use the hash-checked stock V0.05 file |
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
or as one. CI runs the same script, compares its images with the ones the simulator tested and
checks the jobs with the runner's own check.

## system/: the first system image (MIT, with the core's Apache-2.0 cable UART)

`system/main.c` is the first of our own code that runs the radio's parts and not only the
update (images 0, 1 and 2 ran on a radio on 2026-12-06, below; the source is now image 3, which
adds the screen grab: asked on the cable, it reads the panel back and says the screen). It
transmits nothing and writes nothing to either flash. It shows and says what it finds:

| | |
| --- | --- |
| screen | `BLOWFANG 3` / `RF 4829` (register 0 of the RF chip) / `LCD` and what the panel answered to a read of its ID / `PRESS KEYS`, or the key that is down by name (`KEY MENU`, `KEY 6`, `KEY SIDE`, `KEY MANY`) or `PTT A`, `PTT B`, `PTT AB` |
| cable, 9600 baud | one line at the start, at every change of the keys, and in answer to `BFID`: `BFSY 2 rf=4829 r30=BFF1 lcd1=1FFFFFF lcd2=1FFFFFF id1=FF spi=41BB07FF spr=41BB07FF bid=FFFFFFFF mad=A8FF col=05FF pm=9CFF px=007C0000027E0200007C7C loop=2A key=FF ptt=0 lcdfault=0` (what image 2 said on the radio; image 3 says the same after `BFSY 3`; `tools/mini_system.py` explains every field) |
| `BFSG` on the cable | (image 3) the screen as the panel holds it, in the shared screen-grab lines (`c/common/scrgrab.h`: `scr 1 128 128 1 256 8`, sixteen bands of eight rows packed with LZ4, a CRC-32 over all rows), about 150 lines and ten seconds for a screen of text. The image keeps no copy of the screen: it sets the window to one row at a time and reads the row back through SPI1 ("read memory", nine idle bits, three bytes a pixel, as the radio showed image 2) |
| `BFUP` on the cable | answered with `BFSY 3 restart`, then a restart into the update core, with no key held |
| knob | off lets the power hold go, as in the core |

What it is there to find out on a radio: that our code reads the RF chip (the bus pins and bit
order), that the key matrix and both PTTs read as the public firmware's source says, and
whether the display can be read back. The panel has one data line, the one it is written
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
panel's ID read. It checks the report line, four screens (`system/screens/`), a matrix key, a
direct key, both PTTs, two keys at once, `BFID`, a screen grab with a key held (`BFSG`: the
lines are decoded with `tools/screen_grab.py` and compared with the panel model's glass, pixel
for pixel), the knob, then `BFUP`: the record, the reset,
and after the reset, with the same RAM, the core in update mode answering the flasher's ping.
It also counts the instructions between the watchdog's feeds: at most 250,000 (the core takes
the system image's checksum in 2 KB pieces with a feed after each; in one piece, as up to image
2, the stretch grew with the image, 477,000 instructions for image 3).
The panel's model is the radio as measured: no answer to a read by hand, an input register that
does not show output pins, and through SPI1 the answers image 2 got, which the harness compares
with its model before every run. Shorter runs cover a board whose panel answers every read plainly, on both pins,
a panel that answers nothing, an absent RF chip and a cable that echoes. The models are our
reading of the board; the radio has the last word.

On the bench (`tools/mini_system.py`, the runner's `mini.system` step): `"ask": "id"` reads the
report line, `"ask": "update"` sends `BFUP`, `"ask": "grab"` sends `BFSG` and passes when the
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

## Plan

1. Back up the codeplug and calibration over the cable (runner), and keep the stock V0.05 file on
   hamlet after checking its SHA-256.
2. Open build: pi32v2-llvm, linker script for 0x01E00100, the update check first, CI on a
   pinned toolchain (done: `platform/`, emulator-only), then the update core from JieLi's
   Apache-2.0 parts (`core/`), tested in the simulator against a flasher model (done).
3. Port 1: boot, the update check, screen and keys, RF ID read (`system/`: image 0 ran on the
   radio 2026-12-06), then receive only. Flash on Jeff's go.
4. SURF on `c/common/surf_core.inc`, CW wake on 440.850, then signed RAM modules over the cable.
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
   transmit), with its cable UART swapped for the BLE pipe.
7. **Bluetooth headset mic into sotto (Jeff, 2026-12-06: digital input only, not the FM path).**
   The radio as an HFP Audio Gateway (the phone's side of a call) takes the headset's mic over
   eSCO (16 kHz mSBC or 8 kHz CVSD), resamples to 8 kHz and feeds the sotto encoder; the frames
   go out as FuSotto through the BK4819's FSK modem, as the K6 already does. JieLi's Apache-2.0
   BR23 libraries carry the AG role (`btstack.a`: `hfp_ag_buf_init`, `setup_hfp_ag_esco_link`)
   and the codecs (`media.a`). Gemini's estimate (not measured): 180-275 KB flash, 67-112 KB RAM,
   18-40 MHz, probably with JieLi's task layer (`system.a`). Watch: eSCO interrupts against the
   modem's symbol timing, RAM beside SURF, and a pairing menu.
