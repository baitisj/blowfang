# Facts for the C base

What the C base is written from, besides the chip's manual and code the project owns. Each fact
here was measured on the running Rust image in the emulator (`sim/uv21/equiv.py`, `tests/`) or on
the radio, unless it is marked "source". A fact that can only be had by reading the source is
written here first, with where it came from, and the C is written from the note.

## Which Rust files are whose

`radios/uv21/fw` is a fork of bf-5rh-firmware-open (GPL-3), vendored at e52b236 in commit
92151fda (2026-11-23). These files came with it and are treated as a black box: `main.rs`,
`flash_map.rs`, `app/`, `device/` (radio, display, keypad, storage), `drivers/` (fd6818b, norflash,
st7735), `hal/` (adc, clock, delay, stackprobe, uart, uptime), `board/` (all but `pin.rs` and
`rxpath.rs`), `ui/` (all but the files below).

These were added by this project afterwards (Jeff's copyright): `board/pin.rs`, `hal/con.rs`
(port 1), `ui/font55.rs` (port 3), `surf.rs` (port 6), `board/rxpath.rs` (port 12), `umod.rs`
(port 14), `hal/arena.rs` (11-26), `ui/mono.rs` and `ui/mono_glyphs.rs` (11-28), `sotto.rs`
(11-28). Their behaviour is documented in this repository's own docs and tests too.

## Boot (stage A)

- Before the clock moves, if the bootloader left USART1 on (APB2EN bit 14, CTRL1 UEN and TEN),
  one line: `blowfang uv21 port start`, flushed.
- From the bootloader's clock (PLL on and locked, system clock on it at 48 MHz) the Rust image
  writes, in order: CRM_CFG with SCLKSEL cleared (HICK), CRM_CTRL with PLLEN cleared, CRM_CTRL =
  HICKEN, FLASH_PSR = 0x153, CRM_PLL = 0, CRM_CFG = 0x20348000 (x30, HICK/2, ADC /6), CRM_CTRL =
  0x01000003, CRM_MISC2 = 0x30, CRM_CFG = 0x20348002, CRM_MISC2 = 0. From a cold start (all
  zero) the first two are skipped.
- Then AHBEN 0x004E0000, APB2EN 0x00005200 (ADC, SPI1, USART1), APB1EN 0x00004100 (TMR14,
  SPI2); TMR14 DIV 0x2EDF, PR 0xFFFF, SWEVT, CTRL1 = 1 (100 us ticks); USART1 BAUDR 0x412,
  CTRL1 0x202C (UEN, RDBFIEN, TEN, REN); SCB_VTOR 0x08001000; USART1 at IRQ 27 (vector slot 43).
- Banner: `blowfang uv21 port 21 build=<id> sclk_mhz=78 power_sense_ok=<0|1> rx_only=1
  nor_read_only=1`, then (stage B) `rf id=4829`, `calibration applied=<0|1>`, then `boot done`.

## Power switch

- PA15 is the switch's sense line, a floating input; high means the switch is off.
- If it read low ("on") at boot (`power_sense_ok=1`): once it reads high, the image writes the
  RF chip's GPIO register (REG_33) off, drops the power latch PA8, and parks (measured: latch low
  about 200 ms after the line goes high).
- If it read high at boot (`power_sense_ok=0`): the image never switches off by it (measured: 2 s
  of SURF with the line high, the latch stays up).

## The bootloader's command 42

- The frame is `AA 42 00 00 00 83 F4 EF` (`tools/uv21_kdh.py kdh_frame(0x42, 0)`); its last byte
  resets the MCU (AIRCR 0x05FA0004). Half a frame, or one broken off, does nothing.

## Drivers (stage B)

Measured means recorded from the running Rust image (`sim/uv21/equiv.py`, its boot segment and
probes with a made-up SPI flash). "Source" marks the facts that could only be had by reading
`../fw`, noted here first, with the file, and the C written from this note.

### Pins at boot (measured, in each pin's own order)

