/* SPDX-License-Identifier: MIT
 * P33 byte access, written from the published protocol facts:
 * CON bit 0 selects; a byte goes out as DAT = byte, CON |= 0x10, wait while CON bit 1;
 * a write is (addr>>8)&3, addr&0xFF, value; OR sets 0x20 in the first byte. */
#include "ac695n.h"
#include "platform.h"

static void p33_byte(uint32_t b)
{
    P33_SPI_DAT = b & 0xFFu;
    P33_SPI_CON |= 0x10u;
    while (P33_SPI_CON & 0x02u)
        ;
}

static void p33_op(uint32_t op, uint32_t addr, uint32_t val)
{
    uint32_t irq = plat_irq_save();
    P33_SPI_CON |= 0x01u;
    p33_byte(op | ((addr >> 8) & 3u));
    p33_byte(addr);
    p33_byte(val);
    P33_SPI_CON &= ~0x01u;
    plat_irq_restore(irq);
}

void p33_or(uint32_t addr, uint32_t val) { p33_op(P33_OP_OR, addr, val); }
void p33_write(uint32_t addr, uint32_t val) { p33_op(0, addr, val); }
void wdt_clear(void) { p33_or(P3_WDT_CON, WDT_CLEAR); }
