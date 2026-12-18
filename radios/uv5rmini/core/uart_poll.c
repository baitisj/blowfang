/* SPDX-License-Identifier: Apache-2.0
 * The cable UART of the Mini update core: UART1 (0x1E2100) on the K-plug, DMA receive, polled.
 *
 * This restates the UART driver inside JieLi's update library (fw-AC63_BT_SDK, Apache-2.0,
 * commit fdc018de81629e21e594d677cf05f87d288be0f0, cpu/br23/liba/update.a,
 * lib/update/code_v2/cpu/br23/uart_update_driver.c), read from its LLVM bitcode: the same
 * register writes in the same order, and the same function names, so JieLi's protocol source
 * (uart_update.c) uses it unchanged. One thing differs: JieLi's driver works from interrupt 19;
 * the core runs with interrupts off, so uart_poll() does the interrupt routine's work when the
 * main loop calls it, and uart_update_write() waits for the transmit flag itself. The pins are
 * set up by JieLi's own gpio.c (cpu.a), as in the original. */
#include "jl.h"
#include "../platform/ac695n.h"
#include "../platform/platform.h"

#define UT_CON0   REG32(0x1E2100u)
#define UT_CON1   REG32(0x1E2104u)
#define UT_BAUD   REG32(0x1E2108u)
#define UT_OTCNT  REG32(0x1E2110u)
#define UT_TXADR  REG32(0x1E2114u)
#define UT_TXCNT  REG32(0x1E2118u)
#define UT_RXSADR REG32(0x1E211Cu)
#define UT_RXEADR REG32(0x1E2120u)
#define UT_RXCNT  REG32(0x1E2124u)
#define UT_HRXCNT REG32(0x1E2128u)

#define CON_EN     0x0001u   /* with 0x0040 (receive by DMA): the 0x6D the original sets */
#define CON_TXIE   0x0004u
#define CON_RXIE   0x0008u
#define CON_OTIE   0x0020u
#define CON_RDC    0x0080u   /* latch the received count */
#define CON_CLROT  0x0400u
#define CON_OTPND  0x0800u
#define CON_CLRRX  0x1000u
#define CON_CLRTX  0x2000u
#define CON_RXPND  0x4000u
#define CON_TXPND  0x8000u
#define CON_CLEAR  (CON_CLRTX | CON_CLRRX | CON_CLROT)       /* 0x3400 */

#define DMA_SIZE 544u

int gpio_set_pull_down(u32 gpio, int v);
int gpio_set_pull_up(u32 gpio, int v);
int gpio_set_die(u32 gpio, int v);
int gpio_set_hd(u32 gpio, int v);
int gpio_set_output_value(u32 gpio, int v);
int gpio_set_direction(u32 gpio, int in);
int gpio_output_channle(u32 gpio, int ch);
int gpio_uart_rx_input(u32 gpio, int ut, int ch);
int clk_get(const char *name);

static uart_update_cfg cfg;
static u8 dma_buf[DMA_SIZE] __attribute__((aligned(4)));
static u32 ot_cnt;
static u8 tx_done;
static void (*rx_cb)(void *buf, u32 len);

void uart_update_set_baud(u32 baud)
{
    ot_cnt = (u32)(clk_get("lsb") / 1000000) * (30000000u / baud);
    UT_OTCNT = ot_cnt;
    UT_BAUD = ((u32)clk_get("uart") / baud >> 2) - 1u;
}

static void rx_arm(void)
{
    UT_RXSADR = (u32)dma_buf;
    UT_RXEADR = (u32)dma_buf + DMA_SIZE;
    UT_RXCNT = DMA_SIZE;
    UT_OTCNT = ot_cnt;
}

