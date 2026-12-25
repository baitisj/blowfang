# blowfang on the Baofeng UV-21 Pro

The UV-21 Pro on the bench (board `UV21NRFB-YP07`, firmware V0.07) is a KDH-bootloader radio on
Artery's AT32F421 (Baofeng's "SYN2A"). What it is and what we've measured lives in
[docs/uv21-characteristics.md](../../docs/uv21-characteristics.md). This folder holds what it takes
to get blowfang onto it without losing the stock firmware for good.

Status (2026-11-23): the dumper is on the radio (job uv21-flash-1, two agreeing passes); stock
page 0 is being rebuilt. The bring-up image is built and emulator-tested, not flashed. Every
flash below needs Jeff's typed go, and the runner only takes `kdh.flash` as a local submit on
hamlet.

## Why a dumper, and what it costs

The AT32F421's Flash Access Protection lets only code running from the radio's own flash read that
flash, and no stock image for this board is published. So the only way to back the stock firmware
up is to put a little of our own code in the radio's flash and have it read the rest out.

The bootloader makes that cheap. From our disassembly of the UV-5RM's bootloader (the same family,
board `5RHNRFB-YP07`), and the UV-5RM open firmware's `tools/flash.py`:

- `04` (region 1, N packages) only stores N and sets the write offset to 0. Nothing is erased.
- each `03` package erases its own 1 KB page and writes it. Package numbers must come in order
  from 0, and the bootloader refuses anything from 0xF000 up.
- packages 2 .. N-3 are XOR-scrambled (keys `KDHT` / `RBGI` by package number), the rest go
  plain. A count under 2 is read as 5.
