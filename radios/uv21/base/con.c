/* The UV-21 Pro base in C: the serial console on the K-plug cable (USART1, 115200 8N1), and the
 * bootloader's command 42 frame, which resets the radio so the next image goes on with no hands.
 *
 * Lines out are plain bytes and hex (no printf). Bytes in arrive through the USART1 interrupt
 * into a small ring; the interrupt also watches for the command 42 frame
 * (tools/uv21_kdh.py kdh_frame(0x42, 0): AA 42 00 00 00 83 F4 EF) and resets the MCU the moment
 * its last byte arrives, whatever the main loop is doing. Half a frame or a broken one does
 * nothing.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

#define BAUD 115200u

static const uint8_t KDH_42[8] = {0xAA, 0x42, 0x00, 0x00, 0x00, 0x83, 0xF4, 0xEF};
static uint8_t kdh_at;

#define RX_N 256u                           /* a power of two */
static volatile uint8_t rx_buf[RX_N];
static volatile uint32_t rx_head, rx_tail;

int con_ready_at_entry(void) {
  return (CRM_APB2EN & APB2_USART1) && (U_CTRL1 & CTRL1_UEN) && (U_CTRL1 & CTRL1_TEN);
}

void con_init(void) {
  gpio_af(UART_TX, UART_AF);
  gpio_mode(UART_TX, MODE_AF);
  gpio_af(UART_RX, UART_AF);
  gpio_mode(UART_RX, MODE_AF);
  gpio_pull(UART_RX, PULL_UP);              /* PTT pulls it low */
  U_BAUDR = (SCLK_HZ + BAUD / 2) / BAUD;    /* 1042: 115,163 baud */
  U_CTRL1 = CTRL1_UEN | CTRL1_RDBFIEN | CTRL1_TEN | CTRL1_REN;
  NVIC_ISER0 = 1u << IRQ_USART1;
  __asm volatile("cpsie i");
}

static void kdh_feed(uint8_t b) {
  if (b == KDH_42[kdh_at]) {
    if (++kdh_at == sizeof KDH_42) base_reset_mcu();
  } else {
    kdh_at = b == KDH_42[0];
  }
}

void USART1(void) {
  while (U_STS & (STS_RDBF | STS_ROERR)) {  /* reading DT after STS clears both */
    uint8_t b = (uint8_t)U_DT;
    kdh_feed(b);
    uint32_t h = rx_head;
    if (h - rx_tail < RX_N) {
      rx_buf[h & (RX_N - 1)] = b;
      rx_head = h + 1;
    }
  }
}

int con_getc(void) {
  uint32_t t = rx_tail;
  if (t == rx_head) return -1;
  int b = rx_buf[t & (RX_N - 1)];
  rx_tail = t + 1;
  return b;
}

void con_putc(char c) {
  while (!(U_STS & STS_TDBE)) {
  }
  U_DT = (uint8_t)c;
}

void con_puts(const char *s) {
  while (*s) con_putc(*s++);
}

void con_hex(uint32_t v, int digits) {
  while (digits--) con_putc("0123456789abcdef"[(v >> (4 * digits)) & 15u]);
}

void con_kv_hex(const char *k, uint32_t v, int digits) {
  con_putc(' ');
  con_puts(k);
  con_putc('=');
  con_hex(v, digits);
}

void con_kv_dec(const char *k, uint32_t v) {
  char b[10];
  int i = 10;
  do {
    b[--i] = (char)('0' + v % 10u);
    v /= 10u;
  } while (v);
  con_putc(' ');
  con_puts(k);
  con_putc('=');
  while (i < 10) con_putc(b[i++]);
}

void con_nl(void) { con_puts("\r\n"); }

void con_flush(void) {
  while (!(U_STS & STS_TDC)) {
  }
}
