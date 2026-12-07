# Baofeng UV-5R Mini: characteristics and limitations

What the Baofeng UV-5R Mini on the bench can and can't do for this project, with no hardware
mod. **M** = measured by us (date, run), **I** = inferred, **D** = from documentation, vendor
code or public notes. Keep this current: a new finding goes here as well as in its own doc.
The port itself is described in [radios/uv5rmini/README.md](../radios/uv5rmini/README.md).

Status (2026-12-06): on the bench, on the cable the UV-21 used. It holds the public GPL build
(UV-5R_MINI_RADIO_MOD N39) with the trial build of our update core and BLOWFANG system image 2
behind it (trial image 1 of commit 049b42e); image 2 runs until the next power cycle, which
gives N39. Our core has flashed it twice; its update screen and the knob have been seen to
work; our system images have started by themselves after their updates, drawn their screen,
read the RF chip, read every key, read the display back (registers and pixels), and, asked
over the cable, handed the radio back to our core for the next update. A round trip from N39
to our own image and back, and a step from one of our images to the next, need nobody at the
radio. The stock V0.05 image is on hamlet for the way back.

## The radio

| | | |
| --- | --- | --- |
| Board | hold-8 screen `5RMINI NRFB`, firmware V0.05 | M, 12-06 (Jeff) |
| MCU | JieLi AC695N (BR23, pi32v2 instruction set, not ARM), 1 MB flash in the package, 192 KB RAM | D |
| RF chip | reports `0x4829` (BK4829, BK4819 family) | M, 12-06 N39 telemetry |
| RF chip, our code | register 0 read as `4829` by system image 0 over the three-wire bus (chip select PC1, clock PA10, data PC0, most significant bit first, the data sampled with the clock high) | M, 12-06 job mini-trial-324fae3-5-system |
| RF chip across a restart | register 0x30 read `BFF1` at our image's start, the receive state N39 had left (its telemetry showed the same value all day): the chip keeps its registers when the MCU restarts, so an image must set the chip up itself and not assume reset values | M, 12-06 same job |
| Settings flash | external SPI NOR, JEDEC `C4 60 15` (2 MB), on SPI1 with the display | M, 12-06 N39 telemetry |
| Display | ST7735S, a 128x128 window in use, on SPI1; data/command on a pin of the RTC part (PR1) | D (GPL firmware) |
| Display read-back, by hand | "read ID" (0x04, 25 clocks) and 0xDA clocked by hand with SPI1 switched off: all ones on PB1 and on PB2, in images 0, 1 and 2 (`lcd1=1FFFFFF lcd2=1FFFFFF id1=FF`). Why is not known, and nothing needs it | M, 12-06 jobs mini-trial-324fae3-5-system, mini-trial-97638fb-5-system, mini-trial-049b42e-8-next |
| Display read-back, through SPI1 | **works.** A command sent as the display code sends it, then SPI1 switched to receive on its one data line (CON bit 3 clear, bit 12 set, 0xFF written to BUF for every byte, as JieLi's `spi.c`), PB1's own driver off. "Read ID" (0x04): `41BB07FF` = one idle bit of 0, then `83 76 0F`, then ones. "Read MADCTL" (0x0B) `A8`, "read pixel format" (0x0C) `05`, "read power mode" (0x0A) `9C`: what we wrote comes back as written, with no idle bit. The clock edge SPI1 samples on makes no difference. With SPI1 on two data lines its input pin PB2 sees only ones: the panel's line does not reach PB2 | M, 12-06 jobs mini-trial-97638fb-5-system, mini-trial-049b42e-8-next |
| Display, pixels read back | **works**, so a screen grab needs no copy of the screen in RAM. Three pixels written F800, 07E0, 001F, then "read memory" (0x2E): nine idle bits, then `F8 00 00`, `04 FC 04`, `00 00 F8`: three bytes a pixel, red, green, blue, six bits each in a byte's top bits (red's and blue's sixth bit is green's lowest), and the read goes round inside the window. The same framing as the UV-21's panel | M, 12-06 job mini-trial-049b42e-8-next |
| Panel ID | `83 76 0F` (the UV-21's ST7735S says `7C 89 F0`, the same with every bit turned over; the registers above show that reads are not complemented here, so it is this module's own ID) | M, 12-06 |
| Port input register | does not show a pin that is an output: PB0, PB1 and PB5, driven high and low, read low both times (`loop=2A`) | M, 12-06 job mini-trial-049b42e-8-next |
| Keys at rest | no key and no PTT read as down (`key=FF ptt=0`) with the matrix scanned as the GPL firmware does | M, 12-06 same job |
| Key map | 16 matrix keys, 4 direct keys, 2 PTTs, every one pressed once by a person and read as one clean press and release (no bounce, no doubles, 23 inputs in 37 s). Top row VFO/MR, minus, A/B = direct D3, D2, D1; MENU, up, down, EXIT = column 0 rows 3..0; 1, 2, 3, star = column 3 rows 3..0; 4, 5, 6, 0 = column 2 rows 3..0; 7, 8, 9, hash = column 1 rows 3..0; side: upper PTT = PTT-A (PA4), lower PTT = second PTT (PA12), side key = direct D0. Columns PA6..PA9 one low at a time, rows PC2..PC5; with every column high the rows read the direct keys. The same, position for position, as the public firmware's table | M, 12-06 job mini-trial-97638fb-7-keys (Jeff at the radio) |
| Display, our driver | `platform/lcd.c` after the bootloader, SPI1 divider 7: the update screen (BLOWFANG / UPDATE / TRIAL 1 / READY, white on black, backlight on) shows as drawn. So the SPI1 clock runs after the bootloader, the divider is usable and the PR1 access through the RTC part works | M, 12-06 (Jeff at the radio) |
| Display, a system image's screen | system image 0's screen (BLOWFANG 0 / RF 4829 / LCD FFFFFF / KEY NONE, the same driver, started by the core and set up again by the image) shows as drawn | M, 12-06 (Jeff at the radio) |
| Band limits (CPS `F` reply) | 136-174, 400-520, 220-260 MHz | M, 12-06 mini-backup-1 |
| Calibration | external flash 0xF000-0xF27F, readable by cable; crystal trim 9, battery table 140..205 | M, 12-06 mini-backup-1 |
| Battery reading | N39 telemetry `battery_raw` 174-177 on the charger at 100 % (3 bars; the low threshold is 140). Stock firmware reports no battery over the cable | M, 12-06 |

