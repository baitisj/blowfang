# Baofeng UV-32: characteristics and limitations

What the Baofeng UV-32 can and can't do for this project, with no hardware mod.
**M** = measured by us (date, run), **I** = inferred, **D** = from documentation or public
projects. Keep this current: a new finding goes here as well as in its own doc.

Status (2026-12-08): **the radio is not here yet. Nothing below is measured by us.** Every row is
**D**, from the [WaveX](https://github.com/uv32-wavex/wavex-uv32) project's hardware notes (found
by its authors on real radios) and from CHIRP, and is to be checked on our radio before it is
relied on. **No flash without Jeff's OK:** no stock image is published, and the backup costs the
first 1 KB of the stock firmware ([radios/uv32/README.md](../radios/uv32/README.md)).

This is the analog UV-32. The **DM-32UV** is a different radio (DMR, an HR_C7000 chip, another
bootloader): the stock firmware files tagged `BFUV32-V2` and the RadioFoundry firmware are for
that one.

## The radio

| | | |
| --- | --- | --- |
| MCU | FMD FT32F072 family: Cortex-M0 (no hardware divide), STM32F0-style peripherals, 96 MHz from the 8 MHz internal oscillator x 12 | D (WaveX) |
| MCU flash | 128 KB at 0x08000000, 1 KB pages; read-out protection on (no debugger read); the first 4 KB write-protected | D (WaveX) |
| RAM | at least 16 KB from 0x20000000 | D (WaveX) |
| RF chip | BK4819 family, by production batch: register 0 reads `4819` (older radios) or `4829` | D (WaveX) |
| SPI flash | 2 MB NOR, JEDEC ID C4 60 15 on the radio WaveX was worked out on (the UV-21 Pro's chip) | D (WaveX) |
| Display | 240 x 320 portrait, ST7789-type, 8-bit parallel bus, RGB565 | D (WaveX) |
| Extras | GPS receiver, BLE serial module, FM broadcast chip | D (WaveX) |
| Power | the power switch cuts the battery at once (WaveX saves settings early because of it); WaveX also notes that a SPI flash left awake stops the switch from working, which the two together don't explain yet | D (WaveX) |
| Power levels (CHIRP) | high 10 W, medium 5 W, low 2 W | D (CHIRP) |

## Programming port

| | | |
| --- | --- | --- |
| Cable | K-plug serial cable, USART1 on PA9 (TX) / PA10 (RX), 115200 8N1 | D (WaveX) |
| CPS protocol | UV-17 Pro family: CHIRP's `UV32` is a `UV17ProGPS`, ident `PROGRAMCOLORPROU` (the "color" ident the UV-5R Mini answers), then F / M / SEND and 64-byte `R` reads | D (CHIRP) |
| Bench tool | `tools/bench_kplug.py --ident color --model UV-32` through the runner's `kplug.read` step: ident and reads only, never a write; the channel list stays on hamlet | (not run yet) |
| What the CPS read should hold | the first 64 KB of the SPI flash: channels, settings and the factory calibration (WaveX: calibration records at 0xA020, the crystal trim byte at 0xF216). Whether the layout is the UV-21 Pro's is to be seen in the first read | D (WaveX), I |

## Bootloader

The UV-21 Pro's KDH loader, by WaveX's description of it, command for command.

| | | |
| --- | --- | --- |
| Place | 0x08000000-0x08000FFF, write-protected; the app from 0x08001000 to 0x0801EFFF (120 KB) | D (WaveX) |
| Frames | `AA cmd arg lenHi lenLo data crcHi crcLo EF`, CRC-16/XMODEM over cmd to data | D (WaveX) |
| Flash mode | for about 250 ms after every reset it listens for command 42 (`AA 42 00 00 00 83 F4 EF`): no keys, so an app that resets itself on that frame is reflashed hands-free | D (WaveX) |
| Sequence | 01 greeting, 04 package count, 03 package n (exactly 1,024 bytes, in order, stored at 0x08001000 + n x 1024), 45 finish (restarts) | D (WaveX) |
| Replies | 06 ok, E1 bad frame, E2 out of order, E3 write failed, E5 not now | D (WaveX) |
| Scramble | packages 0, 1 and the last two plain; between them n % 3 == 1 XOR `KDHT`, n % 3 == 2 XOR `RBGI` (bytes 00, FF, the key byte and its complement left alone): the UV-21 Pro's | D (WaveX) |
| App check | starts the app when (word at 0x08001000) & 0x2FFE0000 == 0x20000000; no checksum | D (WaveX) |
| Interrupts | a Cortex-M0 has no vector table register: the loader owns the vectors and jumps through a table in RAM at 0x20001000-0x2000100F (tick, cable UART, GPS UART) | D (WaveX) |
| Serial port at app entry | left running at 115200 (WaveX uses it as it finds it) | D (WaveX) |
| Whether a package erases only its own page | true on the UV-21 Pro (measured there); **the one-page backup depends on it here** and the dumper's own first pass shows it (pages 1 to 119 still hold code) | I |
| Bench tool | `tools/uv21_kdh.py --radio uv32` through the runner's `kdh.probe`, `kdh.flash` (local submit only), `kdh.dump` and `kdh.console` steps with `"radio": "uv32"` | (emulator only) |

## Memory map

| Range | What | |
| --- | --- | --- |
| 0x08000000-0x08000FFF | KDH loader | D (WaveX) |
| 0x08001000-0x0801EFFF | app (120 KB) | D (WaveX) |
| 0x0801F000-0x0801FFFF | above the loader's reach; WaveX keeps settings there (0x0801F400, F800, FC00). What stock keeps there is unknown: the dumper reads it | D (WaveX) |
| 0x20000000-0x20000FFF | free for the app | D (WaveX) |
| 0x20001000-0x2000100F | the loader's interrupt jump table | D (WaveX) |
| 0x1FFFF7A0-0x1FFFF80F | unique ID, factory values, flash size, option bytes, **if** the FT32F072 keeps the STM32F072's addresses | I |

## SPI flash layout (stock)

From one radio's backup, per WaveX; other production runs may differ.

| Range | What |
| --- | --- |
| below 0x010000 | settings, channels, calibration (calibration records at 0xA020; crystal trim byte at 0xF216: 0-16, 8 = none, 0.5 ppm a step) |
| 0x020000-0x0EF000 | fonts and voice data |
| 0x100000 | boot picture, 240 x 320 RGB565 |
| 0x130000 | voice table |
| 0x170000-0x1FFFFF | empty on that radio (WaveX keeps its own data there) |

The chip is kept in deep power-down (0xB9) and woken (0xAB) only for a read or a write; left
awake it stops the power switch from working (D, WaveX). blowfang images do the same, and never
write below 0x170000.

## Pins

All **D** (WaveX's `docs/HARDWARE.md`); none checked on our radio.

| Function | Pins |
| --- | --- |
| K-plug serial | USART1 TX PA9, RX PA10 |
| PTT | PA10 low: the cable's receive line (WaveX waits about 48 ms of low before it counts) |
| SPI flash | SPI1 SCK PA5, MISO PA6, MOSI PA7, CS PA8 (low = selected), mode 3 |
| PA15 | raised by the stock firmware while it talks to the SPI flash; purpose unknown (I: perhaps a power hold) |
| LCD | D0-D7 PB8-PB15, CS PC10, D/C PC11, WR PC12, reset PF6, backlight PA4 (high = on) |
| Keypad | columns PB2-PB5 (pull-ups, low = pressed); rows PB12-PB15 driven low one at a time (the screen's D4-D7); OK and Back ground a column directly (PB3, PB2). The key at each crossing is in the table below |
| Side keys, knob | upper PD2, lower PF7; knob PC8 / PC9 |
| RF chip | 3-wire bus: clock PC13, data PC14, select PC15 |
| RF switching | receive paths: PC0 high = VHF (below 300 MHz), PC3 high = UHF, the other one low; transmit paths PC1 (UHF) / PC2 (VHF) |
| Audio | speaker amplifier PC4 (high = on); PA13 selects the source (low = FM chip, high = RF chip) |
| Lamps | red transmit PC6, receive PC7 |
| FM broadcast chip | 2-wire bus, data PF4, clock PF5, device byte 0x60 |
| GPS | power PB0 (low = on); USART2 PA2 / PA3, 9600 baud NMEA |
| Bluetooth | BLE serial module: power PC5 (high = on), UART PB6 / PB7 at 9600, link PA14 (high = connected); service FFE0, data characteristic FFE1 |
| Battery | ADC channel 1 (PA1) |

### Key positions

**D**: read from the key table in WaveX's source (its code for a key is row x 4 + column); none
pressed on our radio yet. The bring-up image shows each crossing as it is pressed, which is the
check.

| Row driven low | PB2 | PB3 | PB4 | PB5 |
| --- | --- | --- | --- | --- |
| none (the key grounds the column itself) | Back | OK | | |
| PB12 | 3 | 6 | 9 | # |
| PB13 | 2 | 5 | 8 | 0 |
| PB14 | 1 | 4 | 7 | * |
| PB15 | Up | Down | P2 | P1 |

Side keys: PD2 the upper, PF7 the lower (low = pressed).

## RF chip notes (stock firmware's use, per WaveX)

| | |
| --- | --- |
| Receive filter (reg 0x43) | 0x3028 wide, 0x4048 narrow |
| Signal strength (reg 0x67) | WaveX shows value / 2 - 140 as dBm; not calibrated against a generator |
| Squelch | the chip's own decision (reg 0x0C bit 1), thresholds in 0x78 (strength, set per frequency: open = 0x73 + level - a band correction, close = open - 1), 0x4F (noise) and 0x4D / 0x4E (crackle); stock opens after 5 positive looks and closes after 10 negative ones |
| One radio's readings | empty 462 MHz channel: strength 111, noise 45, crackle 48; strong 162 MHz station: 178, 33, 3 |

## A sibling with a public image: the UV-25 Plus

Read 2026-12-06 from Baofeng's published UV-25 Plus update (`UV25Pro_NRF_401+_V0.23_250522.kdhx`;
the file is not kept here). It matters because it is the template for rebuilding the UV-32's
page 0 after a dump ([radios/uv32/README.md](../radios/uv32/README.md)).

| | | |
| --- | --- | --- |
| Image | 105,400 bytes (103 packages), linked at 0x08001000, stack top 0x200059D0 (so more than 22 KB of RAM on that radio) | M (file) |
| File format | the packages as sent on the wire: packages 2 to N-3 already XORed with `KDHT` / `RBGI`; descrambled with the UV-21 tool's XOR it disassembles cleanly | M (file) |
| CPU | Cortex-M0 vector layout (no entries at 4 to 10), Thumb-1 code only | M (file) |
| Toolchain | Keil with its small C library (bit-loop divide, `__main` that sets the stack and calls the region loader), FT32F0/STM32F0 start-up file (the boot-memory check and SYSCFG remap in the reset handler) | I (file) |
| Page 0 | vectors, start-up and library code only; 18 entry points called from the other pages; firmware-dependent values: stack top, `main`, `SystemInit`, one table pointer, 8 handler addresses, 9 outgoing calls | M (file) |
| Region table | two rows at the end of the image; the second row's end is the stack top | M (file) |
| Same chip as the UV-32? | not known; same bootloader address, same CPU core, same vendor family | I |

## What this means for blowfang

- **Compute:** a 96 MHz Cortex-M0 with no divider: about the K6's class per MHz at twice its
  clock. The slim sotto encoder (27 MHz of M0) fits; so do the K6's receive modules (I).
- **Memory:** 120 KB of app flash (the K6's size) and 16 KB of RAM (the UV-21 Pro's): SURF and a
  module arena fit; a framebuffer for 240 x 320 does not.
- **Screen:** an 8-bit parallel write bus. Whether it can be read back (for screen grabs) depends
  on the panel's RD line, which nobody has traced; plan on draw hooks, not reads.
- **Hands-free:** the same reflash path as the UV-21 Pro, and the PTT line is the cable's receive
  line, so a cable left in can read as PTT there too.
- **New on this radio:** GPS (time and position for SAME timing, APRS, the clock modules), a BLE
  serial link (a phone or a keyboard bridge), and a hard-wired FM chip.

## To measure, once it is here

- The CPS read: ident, model and band replies, the 64 KB layout against the UV-21 Pro's.
- RF chip ID (4819 or 4829), SPI flash ID, the stock version screen.
- Whether the bootloader erases only the pages it is sent (the dumper's first pass).
- What PA15 does, and why an awake SPI flash keeps the radio on past its power switch.
- Receive levels with the Pluto as the far end (70 cm only for anything we send).

## Sources

- WaveX firmware and hardware notes (GPL-3; facts only): https://github.com/uv32-wavex/wavex-uv32
- CHIRP driver: https://github.com/kk7ds/chirp/blob/master/chirp/drivers/baofeng_uv17Pro.py
- The UV-21 Pro's bootloader, measured: [uv21-characteristics.md](uv21-characteristics.md)