- `45` replies, then resets the MCU. Region 2 (`05`, 0x1FFFE400, Baofeng's own code) is a
  separate command we never send.
- the reply echoes the command and puts 06 (ACK) or an error code (E1, E2, E3, E5) in the next
  byte.
- flash mode: at power-on the bootloader enters update mode when a frame with command 42
  (`AA 42 00 00 00 83 F4 EF`) arrives within about 200 ms, or when a key is held. On the 5RM
  that is both side keys (PB6 and PA15); on the UV-21 Pro PA15 is the power switch's sense line,
  and the stock firmware suggests the key is the one on row PB14 (not yet tried). Otherwise it
  starts the app. `kdh.probe --wait-boot-s` sends command 42 every 50 ms, so a plain power cycle
  is enough: proven on the UV-21 Pro on 2026-11-23 (job uv21-probe-1).

Measured on the UV-21 Pro (2026-11-23, job uv21-flash-1): its bootloader is not the 5RM's byte for
byte (different SHA-256), but it behaves the same way. A one-package update erased only page 0;
pages 1-59 came back intact in two identical passes.

So a one-package update costs exactly page 0 of the 60 KB app (0x08001000-0x080013FF). Every
other page, the bootloader itself and region 2 stay as they are.

[dumper/dumper.c](dumper/dumper.c) is that page: under 1 KB of C that sets the clock to the
internal 8 MHz and streams frames at 115200 baud on the K-plug's serial pins:

- a taste of the SPI flash: wake it (0xAB), its JEDEC ID and its first 256 bytes, in SPI mode 3
  and mode 0;
- the whole MCU flash (bootloader, our page, the 59 stock pages);
- the system area (region 2), the flash size register and unique ID, and the user system data;
- the SPI flash's JEDEC ID, then all of the SPI flash.

At boot it sends only the taste. Each `T` it receives asks for another taste, and each `D` for a
full pass. `kdh.dump` tastes first and asks for full passes only if a chip answered. Taste bytes
are compared on hamlet with the first 64 KB that the CPS read already backed up.

Dumper 1 used the 5RM's pins (CS PA8, power latch PF6) and read the SPI flash as all FF with no
JEDEC ID. The UV-21 Pro's stock firmware puts the SPI flash's CS on PA2 (SPI1 PA5/PA6/PA7, mode
3), the power latch on PA8 and a keypad row on PF6. It also sends B9 (deep power-down) at start.
Dumper 2 uses CS PA2, holds PA8 low so the power switch still turns the radio off, and leaves PF6
alone.

This has been done before on the UV-5RM: amoxu flashed a small dumper through the same bootloader
to read out that bootloader (`reverse_engineering/bf-uv5rm-btldr-dumper` in their repository).
Theirs uses the same serial port (USART1 on PA9/PA10, AF1), the same 8 MHz internal clock and
baud divider (69), and the same link address (0x08001000). It only reads: no flash
register is touched, the SPI flash gets only RELEASE FROM POWER-DOWN (AB), JEDEC ID (9F) and
READ (03), and the RF chip's bus pins (PB3/PB5/PB6) and every GPIOB/GPIOC/GPIOF pin stay as reset
left them. `tests/test_uv21_dumper.py` runs it in an emulated AT32F421 and checks all of
that, plus a byte-exact read-back.

## The steps

Status on 2026-11-23: steps 1-6 done. The MCU flash and all of the SPI flash are backed up
(dumper 1 for the MCU, dumper 2 for the SPI after dumper 1 read it on the wrong CS pin), and the
rebuilt page 0 restored stock on the radio, proven by a CPS read that matches the backups.

| # | What | Runner step | Hands-on |
|---|---|---|---|
| 1 | CPS clone read: codeplug, model and version replies, probes of the rest of the address space | `kplug.read` | none |
| 2-4 | One local job (Jeff's go): bootloader handshake, flash the dumper (one package), capture two agreeing passes (about 3.5 minutes each for a 2 MB SPI flash). A failed step ends the job, so no answer to the handshake means nothing is written | `kdh.probe`, `kdh.flash`, `kdh.dump` | one power cycle while `kdh.probe --wait-boot-s 200` listens |
| 5 | Rebuild page 0 (below) | none | none |
| 6 | Restore stock: flash the rebuilt page 0 alone, then repeat step 1 and compare | `kdh.flash` (local, Jeff's go) | one power cycle |
| 7 | The first blowfang bring-up image (below), then its console | `kdh.flash` (local, Jeff's go), `kdh.console` | one power cycle |

The firmware, unique ID and SPI flash (which holds the owner's channels) go to
`~/blowfang-work/private/uv21/<job id>/` on hamlet, never to the run folder: bench results are
published on the inbox branch. The run folder gets sizes, hashes and whether the passes agree.

From step 3 until step 6 (or a blowfang image) the radio is not a radio: page 0 is the dumper's.
While the dumper runs the screen stays dark. To leave it, turn the radio off. Dumper 1 left the
power latch (PA8) high, so with it the battery has to come off.

## Rebuilding page 0

Page 0 of a KDH app is its vector table plus start-up code. In the UV-5RM's factory images (NRF
V0.13 and BK V0.14, from amoxu/Baofeng-UV-5RM-5RH-RE) page 0 is the same in 967 of 1024 bytes,
and every byte that differs is an address: a vector entry, a literal pointer or a branch offset.
The rest of those two images differs almost everywhere. So page 0 is rebuilt from the 5RM's
template, with each address taken from the dumped pages 1-59:

- vector entries point at the handlers in the dump (each one a function start);
- branch targets land on the same functions the 5RM's page 0 calls (the C library's start-up,
  `SystemInit`, `main`);
- literal pointers match the dump's `.data` / `.bss` layout (its copy table).

The rebuild will be checked by booting it in the emulator with the dumped pages and system area until
`main` runs, before it goes near the radio. Step 6 then proves it on the radio: the stock firmware
boots, and its CPS clone read matches step 1's.

## The bring-up image

[bringup/](bringup/) is the first blowfang code to run as this radio's app: about 5.5 KB of C
(six pages) that reports what the board is, before anything bigger goes on it. Its pins are in
[bringup/board.h](bringup/board.h), from the stock dump: this board is not wired like the
UV-5RM's despite the name (power latch PA8 not PF6, SPI flash CS PA2, RF chip on PB3/PB5/PB6,
LCD control on PB12/PC15/PB8, a 5 x 4 key matrix). A subsystem whose pins aren't in board.h is
compiled out, so an unknown pin is never driven.

It reports, on the K-plug serial line (115200 8N1, text) and on the screen:

- how the bootloader left the clocks, the chip ID, flash size, the supply voltage (internal
  reference) and whether the external crystal starts; it runs on the internal 8 MHz clock;
- the RF chip's ID (register 0) and, on `r`, all 128 registers; the SPI flash's JEDEC ID; the LCD
  controller's ID (a read the stock firmware never does, so it may read all ones);
- each key press as a matrix bit (column x 4 + row, columns PB0 PB4 PB9 PB10 PB11, rows PC13
  PC14 PF6 PB14) with its name once board.h knows it, the side keys (which ground a row on their
  own) as side bits, and a census of every input pin, so a key nobody mapped still shows up;
- PTT, which is also the serial receive pin: a press reads as a break (`ptt break n=...`);
- the screen: a one-pixel white frame on the outermost pixels (shows the controller's offsets),
  a red square top left (shows a flip or rotation), labelled R G B W bars (red drawn blue means
  BGR), then the IDs, supply, keys, PTT count and seconds since boot.

What it never does: transmit (the RF code has no register write at all, and the transmitter's PA
enables are the RF chip's own GPIOs), write or erase MCU flash, send the SPI flash anything but
wake (AB) and JEDEC ID, or touch SWD (PA13/PA14, which the stock firmware takes over for the
receive-band switch), the audio amplifier or the flashlight. `tests/test_uv21_bringup.py` runs it in an
emulated AT32F421 with models of the RF chip, SPI flash, LCD and keys on board.h's pins and checks
all of that.

Backlight: PF7, high = on (found in the stock code). Like stock, image 2 leaves it off while the
screen is set up and turns it on once the test pattern is drawn; `b` on the console toggles it.

Subpixel test (image 3): 5 s after boot the screen switches to a test of the panel's colour
stripes, and MENU (or `s` on the console) switches back and forth. Patches A/B put a red and a
blue pixel side by side in both orders: the pair whose lit stripes end up adjacent shows thin
purple lines, which gives the stripe order (B tight = R G B left to right, A tight = B G R). C/D
are the same in rows, for stripes that run across. Below them one pangram in a 5x7 font is drawn
at one source column per stripe (2 pixels a character) and at two (4 pixels), each rendered for
RGB stripes, for BGR stripes and in plain grey, with a 1-2-3-2-1 filter and gamma 2.2. The line
that reads sharpest without fringes names the order. The white block at the bottom is for a
macro photo of the stripes themselves.

Power: it holds the latch (PA8) and drops it when the switch sense (PA15) reads off for 200 ms. If
the sense reads off at boot, the polarity in board.h is wrong and it never acts on it (it says
`auto_off=0`), so a wrong guess can't switch the radio off at every boot.

Console commands, one byte each: `?` help, `i` report, `r` RF registers, `l` redraw the screen,
`p` pin census on/off, `O` power off, `R` reset. The runner's `kdh.console` step sends only
`? i r l p` and saves the text to the run folder (it holds no unique ID or memory contents).

Back to flash mode with no hands: the image resets when it hears the bootloader's command 42
frame (`AA 42 ...`), and `kdh.probe --wait-boot-s` keeps sending that frame, so the bootloader
catches the next one. That assumes the radio stays powered through a reset with the switch on
(the latch only matters once the switch is off); if it doesn't, a full power cycle does the same.
Until an image of ours that does this is on the radio, a power cycle means: knob off, battery and
cable out for 20 s (the serial line back-powers the MCU, so a battery pull alone doesn't reset
it), battery in, cable in, knob on, with `kdh.probe --wait-boot-s 200` running.

The bootloader starts the app when (word at 0x08001000) & 0x2FFE0000 == 0x20000000 (the initial
stack pointer looks like RAM); there is no checksum. In flash mode it toggles the flashlight
(PB7) on each frame.

## Recovery

- The bootloader is never written (region 1 starts at 0x08001000), so flash mode stays reachable
  whatever is in the app area.
- After step 4 a full stock restore is the dumped pages 1-59 plus the rebuilt page 0, through the
  same bootloader (60 packages).
- A flash that stops part way is restarted from the handshake while the radio is still in flash
  mode: `04` sets the write offset back to 0.

## The risk we can't test first

The bootloader in this radio may not be the 5RM's. If it erased the whole app on `04` instead of
page by page, step 3 would cost the stock app, not one page. The radio would still take blowfang
or the UV-5RM open firmware, but stock would be gone. Step 2 shows only that the handshake
matches. The dumper reads this radio's own bootloader, so after step 4 we know for sure.

The way to avoid that risk is a read over SWD with pogo pins on the back pads (no solder). That
only works if Baofeng left Flash Access Protection off, which SWD can read from the flash
controller before anything is written.

## Building

    make -C radios/uv21          # build/dumper.bin (fails past 1 KB), build/bringup.bin (past 60 KB)
    python3 -m pytest tests/test_uv21_bringup.py tests/test_uv21_dumper.py tests/test_uv21_kdh.py

clang, lld and llvm-objcopy, as the K6 modules use. The emulator test needs `pip install unicorn`.

## Sources

- UV-5RM open firmware (pin map, `tools/flash.py`): https://github.com/sophiel-meow/bf-5rh-firmware-open
- UV-5RM / 5RH reverse engineering, factory images and the .BF cipher: https://github.com/amoxu/Baofeng-UV-5RM-5RH-RE
- UV-21R V2 board scans (SWD pads): https://github.com/speters/BF-UV21R-inside

## The firmware: the base in C

`base/` is the radio's image (C, MIT; `base/README.md`, measured facts in `base/FACTS.md`).
`make -C radios/uv21 base` builds `build/base.bin`. It is receive only, the SPI flash read only,
and it resets on the bootloader's command-42 frame so every image can go on hands-free. It boots
into SURF (`surf/`, MIT), with the higher frequencies at the top of the screen; `sim/uv21/` runs it
in a browser workbench.

It replaced the Rust port of the UV-5RH open firmware (`fw/`, GPL-3, ports 1-21, 2026-11-23 to
12-07) in five stages, each held to the Rust port's own behaviour in the emulator; the Rust port
left the tree at stage E, and its runs stay as the record the base is still compared with
(`tests/data/uv21/rust/`). Its last image is kept on hamlet as the way back
(`~/blowfang-work/images/uv21-rust-last/`, see below). `git log -- radios/uv21/fw` has its history.

A long VFO/MR makes the radio say SURF's frequency in Sotto-Micro, the 8 KB neural voice
(`sotto/uv21_tts.c`, `docs/uv21-sotto-micro.md`); its token half is in SPI flash at 0x1F8000,
written once by the `ttsspi` RAM module.

### Reflashing hands-free (a runner job)

`kdh.flash` doesn't put the radio in flash mode itself: it starts the bootloader handshake
straight away. Against a running image of ours, it gets no reply and writes nothing (2026-11-27,
job uv21-arena-flash-1: `command 0x01: no reply (0/29 packages)`). So every flash job starts with
a `kdh.probe --wait-boot-s` step. The probe sends the command-42 frame every 50 ms, the port's
USART1 interrupt resets the MCU on it, and the bootloader answers in flash mode (under 1 s on
uv21-arena-flash-2). Then `kdh.flash` writes the image. If the probe step fails, the job ends
before anything is written.

```json
{"id": "uv21-flash-N", "who": "...", "freq_mhz": "bench", "minutes": 10,
 "checkout": "<a clean worktree of blowfang>",
 "steps": [
   {"do": "kdh.probe", "args": ["--wait-boot-s", "60"]},
   {"do": "kdh.flash", "image": "~/blowfang-work/images/<run>/base.bin", "sha256": "<sha256 of base.bin>",
    "commit": "<the image's commit>", "args": ["--listen-after-s", "60"]}]}
```

Submit it locally (`~/blowfang-work/bin/bench_runner.py submit JOB.json`) on Jeff's go: the inbox
refuses flashes. The image is the `uv21-base` CI artifact of the commit (`base.bin` and `base.elf`
carry the build ID; until stage E it was `uv21-port`'s `port.bin`). The 60 s after the flash should
show `boot done`, `surf ram need= room=` and `alive surf s=000a stk=...`. The way back to the Rust
port is the same job with `~/blowfang-work/images/uv21-rust-last/port.bin` (its sha256 is in
`SHA256SUMS` beside it). Stock firmware doesn't reset on command 42, so with stock on the radio,
or with the radio off, the probe needs a power cycle while it listens (see the bring-up image
above).

The runner's `kdh.flash` passes `--key-file` (the K6's module key, `~/.config/sotto/k6-mod.key`):
after the sha256 check of the approved, unkeyed artifact, the tool writes the key over the
image's one placeholder (c/common/mod_core.c), so the image runs modules signed with it. An image
built before signed modules (no placeholder) is written as it is.

### RAM modules: signed, over the cable or the air

Modules are signed the K6's way (Jeff 2026-11-30: "loading programming over the serial cable,
and over the air for testing involving speaker or microphone audio", on every radio, signed the
same way): c/common/mod_core.h's image with magic `U2M`, a SipHash-2-4 tag under the module key,
and a serial newer than the last module the radio ran this boot. `modem/uv21mod.py` builds and
signs (`--key-file`, default the K6's key; `--serial-file` keeps serials growing). An unkeyed image
answers `um bad key` to every module; a wrong key `um bad tag`, a replay `um bad old`.

- **Cable** (the default): `python3 -m modem.uv21mod run PORT radios/uv21/mod/NAME.c`, or the
  runner's `mod.run` / `uv21.mod` steps. The `um` lines go in while SURF runs (base/umod.c).
- **Air** (speaker and mic tests, the cable out): `python3 -m modem.uv21mod air NAME.c -o m.wav`
  makes the K6's 0xAB module chunks in XL packets at D/2400, which the base's sotto receiver
  (`sotto/uv21_sotto.c`, c/common/mod_rx.c) takes in the same listen as voice messages. Arm it with
  SURF's long 0 (or `um s HZ 0` before the cable comes out), then send the WAV from the Pluto on
  440.850. Once the image is whole and checks, the listen ends (`so mod ok bytes= serial=`) and
  the base runs it like a cable module (`um run air`, `um end`). On the runner: a `mod.air` step
  builds `mod-air.wav` in the run folder, and a `pluto send run:mod-air.wav` step sends it.