PA0, PA1 analog, no pull (VOX level, battery). PB2 output then high (speaker amplifier). PA4
low then output (the FM chip's I2C clock). PA3 high then output. PB8 (panel reset) high then
output. PF7 (backlight) output low. Rows PC13, PC14, PF6, PB14 inputs with pull-ups; columns
PB0, PB4, PB9, PB10, PB11 high then output. RF bus PB3 (SCN, high), PB5, PB6 outputs. SPI1 on
PA5-7 (AF0, no pull), PA2 its chip select (high, output). Panel: PB12 chip select, PC15 D/C,
PB13/PB15 SPI2 (AF0). After the RF setup: PA13 high (still SWD, pull-up dropped), PA14's
pull-down dropped, then both outputs (the receive band switch, UHF: `board/rxpath.rs`, ours).
Just before `boot done`, PF7 high.

### RF bus and chip setup

- Timing (measured): a write is 50 us, a read 52 us, at 1 us a half bit. Bit order and edges
  (source, `drivers/fd6818b.rs`): each bit SCK low, SDA set, wait, SCK high, wait; a read turns
  SDA to an input with pull-up after the address and SCK low, waits, then for 16 bits SCK high,
  sample, wait, SCK low, wait; then SDA back to an output, SCN high, wait, SDA and SCK low.
- The setup (measured, 69 transactions; the stock firmware's own, docs/uv21-characteristics.md):
  read REG_00 (`rf id=4829`), then the writes in `bk.c`'s two tables with two read-modify-writes
  between: REG_40 keeps its top nibble and takes 0x050A; REG_31 loses bit 1 (source: those
  masks). Then REG_07 = 0x61CE, REG_33 = 0xFF00, REG_3F = 0. After the calibration reads, REG_33
  read and written with bit 13 cleared (GPIO5 an output, low; source: the bit's meaning).
- The receive-only gate (ours, port 1, docs and this repository's tests): REG_30 with any of
  0x00F0 set loses 0x000E; REG_36 always 0x0022; REG_33 never has 0x001C.

### Panel setup (measured)

PB8 high, 10 ms, low, 10 ms, high, 120 ms, sleep out (0x11), 120 ms, then B1 05 3A 3A, B2 05 3A
3A, B3 05 3A 3A 05 3A 3A, B4 03, C0 62 02 04, C1 C0, C2 0D 00, C3 8D 6A, C4 8D EE, C5 12, E0 and
E1 (16 bytes each, in `panel.c`), FC 8C, 36 00, 3A 05, 10 ms, display on (0x29), then the whole
128 x 160 window written black. SPI2 CTRL1 0x354 (master, /8, software chip select), SPI1 CTRL1
0x364 (/32), CTRL2 0.

### SPI flash reads at boot (measured; the layout is docs/uv21-characteristics.md's)

0xF000 1 byte, 0xF210 11; if the first isn't 0xFF (`calibration applied=1`): 0xF0C0 10, 0xF0D0
10, 0xF0E0 16, 0xF110 16, 0xF0F0 16, 0xF100 16. Then 0x9000 3, the settings slot 168 + 2,
0xF200 6. With a calibration present no RF write changes, at boot or in 1 s of SURF (measured):
the values only feed transmit and the squelch of the VFO screen, which port 14 removed.

Source (`device/storage.rs`, `flash_map.rs`, `common-rs/src/wear_leveled.rs`): the settings
sector has a 16-byte header of slot bits; 24 slots of 168 bytes + CRC-16/XMODEM, little-endian,
from 0x9010; the current slot is the first header bit still set (a save writes the next slot,
then clears the current one's bit); byte 16 is the backlight delay, capped at 4. Battery
thresholds read 0 or 0xFF first byte: 130 139 156 165 183 0.

### Keys, battery, backlight

- Key numbers (measured: the console's `key id=NN` for each key): digits 0-9 = 00-09, * 0a,
  # 0b, MENU (ring centre) 0c, EXIT 0d, UP 0e, DOWN 0f, VFO/MR 10, A/B 11, bottom side key 12, top
  13, middle 14.
- Source (`device/keypad.rs`): a scan tries the side keys, then each column 5 us after driving
  it, first row low wins; a key counts after two equal scans; long press at 1 s for UP, DOWN,
  VFO/MR, *, #, 0, EXIT and the three side keys; UP/DOWN repeat at 1.5 s then every 100 ms; 8
  events queued, the oldest dropped. SURF takes UP/DOWN on the press and repeats, the others on
  release or long (`surf.rs`, ours).
- Battery (source: `app/mod.rs`, `hal/adc.rs`): ADC channel 1 at sample time 6, software
  trigger; bars from the raw value >> 4 against thresholds 5, 4, 3, 2 (above the sixth: 4 bars).
  Measured: one read at boot, before the backlight goes on.
- Backlight (source: `app/mod.rs`): off after the delay x 5 s with no key (100 housekeeping rounds
  of 50 ms a step; 0 = always on). Measured: 10.9 s with no settings in the Rust port, its rounds
  paced by SURF at about 54 ms.
