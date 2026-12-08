# blowfang on the Baofeng UV-32

The UV-32 is Baofeng's colour-screen handheld with GPS, Bluetooth and an FM broadcast chip, sold
for about $30. This folder holds what it takes to get blowfang onto one without losing more of the
stock firmware than we must. What is known about the radio is in
[docs/uv32-characteristics.md](../../docs/uv32-characteristics.md).

Status (2026-12-06): **the radio is not here yet and nothing has run on one.** Every fact about it
below is public, from the [WaveX](https://github.com/uv32-wavex/wavex-uv32) project's hardware
notes; nothing is measured by us. The dumper, the bring-up image, the flash tool and the bench
runner steps are built and tested in an emulator. Every flash needs Jeff's go.

Not to be confused with the **DM-32UV**, Baofeng's DMR radio: a different chip (HR_C7000), a
different bootloader, and the radio [RadioFoundry](https://github.com/RadioFoundry/RadioFoundry)
runs on. The stock firmware files and dump tools that searches for "UV32" turn up are the
DM-32UV's (its files carry the tag `BFUV32-V2`).

## What makes this radio easy, and what doesn't

| | |
|---|---|
| Processor | FMD FT32F072: a Cortex-M0 with STM32F0-style peripherals, 128 KB flash, at least 16 KB RAM. Like the K6's chip (a Cortex-M0), and half the UV-21 Pro's speed class |
| RF chip | BK4819 or BK4829 by production batch (register 0 reads `4819` or `4829`): the family every blowfang SURF already drives |
| Bootloader | **The UV-21 Pro's**: the KDH loader in the first 4 KB, frames `AA cmd … EF` at 115200 baud on the K-plug cable, the app from 0x08001000. For about 250 ms after every reset it listens for command 42, so a radio whose app resets on that frame is reflashed with no hands. [tools/uv21_kdh.py](../../tools/uv21_kdh.py) speaks it already; `--radio uv32` sets the 120 KB app area |
| Brick risk | Low. The loader's 4 KB are write-protected and no blowfang image writes MCU flash below the app's own settings pages. A bad image is replaced over the cable after a power cycle |
| Screen | 240 x 320, ST7789-type, on an 8-bit parallel bus (the RT-950 Pro's size; the UV-21's SURF layout scaled up) |
| Stock firmware | **No file is published, and the chip's read-out protection is on.** This is the hard part: see below |

## Going back to stock is not assured

No stock UV-32 image has been found: not on Baofeng's download pages, not in the KDH-family
firmware archives, not in WaveX's issues (searched 2026-12-06, by us and by Gemini on hamlet). The
files that do exist are for other radios: the DM-32UV, the UV-25 Plus, the BF-F8HP Pro, the UV-5RM.

So the stock firmware has to come off the radio itself, the way the UV-21 Pro's did
([radios/uv21/README.md](../uv21/README.md)). Read-out protection lets only code running from the
radio's own flash read that flash, and the bootloader erases only the pages it is sent. A one-page
image therefore reads out everything **except the page it sits on**:

| | |
|---|---|
| Kept | the bootloader (4 KB), app pages 1 to 119 (119 KB), the app's saved pages, and all 2 MB of the SPI flash (channels, settings, the factory calibration, fonts, voice prompts) |
| Lost | app page 0: the first 1 KB of the stock firmware (0x08001000 to 0x080013FF) |

On the UV-21 Pro page 0 was rebuilt and stock was restored, because the UV-5RM's published images
gave a template: page 0 there is the vector table and the compiler's start-up and library code,
the same from one firmware to the next except for addresses.

**The UV-32 has such a sibling too** (found 2026-12-06): the UV-25 Plus. Baofeng publishes its
update (`UV25Pro_NRF_401+_V0.23_250522.kdhx`, in the bundle on its UV-25 Plus update page, sha256
of the zip `60f25178...5179`). It is a Cortex-M0 image for this same bootloader, linked at
0x08001000, built with Keil and its small C library, with the FT32F0/STM32F0 start-up file. Read
on our side, not kept in this repository:

| In the UV-25 Plus's page 0 | |
|---|---|
| 0x000-0x0BF | the vector table: the stack top, the reset handler, 8 real handlers (5 system, 3 device), the rest one default loop |
| 0x0C0-0x12B | the library's entry (`__main`), the start-up file's reset handler and default handlers |
| 0x12C-0x3FF | library helpers: divide, copy, fill, string and print routines; the library's code runs on past the end of the page (its region loader is at 0x96C) |
| What depends on the firmware | the stack top (twice), the addresses of `main`, `SystemInit` and one library table, the handler addresses, and nine calls out of the page |
| What the other pages say about it | 18 entry points in the page are called from the other pages (75 calls to the divide, 125 to the copy), which pins each routine's address; the stack top is the end of the last RAM region in the image's own region table, which sits in the last pages |

So that page 0 looks to be all toolchain code and none of the radio's own, and each value in it that changes between
firmwares can be found again from the pages a dump keeps. If the UV-32's stock firmware is built
the same way (same vendor, same bootloader, same chip family: likely, and unproven until its dump
is read), its page 0 is rebuilt as the UV-21 Pro's was:

1. **Check the dump against the template.** The dump's calls into page 0 must land on the
   template's routine addresses (or the same routines in the same order with a shift), and page 1
   must start inside library code. If so, page 0 holds no radio code. If radio code does start
   inside page 0, the method does not reach it, and that is known before any restore is tried.
2. **Rebuild**: the template's bytes, with the stack top from the dump's region table, `main`,
   `SystemInit` and the handlers found in the dump (functions nothing calls, told apart by the
   peripherals they touch), and the outgoing calls re-aimed at the same routines in the dump.
3. **Prove it in an emulator**: the rebuilt page with the dumped pages must boot through the
   library's start-up into `main` and run the stock firmware's first screens, before it goes near
   the radio.
4. **Restore**: flash the rebuilt page alone (one package), then a CPS read compared with step 1's.

Two more routes stay open if that fails:

- **A stock file turns up** (an update for the UV-32, or for its GMRS twin the GM-32).
- **The debug port** (case open, last resort). STM32F0 chips have a published weakness in their
  read-out protection over SWD; whether FMD's FT32F072 shares it is unknown.

A note for anyone reading vendor files: a `.kdhx` file holds the packages as they go over the
wire, so its middle pages are already XORed with `KDHT` / `RBGI`; `tools/uv21_kdh.py` takes a
plain image and applies that itself.

Until the rebuilt page has booted stock on the radio, treat the dumper flash as one-way. Two
things soften that:

- [WaveX](https://github.com/uv32-wavex/wavex-uv32) (GPL-3) is a complete, maintained firmware for
  this radio, with a release binary that loads through the same bootloader. A UV-32 that has left
  stock is still an everyday radio.
- The factory calibration is not in the MCU: it is in the SPI flash, which the CPS read and the
  dumper both back up, and which no blowfang image will write.

**This is Jeff's call when the radio is here:** flash the dumper with this plan for the way
back (worked once, on the UV-21 Pro; likely here, not yet proven), or keep the radio stock.

## The steps

| # | What | Runner step | Hands-on |
|---|---|---|---|
| 0 | Map the cable: a stock UV-32 says nothing on it, so the job names its hub port | `serial.identify --assign uv32=PORT --save` | plug the cable in |
| 1 | CPS clone read on stock: codeplug, model and version replies, and the rest of the first 64 KB of the SPI flash, which holds the calibration | `kplug.read` with `"radio": "uv32"`, `--ident color --model UV-32 --extra 0x8040:0x10000` | none |
| 2 | Note the stock firmware's version screen and the RF chip (the radio says which on its version or test screen, if it has one) | none | read the screen |
| 3 | **Jeff's go.** One local job: the stock radio says who it is (the CPS ident and its model reply), then the bootloader handshake, flash the dumper (one package), capture two agreeing passes (about 4 minutes each: 128 KB of MCU flash, 2 MB of SPI flash), then the memory outside the flash. A radio that doesn't answer as a UV-32, or a failed handshake, ends the job with nothing written | `kdh.identify`, `kdh.probe --wait-boot-s 200`, `kdh.flash` (with `"battery"`: what the screen showed), `kdh.dump --passes 2 --extras`, all with `"radio": "uv32"` | one power cycle while the probe listens |
| 4 | Read the dump on hamlet: the stock firmware's pins and register sequences against the public notes, the bootloader's command loop against the UV-21's, the calls into page 0 | none | none |
| 5 | The bring-up image: screen, keys, chip IDs, a console. The dumper says who it is (its banner), and the probe's command 42 resets it into the bootloader; the bring-up image resets on command 42 too, so everything after it is hands-free | `kdh.identify`, `kdh.probe --wait-boot-s 20`, `kdh.flash`, `kdh.console` | none (one power cycle if the dumper stopped in step 3's extras) |
| 6 | The port: SURF as the main screen with the CW wake on 440.850 MHz ([base/](base/README.md), built and run on the emulated board already), then signed RAM modules over the cable | `kdh.identify`, `kdh.probe --wait-boot-s 20`, `kdh.flash` (keyed) | none |

The firmware, the unique ID and the SPI flash (which holds the owner's channels) go to
`~/blowfang-work/private/uv32/<job id>/` on hamlet, never to the run folder: bench results are
published on the inbox branch. The run folder gets sizes, hashes and whether the passes agree.

From step 3 until step 5 the radio is not a radio: page 0 is the dumper's and the screen stays
dark. The power switch cuts the battery (WaveX), so switching it off should always work. Two
things may hold the chip up for a while: the cable's serial line, as on the UV-21 Pro (then pull
the cable too), and, by WaveX's notes, an awake SPI flash, which the dumper has only during a
pass.

## The radio says who it is before a flash

No image goes to the UV-32 until the radio on the cable has said it is one (Jeff, 2026-12-07:
"we must confirm the presence of a given radio via communication/handshake identification prior
to flashing"). The bootloader can't say: its handshake is the same on every KDH radio (the UV-21
Pro answers it the same way) and names no model. So the radio is asked while its app runs,
before it is sent to its bootloader:

| The radio runs | What `kdh.identify` sends | What confirms it |
|---|---|---|
| one of our images | `?` (the bring-up image and the port print their banner), then `T` (the dumper sends its banner frame) | a banner `blowfang uv32 …` |
| stock firmware | the CPS ident of the colour-screen family (`PROGRAMCOLORPROU`), then `M` | the ident's ACK and a model reply naming the UV-32 |

It listens first and sends nothing to a line that is already talking (a K6 printing its log, a
radio in the middle of something); a `blowfang` banner of another radio, a stock radio of another
model, or silence all end the step with nothing confirmed. The result goes to the run folder as
`identity-uv32.json`: radio, how it was confirmed, what the radio said, the port and its hub
socket, and the time.

`uv21_kdh.py flash --radio uv32` refuses without that file: `--identity FILE` must say this
radio, confirmed, on this same port, at most 30 minutes ago. The bench runner refuses a job whose
UV-32 `kdh.flash` has no `kdh.identify` for the UV-32 before it, and hands the flash the file
that step wrote, so a job can't claim an identity it didn't read.

One case can't be asked: a radio left in its bootloader by a flash that failed half-way has no
app to answer. For it the flash step takes `"recovery": "why"` instead, and the tool then wants
the last confirmed identity kept in `~/blowfang-work/state/identity.json` to be a UV-32 on the
same hub socket, so a recovery can only go to the socket where a UV-32 was last seen.

The stock model reply is a guess until step 1 has read it: the tool accepts a reply matching
`UV-?32` (the UV-21 Pro says `UV21`, the Mini `5RMINI`). If the UV-32 says something else, step 3
stops before anything is written, and the pattern in `tools/uv21_kdh.py` (`RADIOS["uv32"]["cps"]`)
is set from step 1's read.

The UV-32 can't tell its battery over the cable either (stock says nothing, the dumper has no
ADC code), so a UV-32 `kdh.flash` step carries what was seen: `"battery": "Jeff: full, on the
charger"`. The job is refused without it.

## The dumper

[dumper/dumper.c](dumper/dumper.c) is that page: 995 bytes of C for the Cortex-M0. It uses the
serial port exactly as the bootloader left it (as WaveX does, on real radios), so it changes no
clock and no baud rate, and sends the UV-21 dumper's frames:

- at start, and again on `T`, its banner (`blowfang uv32 dumper 2`: how `kdh.identify` knows
  the radio) and a taste of the SPI flash: wake it (0xAB), its JEDEC ID, its first 256
  bytes, and back to deep power-down (0xB9), the state the stock firmware keeps the chip in;
- on `D`, a full pass: all 128 KB of MCU flash (the bootloader, this page, the 119 stock pages and
  the saved pages), then all of the SPI flash;
- on `X`, the memory outside the flash: the unique ID, the factory values, the option bytes and
  the ROM. Those addresses are the STM32F072's and unconfirmed on the FT32F072. A Cortex-M0 has no
  vector table register, so a read of an address the chip doesn't have ends in the bootloader's
  fault handler and the dumper stops until a power cycle. That is why this comes last, on request,
  after everything that matters is out;
- on `R`, or on the byte 0x42, a system reset. 0x42 is the command byte of the frame that asks
  the bootloader for flash mode, which a waiting `kdh.probe` sends every 50 ms: the first one
  resets the dumper, a later one finds the bootloader listening, so the next image can be
  flashed without anyone at the bench.

It only reads. No flash register is touched, the SPI flash gets only those four commands, and
ports B, C, D and F (the RF chip, the screen, the keys, the GPS, Bluetooth) are never written, so
the radio cannot transmit. One pin is a guess: the stock firmware raises PA15 while it talks to
the SPI flash, and nobody has said why. The dumper leaves PA15 alone, and only if no chip answers
does it try again with PA15 raised, for that read only.

[tests/test_uv32_dumper.py](../../tests/test_uv32_dumper.py) runs it in an emulated FT32F072 and
checks all of that, plus a byte-exact read-back. What the emulator cannot check is what only the
radio knows: that the bootloader does leave the serial port running (WaveX's releases rely on it),
and the SPI flash's pins.

## The bring-up image

[bringup/](bringup/) is the first blowfang code meant to run as this radio's app: 5.6 KB of C
(six packages) that says what the board is before anything bigger goes on it. Its pins are in
[bringup/board.h](bringup/board.h), every one from WaveX's hardware notes, so its first job is to
show which of them are right on our radio. It keeps the clocks and the serial port as the
bootloader left them (and sets the port up itself if it finds it off).

It reports on the K-plug serial line (text, `kdh.console`) and on the screen:

- how the bootloader left the clocks and the serial port, and the clock speed worked out from the
  port's own divider;
- the RF chip's ID (`4819` or `4829`) and, on `r`, all 128 registers; the SPI flash's JEDEC ID
  (woken for the read and put back to sleep);
- the battery divider and the internal reference, as raw converter values;
- every key: the 4 x 4 matrix, the two keys that ground a column, the side keys, the knob, and on
  `p` a census of every input pin, so a key on an unmapped pin still shows up;
- PTT, which is the serial receive line: a press prints as a break.

The screen shows what is loaded, the IDs, "PRESS EACH KEY ONE AT A TIME" and the last key code,
with a coloured square in each corner (red top left, green top right, blue bottom left, white
bottom right) to tell which way up the panel is drawn. The backlight and the receive lamp are on
while it runs.

It cannot transmit: the RF bus code has no write (every transaction carries the read bit), and the
transmit path pins are never driven. It touches no flash register, sends the SPI flash only wake,
ID and sleep, reads no memory outside RAM, flash and the peripherals it names, and enables no
interrupt. Console commands: `?` help, `i` report, `r` RF registers, `l` redraw, `p` pin census,
`b` backlight, `R` reset. The bootloader's command 42 frame resets it too, so the next flash needs
no hands.

[tests/test_uv32_bringup.py](../../tests/test_uv32_bringup.py) runs it on an emulated board (a
BK4829, the SPI flash, the panel, the key matrix) and checks the report, the picture and all of
the "never" list. What the emulator cannot tell: whether the public pin map fits our radio, and
whether this chip's converter and clock registers are the STM32F0's (if the converter isn't, the
report says so and the image carries on).

## Licences, and where the code will come from

| Source | Licence | Use |
|---|---|---|
| [WaveX](https://github.com/uv32-wavex/wavex-uv32) (uv32-wavex/wavex-uv32) | GPL-3.0 | Facts: its `docs/HARDWARE.md` pin map, bootloader notes and squelch tables. No code is copied into this folder, which stays MIT. Its release binary is the fallback firmware |
| [RadioFoundry](https://github.com/RadioFoundry/RadioFoundry) | MIT (its `core/c4fm` is GPL-2.0-or-later) | Its BK4819 driver and 8-bit-bus display code may be reused; it does not support the UV-32 |
| blowfang `c/common` (the shared BK core, [docs/bk-core.md](../../docs/bk-core.md)), the UV-21's SURF and module loader | MIT | The port's base: SURF on a new board layer |
| Baofeng's stock firmware and bootloader | theirs | Read for facts; kept private on hamlet; never committed or redistributed |

## The port, in outline

The UV-21 Pro's port is a Rust firmware (GPL-3) moved to a new board. The UV-32 has no such base
that is ours to build on freely, and it is a Cortex-M0 with STM32F0-style peripherals, so the plan
is a small C firmware of our own, MIT:

1. a board layer from the dump and the public pin map: clocks, the serial console, the 3-wire RF
   bus, the SPI flash (read-only), the parallel screen, the key matrix (its rows share the
   screen's data pins), the knob;
2. the bring-up image on that layer, which reports what the board really is before anything
   bigger runs: chip IDs, every key, a screen test pattern;
3. SURF as the main screen, on the shared BK core in `c/common` with the UV-21's vertical layout
   on the RT-950-sized screen, receive only at first: the transmit paths (PC1, PC2) and the RF
   chip's transmit bits stay off in the image, as on the UV-21. **This is [base/](base/README.md)**
   (`make base`, about 20 KB): written from the public pin map ahead of the radio and run only on the
   emulated board, so it is not flashed before the bring-up image has shown the pins and keys to
   be right;
4. the module loader with signed modules over the cable (the keyed build), the CW wake on
   440.850 MHz, then the things this radio has that the others don't: GPS, the BLE serial module
   and its link to a phone or keyboard, the FM broadcast chip.

With 16 KB of RAM and a 153,600-byte screen there is no framebuffer: SURF draws straight to the
panel, as it does on the UV-21 Pro.
