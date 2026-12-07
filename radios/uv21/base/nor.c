/* The UV-21 Pro base in C: the SPI flash on SPI1 (chip select PA2), read only, and what the base
 * reads from it at boot. SPDX-License-Identifier: MIT
 *
 * Read only: this file has no code that sends a write enable, program or erase, so nothing here
 * can change the owner's channels, settings or the factory calibration. The equivalence test
 * fails any SPI flash command outside the read set (sim/uv21/equiv.py, NOR_READ_ONLY).
 *
 * The layout (docs/uv21-characteristics.md, measured with the CPS and the K-plug reads; FACTS.md
 * "SPI flash reads" for the order the Rust image reads in):
 *   0xF000        the first high-power PA byte: 0xFF means no factory calibration
 *   0xF210, 11    audio: mic modulation, CTCSS, DCS, AF volume wide / narrow, ..., xtal index
 *   0xF0C0, 10    squelch open thresholds, levels 0-9; 0xF0D0, 10 the close thresholds
 *   0xF0E0 / F0F0 / F100 / F110, 16 each: squelch offsets for UHF 400, VHF 136, 200, UHF 350
 *   0x9000        settings: a wear-levelled sector (below)
 *   0xF200, 6     battery thresholds (blank or zero: 130 139 156 165 183 0)
 *
 * The settings sector: a 16-byte header whose bits mark slots used (cleared one by one, first bit
 * of the first byte first); 24 slots of 168 bytes + a CRC-16/XMODEM (little-endian) from 0x9010.
 * The Rust image reads the 3 header bytes that cover the 24 slots, takes the slot at the first
 * bit still set, and keeps its record only if the CRC matches; byte 16 of the record is the
 * backlight delay, 0-4 (0 = always on; capped at 4), else 2. */
#include "base.h"
#include "hw.h"

#define SPI1 SPI1_BASE
#define SETTINGS 0x9000u
#define SETTINGS_HDR 16u
#define SETTINGS_LEN 168u
#define SETTINGS_SLOTS 24u

static uint32_t xfer(uint32_t b) {
  while (!(SPI_STS(SPI1) & SPI_TDBE)) {
  }
  SPI_DT(SPI1) = b & 0xFFu;
  while (!(SPI_STS(SPI1) & SPI_RDBF)) {
  }
  return SPI_DT(SPI1) & 0xFFu;
}

void nor_init(void) {
  static const uint32_t pins[] = {PIN(PORT_A, 5), PIN(PORT_A, 6), PIN(PORT_A, 7)};
  for (int i = 0; i < 3; i++) {
    gpio_af(pins[i], 0);
    gpio_mode(pins[i], MODE_AF);
    gpio_pull(pins[i], PULL_NONE);
  }
  gpio_set(NOR_CS, 1);
  gpio_mode(NOR_CS, MODE_OUT);
  SPI_CTRL2(SPI1) = 0;
  SPI_CTRL1(SPI1) = SPI_MSTEN | SPI_MDIV(4) | SPI_SWCSEN | SPI_SWCSIL | SPI_SPIEN;  /* 3.75 MHz */
}

void nor_read(uint32_t addr, uint8_t *buf, uint32_t n) {
  gpio_set(NOR_CS, 0);
  xfer(0x03);
  xfer(addr >> 16);
  xfer(addr >> 8);
  xfer(addr);
  for (uint32_t i = 0; i < n; i++) buf[i] = (uint8_t)xfer(0xFF);
  while (SPI_STS(SPI1) & SPI_BF) {
  }
  gpio_set(NOR_CS, 1);
}

static uint16_t crc16_xmodem(const uint8_t *p, uint32_t n) {
  uint32_t c = 0;
  while (n--) {
    c ^= (uint32_t)*p++ << 8;
    for (int i = 0; i < 8; i++) c = c & 0x8000u ? (c << 1) ^ 0x1021u : c << 1;
  }
  return (uint16_t)c;
}

cal_t cal;

void nor_read_calibration(void) {
  uint8_t flag;
  nor_read(0xF000, &flag, 1);
  nor_read(0xF210, cal.audio, sizeof cal.audio);
  cal.factory = flag != 0xFF;
  if (cal.factory) {
    nor_read(0xF0C0, cal.sql_open, sizeof cal.sql_open);
    nor_read(0xF0D0, cal.sql_close, sizeof cal.sql_close);
    nor_read(0xF0E0, cal.sql_off[0], 16);         /* UHF 400 */
    nor_read(0xF110, cal.sql_off[1], 16);         /* UHF 350 */
    nor_read(0xF0F0, cal.sql_off[2], 16);         /* VHF 136 */
    nor_read(0xF100, cal.sql_off[3], 16);         /* 200 */
  }
}

/* the settings record's backlight delay, 2 if there is no good record */
uint32_t nor_read_backlight_setting(void) {
  uint8_t hdr[(SETTINGS_SLOTS + 7) / 8], rec[SETTINGS_LEN], crc[2];
  nor_read(SETTINGS, hdr, sizeof hdr);
  uint32_t slot = SETTINGS_SLOTS;
  for (uint32_t i = 0; i < sizeof hdr; i++) {
    if (hdr[i]) {
      slot = i * 8u + (uint32_t)__builtin_ctz(hdr[i]);
      break;
    }
  }
  if (slot >= SETTINGS_SLOTS) return 2;
  uint32_t a = SETTINGS + SETTINGS_HDR + slot * (SETTINGS_LEN + 2u);
  nor_read(a, rec, SETTINGS_LEN);
  nor_read(a + SETTINGS_LEN, crc, 2);
  if ((uint16_t)(crc[0] | crc[1] << 8) != crc16_xmodem(rec, SETTINGS_LEN)) return 2;
  return rec[16] > 4 ? 4 : rec[16];
}

void nor_read_battery_thresholds(uint8_t t[6]) {
  static const uint8_t blank[6] = {130, 139, 156, 165, 183, 0};
  nor_read(0xF200, t, 6);
  if (t[0] == 0x00 || t[0] == 0xFF)
    for (int i = 0; i < 6; i++) t[i] = blank[i];
}
