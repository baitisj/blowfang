# Baofeng UV-5R Mini: characteristics and limitations

What the Baofeng UV-5R Mini on the bench can and can't do for this project, with no hardware
mod. **M** = measured by us (date, run), **I** = inferred, **D** = from documentation, vendor
code or public notes. Keep this current: a new finding goes here as well as in its own doc.
The port itself is described in [radios/uv5rmini/README.md](../radios/uv5rmini/README.md).

Status (2026-12-06): on the bench, on the cable the UV-21 used. It runs the public GPL build
(UV-5R_MINI_RADIO_MOD N39) with the trial build of our update core behind it (trial image 2 of
commit e44e313). Our core has run on it and has flashed it. The stock V0.05 image is on hamlet
for the way back.

## The radio

| | | |
| --- | --- | --- |
| Board | hold-8 screen `5RMINI NRFB`, firmware V0.05 | M, 12-06 (Jeff) |
| MCU | JieLi AC695N (BR23, pi32v2 instruction set, not ARM), 1 MB flash in the package, 192 KB RAM | D |
| RF chip | reports `0x4829` (BK4829, BK4819 family) | M, 12-06 N39 telemetry |
| Settings flash | external SPI NOR, JEDEC `C4 60 15` (2 MB), on SPI1 with the display | M, 12-06 N39 telemetry |
| Display | ST7735S, a 128x128 window in use, on SPI1; data/command on a pin of the RTC part (PR1) | D (GPL firmware) |
| Band limits (CPS `F` reply) | 136-174, 400-520, 220-260 MHz | M, 12-06 mini-backup-1 |
| Calibration | external flash 0xF000-0xF27F, readable by cable; crystal trim 9, battery table 140..205 | M, 12-06 mini-backup-1 |
| Battery reading | N39 telemetry `battery_raw` 174-177 on the charger at 100 % (3 bars; the low threshold is 140). Stock firmware reports no battery over the cable | M, 12-06 |

## Power

| | | |
| --- | --- | --- |
| Power knob | the knob feeds the radio; PB10 high keeps it fed after the knob is turned off; PB11 reads high while the knob is off | D (GPL firmware) |
| In our update core | trial images up to e44e313 hold PB10 and do not read the knob: in update mode the knob does not switch the radio off, the battery has to come off. Later builds let go when the knob is off and no update runs | I (code), not yet tried on the radio |
| Charging | the battery's own USB-C socket; it only charges | D |

## Cable and updates

| | | |
| --- | --- | --- |
| Cable | Baofeng K-plug USB cable (CH340); on hamlet the runner finds it by hub port (`cables.json` "uv5rmini") | M, 12-06 |
| CPS protocol | UV-17 Pro family, ident `PROGRAMCOLORPROU` answered with 06; full codeplug read, 0 bad blocks | M, 12-06 mini-backup-1 |
| Internal flash | not readable by cable (firmware, voice prompts, Bluetooth address); cable updates do not touch the bootloader | D |
| Stock update mode | PTT-A + `=` held at power-on, 9600 baud, then the loader at 38400 baud | M, 12-06 |
| Update time | 199-200 s for the whole app area (0x78000), three times out of three, `RESULT 0x00 in loader` | M, 12-06 |
| N39's listener | takes a cable update at any time while N39 runs, no keys | M, 12-06 |
| After an update | the loader leaves its result record in RAM (0x2FF88) and restarts the chip; the record is still there at the application's first instruction | M, 12-06 (trial image 1 entered our core through it) |
| Our update core | entered with no key held at the first start after trial image 1's update, answered the ping, took trial image 2, handed over to the bootloader, and the loader it stored wrote the app area; N39 ran afterwards | M, 12-06 job mini-trial-e44e313-4-trials |
| Transmitter during all of this | never keyed (`tx_count` 0) | M, 12-06 |

## Not yet known

- Whether our update screen shows (SPI1 clock after the bootloader, the divider, the PR1 pin): the first run was unattended.
- Whether the factory bootloader equals the SDK's (the update through it worked; a byte compare against the stock image is still open).
- Display read-back (RDDID on PB1, then PB2): planned for the first system image.
