/* SPDX-License-Identifier: MIT
 * The Mini's settings flash, READ ONLY: the external SPI NOR (2 MB, JEDEC C4 60 15 on our
 * radio) that holds the channels, the settings and the factory's calibration (0xF000 to
 * 0xF27F). It shares SPI1 with the display. For the system image and for a RAM module (plain
 * register writes, nothing of the image's is called), from the one loop that owns the display.
 *
 * Two commands exist here and no other: 0x9F (the ID) and 0x03 (read). The chip takes a write
 * or an erase only behind its "write enable" command (0x06), which this file never sends, so
 * nothing here can change what the factory stored.
 *
 * Facts used, no code, from the public GPL firmware for this board (fw/src/mini_app.c): the
 * chip's select is PA3, low = selected, with the panel's select (PB5) high; SPI1 in the mode
 * the display has it in, data out on PB1 and data in on its own pin PB2 (JieLi's spi.c: with
 * CON bit 12 set a write of 0xFF to BUF clocks a byte in); the read is 0x03 and three address
 * bytes, most significant first, the ID 0x9F. */
#ifndef MINI_SETFLASH_H
#define MINI_SETFLASH_H
#include "ac695n.h"

#define SF_CMD_ID   0x9Fu
#define SF_CMD_READ 0x03u
#define SF_SIZE     0x200000u

static inline int sf_done(void)
{
    for (uint32_t k = 0; !(SPI1_CON & SPI_CON_PND); k++) {
        if (k > 20000u)
            return 0;
    }
    return 1;
}

static inline int sf_put(uint32_t b)
{
    int ok;

    SPI1_BUF = b & 0xFFu;
    ok = sf_done();
    SPI1_CON |= SPI_CON_CLRPND;
    return ok;
}

/* n bytes behind a command: the ID (cmd SF_CMD_ID, addr not used) or the flash from addr on
 * (SF_CMD_READ). 1 when SPI1 was as the display code leaves it and finished every byte; 0 and
 * nothing is to be believed. The selects and SPI1 are left as found, the panel unselected. */
static inline int sf_read(uint32_t cmd, uint32_t addr, uint8_t *out, uint32_t n)
{
    uint32_t con = SPI1_CON;
    int ok;

    if (cmd != SF_CMD_ID && cmd != SF_CMD_READ)
        return 0;
    if (cmd == SF_CMD_READ && (addr >= SF_SIZE || n > SF_SIZE - addr))
        return 0;
    if (!(con & SPI_CON_ON) || !(con & SPI_CON_BIDIR) || (con & (SPI_CON_IN | SPI_CON_SLAVE | SPI_CON_WIDTH)))
        return 0;
    PORT_OUT(PORTB_BASE) |= 1u << PIN_LCD_CS;
    PORT_OUT(PORTA_BASE) &= ~(1u << PIN_NOR_CS);
    ok = sf_put(cmd);
    if (cmd == SF_CMD_READ)
        ok = ok && sf_put(addr >> 16) && sf_put(addr >> 8) && sf_put(addr);
    if (ok) {
        SPI1_CON |= SPI_CON_IN;
        for (uint32_t i = 0; i < n; i++) {
            SPI1_BUF = 0xFFu;
            if (!sf_done()) {
                ok = 0;
                break;
            }
            out[i] = (uint8_t)SPI1_BUF;
            SPI1_CON |= SPI_CON_CLRPND;
        }
        SPI1_CON |= SPI_CON_CLRPND;
        SPI1_CON &= ~(SPI_CON_IN | SPI_CON_PND);
    }
    PORT_OUT(PORTA_BASE) |= 1u << PIN_NOR_CS;
    return ok;
}

/* The factory's calibration, where the stock firmware looks (the GPL firmware's notes): the
 * transmitter's amplifier bias, a byte for each sixteenth of a band, at full and at low power */
#define SF_CAL_PA_HIGH_UHF 0xF000u     /* 400 MHz up, a byte for every 10 MHz */
#define SF_CAL_PA_HIGH_VHF 0xF010u     /* 130 MHz up, a byte for every 3 MHz */
#define SF_CAL_PA_LOW_UHF  0xF080u
#define SF_CAL_PA_LOW_VHF  0xF090u
#define SF_CAL_BATT        0xF200u     /* six battery thresholds, on the converter's 8-bit scale */
#define SF_CAL_FIRST       0xF000u
#define SF_CAL_END         0xF280u

#endif