## Power

| | | |
| --- | --- | --- |
| Power knob | the knob feeds the radio; PB10 high keeps it fed after the knob is turned off; PB11 reads high while the knob is off | D (GPL firmware) |
| In our update core | trial images up to e44e313 hold PB10 and do not read the knob: in update mode the knob does not switch the radio off, the battery has to come off. From 4dc95d6 the core lets go when the knob is off and no update runs: the knob switched the radio off from the update screen, and on again started N39 | M, 12-06 (Jeff at the radio, trial image 1 of 4dc95d6) |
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
| A system image behind the trial core | after trial image 1 of 324fae3 went on through N39's listener (`RESULT 0x00 in loader`, 199 s), the trial entry took the loader's record, the core found the system image valid and started it; 15 s after the loader's result the image answered `BFID` at 9600 baud on the first try | M, 12-06 job mini-trial-324fae3-5-system |
| A system image's request for update mode | system image 0, asked with `BFUP` on the cable, answered `BFSY 0 restart`, left its request record in RAM and reset the chip (P33 soft reset); the trial entry took the record and our core was in update mode: 13 s later N39's telemetry was silent and the update ping was answered on the first try. The core then took trial image 2 (`RESULT 0x00 in loader`, 200 s) and N39's telemetry answered after it. So a record our own code leaves in RAM lives through the soft reset, as the loader's does | M, 12-06 job mini-trial-324fae3-6-back |
| One system image to the next | image 1, asked with `BFUP`, handed over to our core; the core took trial image 1 of the next build (an odd stamp; `RESULT 0x00 in loader`, 200 s) and, at the first start after it, started image 2, which answered 15 s after the loader's result. The public firmware never ran in between | M, 12-06 job mini-trial-049b42e-8-next |
| One entry only | after the no-key entry, the next power-on started N39: the result record is spoiled before the core starts | M, 12-06 job mini-trial-4dc95d6-5-trial1-look, then Jeff's power cycle |
| Transmitter during all of this | never keyed (`tx_count` 0) | M, 12-06 |

## Not yet known

- Whether the factory bootloader equals the SDK's (the update through it worked; a byte compare against the stock image is still open).