void uart_hw_init(const uart_update_cfg *c, void (*cb)(void *buf, u32 len))
{
    cfg = *c;
    UT_CON1 = 0;
    UT_CON0 = CON_CLEAR;
    uart_update_set_baud(9600);
    UT_CON1 = (((u32)clk_get("uart") / 9600u) << 4) & 0x30u;
    UT_RXSADR = (u32)dma_buf;
    UT_RXEADR = (u32)dma_buf + DMA_SIZE;
    UT_RXCNT = DMA_SIZE;

    gpio_set_pull_down(cfg.tx, 0);
    gpio_set_pull_up(cfg.tx, 0);
    gpio_set_die(cfg.tx, 1);
    gpio_set_hd(cfg.tx, 0);
    gpio_set_output_value(cfg.tx, 1);
    gpio_set_direction(cfg.tx, 0);
    gpio_set_pull_down(cfg.rx, 0);
    gpio_set_pull_up(cfg.rx, 1);
    gpio_set_die(cfg.rx, 1);
    gpio_set_hd(cfg.rx, 0);
    gpio_set_output_value(cfg.rx, 0);
    gpio_set_direction(cfg.rx, 1);
    gpio_output_channle(cfg.tx, cfg.output_channel);
    gpio_uart_rx_input(cfg.rx, 1, cfg.input_channel);

    rx_cb = cb;
    UT_CON0 = CON_CLEAR;
    UT_CON0 |= 0x6Du;        /* on, DMA receive, and the three interrupt enables as the original
                              * (nothing takes them: interrupt 19 is never requested) */
}

/* The original's two-pin mode does nothing here but reset a counter. */
void uart_set_dir(u8 mode) { (void)mode; }

/* The work of the original's uart_isr, in its order. */
void uart_poll(void)
{
    int event = 0;

    if ((UT_CON0 & CON_TXIE) && (UT_CON0 & CON_TXPND)) {
        UT_CON0 |= CON_CLRTX;
        tx_done = 1;
        event = 1;
    }
    if ((UT_CON0 & CON_RXIE) && (UT_CON0 & CON_RXPND)) {      /* buffer full */
        UT_CON0 |= CON_CLRRX;
        rx_arm();
        if (rx_cb)
            rx_cb(dma_buf, DMA_SIZE);
        event = 1;
    }
    if ((UT_CON0 & CON_OTIE) && (UT_CON0 & CON_OTPND)) {      /* the line went quiet */
        u32 n;
        UT_CON0 |= CON_RDC;
        UT_CON0 |= CON_CLROT;
        __asm__ volatile("nop");
        n = UT_HRXCNT;
        UT_CON0 |= CON_CLRRX;
        rx_arm();
        if (rx_cb)
            rx_cb(dma_buf, n);
        event = 1;
    }
    if (event)
        UT_OTCNT = ot_cnt;
}

/* Send `len` bytes by DMA and wait until they are out. `data` must be 4-aligned (the original
 * resets the chip otherwise; here the frame is simply not sent). The wait is bounded by a poll
 * count far longer than any frame takes at 9600 baud, so a transmitter that never finishes
 * cannot hang the core with the watchdog fed. */
#ifdef UART_TX_START
uint32_t tick_count(void);         /* system/tick.c */
#endif
void uart_update_write(const u8 *data, u32 len)
{
    if ((u32)data & 3u)
        return;
    tx_done = 0;
    UT_TXADR = (u32)data;
    UT_TXCNT = len;
    for (u32 i = 0; i < 4000000u && !tx_done; i++) {
        uart_poll();
        if ((i & 0x3FFu) == 0)
#ifdef UART_TX_START
            tick_count();                 /* the system image: its watchdog supervisor looks */
#else
            wdt_clear();
#endif
    }
    tx_done = 0;
}

#ifdef UART_TX_START
/* The system image's queued lines (image 9 on; the core is built without this, so core.bin is
 * the same bytes): uart_tx_start begins a DMA send and returns at once, uart_tx_idle says when
 * it is out. uart_update_write must not start while one is in flight (its caller drains first). */
static u8 tx_busy;

int uart_tx_start(const u8 *data, u32 len)
{
    if (((u32)data & 3u) || tx_busy)
        return -1;
    tx_done = 0;
    tx_busy = 1;
    UT_TXADR = (u32)data;
    UT_TXCNT = len;
    return 0;
}

int uart_tx_idle(void)
{
    if (tx_busy) {
        uart_poll();
        if (tx_done) {
            tx_done = 0;
            tx_busy = 0;
        }
    }
    return !tx_busy;
}
#endif
