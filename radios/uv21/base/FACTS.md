# Facts for the C base

What the C base is written from, besides the chip's manual and code the project owns. Each fact
here was measured on the running Rust image in the emulator (`sim/uv21/equiv.py`, `tests/`) or on
the radio, not read off the GPL-3 source. A fact that can only be had by reading the source is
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
