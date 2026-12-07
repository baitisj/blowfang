# Baofeng UV-5R Mini: characteristics and limitations

What the Baofeng UV-5R Mini on the bench can and can't do for this project, with no hardware
mod. **M** = measured by us (date, run), **I** = inferred, **D** = from documentation, vendor
code or public notes. Keep this current: a new finding goes here as well as in its own doc.
The port itself is described in [radios/uv5rmini/README.md](../radios/uv5rmini/README.md).

Status (2026-12-07): on the bench, on the cable the UV-21 used. It holds the public GPL build
(UV-5R_MINI_RADIO_MOD N39) with the trial build of our update core and BLOWFANG system image 4
behind it (trial image 1 of commit 02ab94e, keyed); image 4 runs until the next power cycle,
which gives N39. Image 4 listens (BK4829, receive only: it cannot key the chip) and takes
signed modules over the cable into RAM, so what comes next needs no flash: a module has run
from RAM, one that hangs was ended by the watchdog with our image back up by itself, and a
level test against the Pluto ran as a module, and so did SURF (the UV-21's band surfing on
this glass), which heard the bench's CW wake. Before it, our images had drawn their screen,
read the RF chip, every key and the display (registers and pixels), and handed the radio back
to our core over the cable. A round trip from N39 to our own image and back, and a step from
one of our images to the next, need nobody at the radio. The stock V0.05 image is on hamlet
for the way back.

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
| Receiver, our driver | image 4 (`system/rf.c`): reset, the stock start table, tune, receive. At its start it reported `rf=4829 r30=BFF1 hz=440850000 tune=1`: the frequency word reads back and the chip is in its receive state. Tuned over the cable and by a module to 435, 440.825 to 441.35, 445 and 162.55 MHz, each read back | M, 12-07 jobs mini-trial-02ab94e-8-next, mini-floor-1 |
| Receiver, level | register 0x67 (nine bits), read as dBm = raw / 2 - 174 by the chip's own scale (not yet set against a calibrated source). Quiet channel on 440.850 with the room quiet: raw 105 to 110 (about -120). The Pluto on the bench at TX gain -50, -40, -30 dB read raw 159, 178, 201 (-94.5, -85, -73.5): 19 and 23 units for 10 dB, so about 2 units a dB as the scale says; gains -89 and -80 stayed at the floor. Readings a second apart agree within 2 or 3 units | M, 12-07 job mini-levels-1 |
| Receiver, squelch | with the stock start value (register 0x78 = 0x5957) and the chip's noise and glitch indicators, the squelch bit (0x0C bit 1) opened at the Pluto's -50 dB step (raw 159, about -94.5; noise 25 to 33, glitch 0 to 2) and was shut at -60 and below (noise 50 to 58, glitch 47 and up) | M, 12-07 same job |
| Receiver, audio to the speaker | **works.** With the monitor on (MENU: register 0x47 = 0x6142, audio power PB8 and the speaker amplifier PB9 high) Jeff heard "nice loud static hiss" from the speaker. The cable's plug cuts the internal speaker, so the cable was out for this; the image ran on without it | M, 12-07 03:25Z, Jeff's ear |
| <!-- SITE-SPECIFIC --> Receiver, room noise | the quiet level on every UHF frequency tried (435 to 445 MHz) went from raw 109 to 133 to 136 within a second at 03:09:39Z and stayed; a fresh tune did not change it and no register differed. On 162.55 MHz it read 109 then (90 some minutes earlier). Noise in the room, not the receiver: Jeff was at the bench with the garage's lights on (they do this to the K6 too: [k6-fesw.md](k6-fesw.md)). The ladder's -70 and -60 points fell into it and are to be taken again with the garage dark. 162.55 MHz served only as a second quiet spot: nobody expects this antenna, flat on a metal bench, to hear the weather band | M, 12-07 jobs mini-levels-1, mini-regs-1, mini-floor-1; the cause by Jeff's word, 03:24Z |
| RF registers | all of 0x00 to 0x7F read by a module as the image left them (`mod/regs.c`; the run's `mini-system.out`). 0x7E reads `303E` as written, with a signal or without: the automatic gain's place does not show there | M, 12-07 job mini-regs-1 |
| Timer | timer 2 from the crystal with divider 512 counts at the 46,875 Hz reckoned: the image's `ms=` went from 14,074 to 80,913 between two reports 66.8 s apart on the PC | M, 12-07 jobs mini-trial-02ab94e-8-next, mini-arena-1 |
| Watchdog | the P33 register (0x80) reads `1C` when our image starts: running, 4 s. A read is the address with bit 7 of the first byte set, then 0x5E as the third byte. The image feeds it; a module's run sets the same 4 s and puts back what was found | M, 12-07 (`wd=1C` in every report) |
| Code in RAM | a module linked for 0x10000 (the arena: 88 KB), sent over the cable in lines with a CRC, checked (SipHash tag under the module key, a serial that only goes up) and called there: `hello` said `ram 00010670 +88464`, read the chip, was refused a write to register 0x30 (`w30 -1`), tuned to 162.55 MHz and back, drew, and returned `5AFE` after 323 ms. Upload and run together: 8.5 s for 1.6 KB | M, 12-07 job mini-arena-1 |
| RAM across a watchdog reset | **it lives.** A module that loops for ever was ended by the watchdog; the record the image had left in RAM (result 0x5AB2) took the trial entry into our core, the core started the system image again, and 6.7 s after the module's last line the image reported `mod=4` and said which module it was. A module that hangs costs no flash | M, 12-07 job mini-arena-2 |
| Screen grab on the radio | `BFSG`: 128 x 128, 153 lines, CRC good, the screen as drawn (BLOWFANG 4 / 440.8500 / -122 SHUT / UP DN MENU) | M, 12-07 job mini-arena-1 |
| SURF as a RAM module | `mod/surf.c` (the UV-21's SURF on this glass, the frequency axis down the screen), 14.9 KB, sent in 64 s and run from RAM for 300 s: `surf 70cm 440.850 25k`, then `end sw=28`: 28 full sweeps, about 10 s each with the bursts' parked time taken off (a tune through the image costs 30 ms and its bus time; the PC model had said 6.6 s). The image came back by itself and returned `0006BA12` (440,850 kHz) | M, 12-07 job mini-surf-1 |
| SURF on the stripes | the same module with a bin on two colour stripes (127 bins in 85 pixel rows) and the history strip's brightness for the level, 15.1 KB, run for 480 s with three Pluto bursts on 440.850: `wake 440.8500 -79 -100`, the keys worked (`sel 441.4750 ...`), `end sw=28`: a sweep of 127 bins takes about 17 s on image 4. Jeff, looking at it: "Awesome. Now we just need to get the band scan going a little faster" | M 12-07 job mini-surf-2 |
| Tune by the frequency registers alone | not possible: `mod/hop.c` against a steady -30 dB Pluto carrier on 440.850 (raw level 183 to 192 on it, 123 to 133 off it). After the image's tune to the carrier, writing 0x38 and 0x39 for a frequency 25 kHz to 10 MHz away left the level on the carrier; after the image's tune away, writing them back left it at the floor. The chip takes a new frequency only when receive is armed again (register 0x30) | M 12-07 job mini-hop-1 |
| Bus speed, image 4 | one register read 1.144 ms, one write 1.187 ms (50 timed by the module, the same in 56 rounds): the bit-banged three-wire bus with its long waits. The image's tune (twelve writes, three reads, 30 ms) is therefore about 50 ms. The time is the waits: a pass of the image's wait loop takes 0.375 us (a million timed from RAM, job mini-spin-1), so its 60 passes a half bit are 23 us, fifty of them a register | M 12-07 jobs mini-hop-1, mini-spin-1 |
| CW wake | SURF's wake check on 440.850 (a read 20 dB over a floor it learns): the Pluto's identified burst at TX gain -30 dB, begun 03:48:02.97Z, was reported `wake 440.8500 -74 -109` at 03:48:05.35Z, 2.4 s in. -74 dBm is what the level test read for that gain; the floor of -109 is the raised floor of the room-noise row above. The burst at -45 dB came while the floor was first being learned and was not reported | M, 12-07 same job |
| Colour stripes | The three colours of a pixel lie above one another, blue on top, then green, then red (the panel is driven turned, `MADCTL` 0xA8). By eye and a macro photo: `mod/stripes.c` drew the UV-21's stripe text four ways and waited for a key; the two samples made for stripes side by side looked alike, of the two made for stripes above one another the blue-on-top one was better, and the radio kept the pick (`peek pick 4`, read back by a second module). So the UV-21's 4-pixel font, which puts columns on stripes, gains nothing here; rows can go on the stripes (a 7-row letter in 4 2/3 pixel rows, a line 6 pixels instead of 8), and narrower text takes narrower letters. A second run showed three letter widths with their rows on the stripes: the narrowest, three dots in a 4 x 6 pixel cell (32 letters a line), "was still nice and readable" and is SURF's small text | M 12-07 |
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
| The arena image | image 2, asked with `BFUP`, handed over to our core; the core took trial image 1 of 02ab94e, keyed with the module key at staging (`RESULT 0x00 in loader`, 200 s), and image 4 answered 16 s later. Nobody at the radio | M, 12-07 job mini-trial-02ab94e-8-next |
| One entry only | after the no-key entry, the next power-on started N39: the result record is spoiled before the core starts | M, 12-06 job mini-trial-4dc95d6-5-trial1-look, then Jeff's power cycle |
| Transmitter during all of this | never keyed (`tx_count` 0) | M, 12-06 |

## Not yet known

- Whether the factory bootloader equals the SDK's (the update through it worked; a byte compare against the stock image is still open).
