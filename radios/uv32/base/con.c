/* The UV-32 base in C: the serial console on the K-plug cable (USART1, 115200 8N1), as the
 * bootloader leaves it, and the two things the cable asks of any image of ours:
 *
 *   '?'      who are you: the banner, "blowfang uv32 base N build=...". tools/uv21_kdh.py identify
 *            asks this before any flash and takes nothing else for a UV-32 (Jeff, 2026-12-07).
 *   AA 42    the bootloader's flash-mode frame, which a waiting kdh.probe sends every 50 ms: the
 *            base resets, the bootloader hears the next one, and the next image goes on with no
 *            hands.
 *
 * Nothing here is an interrupt (the vectors are the bootloader's), so receiving is a poll, and a
 * poll that comes late finds only the first byte that came in: the receiver holds one and drops
 * the rest. A late poll therefore sees a frame's AA and never its 42. So an AA starts a watch: the
 * line is polled without a pause for WATCH_MS, long enough for the whole of the next frame.
 * The receive line is also PTT (a press holds it low: a break), which the base ignores.
 *
 * SPDX-License-Identifier: MIT */
#include "base.h"
#include "hw.h"

#ifndef BUILD_ID
#define BUILD_ID "local"
#endif
#define BANNER "blowfang uv32 base 1 build=" BUILD_ID
#define WATCH_MS 120u

static uint32_t tx_dead;

static uint32_t clock_from_rcc(void) {      /* the system clock by the STM32F07x reading of RCC */
  uint32_t cfgr = RCC_CFGR;
  if (((cfgr >> 2) & 3u) != 2u) return 8000000u;
  uint32_t mul = ((cfgr >> 18) & 15u) + 2u, src = (cfgr >> 15) & 3u;
  if (mul > 16u) mul = 16u;
  return (src == 0 ? 4000000u : 8000000u) * mul;
}

/* The serial port's own divider tells the clock when the bootloader left the port running; else
   the clock is read from RCC and the port is set up here. */
uint32_t con_init(void) {
  uint32_t on = RCC_APB2ENR & APB2_USART1, hz = on && (U_CR1 & 1u) ? U_BRR * 115200u : 0;
  if (hz < 1000000u || hz > 200000000u) {
    hz = clock_from_rcc();
    RCC_APB2ENR |= APB2_USART1;
    gpio_af(UART_TX, UART_AF);
    gpio_mode(UART_TX, MODE_AF);
    gpio_pull(UART_RX, PULL_UP);
    gpio_af(UART_RX, UART_AF);
    gpio_mode(UART_RX, MODE_AF);
    U_CR1 = 0;
    U_BRR = hz / 115200u;
    U_CR1 = (1u << 3) | (1u << 2) | 1u;
  }
  return hz;
}

void con_putc(char c) {
  if (tx_dead) return;
  for (uint32_t n = 0; !(U_ISR & (1u << 7)); n++) {   /* TXE */
    wdt_kick();
    if (n > 2000000u) {                     /* no serial port after all: the radio still has to run */
      tx_dead = 1;
      return;
    }
  }
  U_TDR = (uint8_t)c;
}

void con_puts(const char *s) {
  while (*s) con_putc(*s++);
}

void con_nl(void) { con_puts("\r\n"); }

void con_hex(uint32_t v, int digits) {
  for (int i = digits - 1; i >= 0; i--) con_putc("0123456789abcdef"[(v >> (4 * i)) & 15u]);
}

void con_kv_hex(const char *k, uint32_t v, int digits) {
  con_putc(' ');
  con_puts(k);
  con_putc('=');
  con_hex(v, digits);
}

void con_kv_dec(const char *k, uint32_t v) {
  char b[10];
  int n = 0;
  con_putc(' ');
  con_puts(k);
  con_putc('=');
  do {
    b[n++] = (char)('0' + v % 10u);
    v /= 10u;
  } while (v);
  while (n) con_putc(b[--n]);
}

void con_flush(void) {
  for (uint32_t n = 0; !tx_dead && !(U_ISR & (1u << 6)) && n < 2000000u; n++) wdt_kick();   /* TC */
}

void con_banner(void) {
  con_puts(BANNER);
  con_nl();
}

static int getch(void) {                    /* a byte, -1 for none */
  uint32_t s = U_ISR;
  int c = -1;
  if (s & (1u << 5)) {                      /* a byte is held: only then is the data register read */
    uint32_t d = U_RDR & 0xFFu;
    if (!(s & 7u)) c = (int)d;              /* (an overrun alone: the byte held is still good) */
  }
  if (s & 0xFu) U_ICR = s & 0xFu;           /* parity, framing (a break is PTT), noise, overrun:
                                               the ones seen, not one that came since */
  return c;
}

void con_service(void) {
  static uint32_t prev;
  uint32_t until = 0;
  int watching = 0;
  for (;;) {
    int c = getch();
    if (c < 0) {
      if (!watching) return;
      if ((int32_t)(uptime_ticks() - until) >= 0) {
        prev = 0;                           /* the frame is over: a 42 much later is not its command */
        return;
      }
      wdt_kick();
      continue;
    }
    if (prev == 0xAA && c == 0x42) {
      con_puts("bootloader: command 42 seen, resetting");
      con_nl();
      con_flush();
      base_reset_mcu();
    }
    prev = (uint32_t)c;
    if (c == 0xAA && !watching) {           /* (a watch is not started again from inside one) */
      watching = 1;
      until = uptime_ticks() + WATCH_MS * 10u;
    }
    if (c == '?') con_banner();
  }
}
