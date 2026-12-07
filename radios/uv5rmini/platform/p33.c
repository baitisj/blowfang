/* SPDX-License-Identifier: MIT
 * P33 byte access, written from the published protocol facts:
 * CON bit 0 selects; a byte goes out as DAT = byte, CON |= 0x10, wait while CON bit 1;
 * a write is (addr>>8)&3, addr&0xFF, value; OR sets 0x20 in the first byte, AND 0x40.
 * A read (JieLi's p33_rx_1byte, cpu.a p33.c, Apache-2.0, read for the fact): 0x80 in the first
 * byte, the address, then a third byte of 0x5E; the value is in DAT when that byte is done. */
#include "ac695n.h"
#include "platform.h"

static void p33_byte(uint32_t b)
{
    P33_SPI_DAT = b & 0xFFu;
    P33_SPI_CON |= 0x10u;
    /* a byte takes microseconds; the bound only keeps a dead interface from stopping the core */
    for (uint32_t k = 0; (P33_SPI_CON & 0x02u) && k < 100000u; k++)
        ;
}

/* An address with bit 15 set is in the RTC part (JieLi's R3_ registers): CON bit 8 selects it. */
static void p33_op(uint32_t op, uint32_t addr, uint32_t val)
{
    uint32_t irq = plat_irq_save();
    if (addr & 0x8000u) {
        P33_SPI_CON |= 0x101u;
    } else {
        P33_SPI_CON &= ~0x100u;
        P33_SPI_CON |= 0x01u;
    }
    p33_byte(op | ((addr >> 8) & 3u));
    p33_byte(addr);
    p33_byte(val);
    P33_SPI_CON &= ~0x101u;
    plat_irq_restore(irq);
}

uint32_t p33_read(uint32_t addr)
{
    uint32_t irq = plat_irq_save(), v;

    if (addr & 0x8000u) {
        P33_SPI_CON |= 0x101u;
    } else {
        P33_SPI_CON &= ~0x100u;
        P33_SPI_CON |= 0x01u;
    }
    p33_byte(0x80u | ((addr >> 8) & 3u));
    p33_byte(addr);
    p33_byte(0x5Eu);
    v = P33_SPI_DAT & 0xFFu;
    P33_SPI_CON &= ~0x101u;
    plat_irq_restore(irq);
    return v;
}

void p33_or(uint32_t addr, uint32_t val) { p33_op(P33_OP_OR, addr, val); }
void p33_and(uint32_t addr, uint32_t val) { p33_op(P33_OP_AND, addr, val); }
void p33_write(uint32_t addr, uint32_t val) { p33_op(0, addr, val); }
void wdt_clear(void) { p33_or(P3_WDT_CON, WDT_CLEAR); }
