/* The UV-21 Pro base in C: the transmitter, for RAM modules only (um_api_t level 2), and the gate
 * every RF register write passes (bk_tx_gate, c/common/bk4829.c built with BK_TX).
 * SPDX-License-Identifier: MIT
 *
 * Jeff 2026-12-25, on the mic input: "Also let it transmit" (keying on 70 cm at the radio's lowest
 * power with an AG7EW CW ID, the mic while keyed). The base itself never keys; a module asks.
 *
 * Not keyed, every write is bk_rx_only's, as before: REG_30 loses its transmit bits with the
 * VCO/PLL on, REG_36 (the PA) is always 0x0022, REG_33 never drives GPIO2-4.
 *
 * tx_on(max_ms) keys up:
 *   only on the frequency the module tuned last (bk_tuned_hz), and only from 430.010 to 449.990
 *     MHz (mic_air_ok's 70 cm, c/common/mic.c: 10 kHz in from each edge); the UHF transmit switch
 *     (the chip's GPIO2) is the only one this ever drives;
 *   at the radio's own low power: the PA bias is the factory's low-power byte for that frequency
 *     (the settings flash's table at 0xF080, c/common/bk_power.c; the UV-21's reads 146 from 400
 *     to 450 MHz), held to TX_PA_CAP, with the low-power gain byte. A radio with no factory
 *     calibration, or one whose low byte isn't believable, keys with the PA off: only the chip's
 *     own leak goes out;
 *   never with the battery at or under the radio's own second threshold (0xF200);
 *   with the mic converter off (REG_30 0xC3FA, the stock firmwares' state for tones). The mic
 *     comes on only through mic(MIC_OPEN), inside the same 70 cm rule (mic_air_ok);
 *   for at most max_ms, itself at most TX_MAX_MS: tx_poll keys down when it is up, and every
 *     module API call calls tx_poll (surf.c). A module that hangs keyed is ended by the deadman:
 *     the first key-up starts the independent watchdog (WDT), about 26 s at its nominal 40 kHz
 *     (17 s at the 60 kHz the part allows), and only a clock read with the radio not keyed reloads
 *     it (uptime.c). So a hang while keyed resets the MCU, and the base's first RF writes at boot
 *     (bk_init: the chip's soft reset, then REG_36 0x0022) put the chip back in receive. Once
 *     started the WDT runs until the next reset, reloaded by the clock reads: an image that stops
 *     reading the clock for 17 s after a key-up resets too.
 *
 * While keyed a module's writes to REG_00 (the chip's reset), REG_30 (the state), REG_33 (the GPIO
 * pins), REG_36 (the PA), REG_37, REG_38 / REG_39 (the frequency) and REG_40 (the deviation) are
 * refused: nothing goes on the bus. The tone generator (REG_70 / 71), the sub-audio and the mic
 * gains are the module's: it makes its own CW ID with them.
 *
 * The keying sequence is the BK4829's in the stock firmwares (facts, no code: the UV-5R Mini's
 * public GPL firmware, as radios/uv5rmini/system/rf.c records them; the UV-21's RF switching from
 * its own stock image, docs/uv21-characteristics.md): the audio off; the PA idle and REG_30 0; the
 * receive switches (PA13 / PA14) low; the tone generator off; REG_37 0x9D1F; the frequency word;
 * no sub-audio (REG_52 low 13 bits, REG_51 0); the deviation; REG_30 0x0200 then the transmit
 * state, 10 ms; then the PA word and the band's transmit switch. The release: the PA idle, REG_30
 * 0, the switch off, REG_70 0, the deviation and sub-audio back, then the receiver again where it
 * was (bk_tune). */
#include "../../../c/common/bk4829.h"
#include "../../../c/common/bk_power.h"
#include "../../../c/common/mic.h"
#include "base.h"
#include "hw.h"

#define REG_30 0x30u
#define REG_GPIO 0x33u
#define REG_PA 0x36u
#define PA_OFF 0x0022u
#define STATE_TX 0xC3FAu                  /* the transmit side, the mic converter (bit 2) off */
#define STATE_MIC 0x0004u
#define GPIO2 0x0004u                     /* the UHF transmit switch: level bit 2, output enable bit 10 */
#define GPIO2_OE 0x0400u
#define GAIN_LOW 0xD7u                    /* REG_36's low byte at low power (the Mini's stock; the
                                             UV-21's own is unmeasured) */
#define DEV_TX 1290u                      /* REG_40's low 12 bits while keyed */

#define WDT 0x40003000u                   /* the independent watchdog: CMD, DIV, RLD, STS */
#define WDT_REG(o) (*(volatile uint32_t *)(WDT + (o)))

static uint32_t keyed, pa_on, mic_on, own, deadman;
static uint32_t t0, limit_ticks, hz_keyed, pa_word;
static uint32_t r40, r52;

uint32_t tx_keyed(void) { return keyed; }
uint32_t tx_pa_word(void) { return pa_word; }

/* the PA word tx_on would key with on hz: 0 for the PA off. The tables are read here, at the
   key-up, not at boot (the boot's SPI flash reads stay the Rust port's) */
uint32_t tx_pa_for(uint32_t hz) {
  uint8_t low[BK_PA_ROWS], high[BK_PA_ROWS];
  if (!cal.factory) return 0;
  nor_read(BK_PA_TABLE_LOW, low, sizeof low);
  nor_read(BK_PA_TABLE_HIGH, high, sizeof high);
  uint32_t bias = bk_pa_bias_under(low, high, hz);
  if (bias > TX_PA_CAP) bias = TX_PA_CAP;
  return bias ? bk_pa_word(bias, GAIN_LOW) : 0;
}

int32_t bk_tx_gate(uint32_t reg, uint32_t v) {
  reg &= 0x7Fu;
  v &= 0xFFFFu;
  if (own) return (int32_t)v;             /* this file's own sequence */
  if (!keyed) return bk_rx_only(reg, v);
  switch (reg) {
    case 0x00:
    case REG_30:
    case REG_GPIO:
    case REG_PA:
    case 0x37:
    case 0x38:
    case 0x39:
    case 0x40:
      return -1;
    default:
      return (int32_t)v;
  }
}

static void wr(uint32_t reg, uint32_t v) { bk_write_reg(reg, v); }

static void deadman_reload(void) {
  if (deadman) WDT_REG(0x00) = 0xAAAAu;
}

/* the clock reads (uptime.c): the deadman reloaded while not keyed */
void tx_clock_seen(void) {
  if (!keyed) deadman_reload();
}

static void deadman_start(void) {
  if (deadman) {
    deadman_reload();
    return;
  }
  WDT_REG(0x00) = 0x5555u;                /* unlock DIV and RLD */
  WDT_REG(0x04) = 6u;                     /* LICK / 256 */
  WDT_REG(0x08) = 0xFFFu;                 /* 4096 counts */
  for (uint32_t i = 0; i < 1000000u && (WDT_REG(0x0C) & 3u); i++) {
  }
  WDT_REG(0x00) = 0xAAAAu;
  WDT_REG(0x00) = 0xCCCCu;                /* on until the next reset */
  deadman = 1;
}

static uint32_t battery_low(void) {
  return ((adc_read(BATT_ADC_CH) >> 4) & 0xFFu) <= surf_batt_t[1];
}

static void gpio2(uint32_t on) {
  uint32_t v = bk_read_reg(REG_GPIO) & ~(GPIO2 | GPIO2_OE | 0x0018u);
  wr(REG_GPIO, on ? v | GPIO2 : v | GPIO2_OE);
}

int tx_on(uint32_t max_ms) {
  uint32_t hz = bk_tuned_hz();
  if (keyed) return -2;
  if (!max_ms || hz < MIC_AIR_70CM_LO + MIC_AIR_EDGE || hz > MIC_AIR_70CM_HI - MIC_AIR_EDGE)
    return -1;
  uint32_t word = tx_pa_for(hz);
  if (word && battery_low()) return -3;
  if (max_ms > TX_MAX_MS) max_ms = TX_MAX_MS;
  deadman_start();
  own = 1;
  gpio_set(SPEAKER_AMP, 0);
  wr(REG_PA, PA_OFF);
  wr(REG_30, 0);
  bk_rx_pins_off();
  wr(0x70, 0);
  wr(0x37, 0x9D1F);
  bk_freq(hz);
  r52 = bk_read_reg(0x52);
  r40 = bk_read_reg(0x40);
  wr(0x52, r52 & 0x1FFFu);
  wr(0x51, 0);
  wr(0x40, (r40 & 0xF000u) | DEV_TX);
  keyed = 1;
  hz_keyed = hz;
  pa_word = word;
  mic_on = 0;
  limit_ticks = max_ms * 10u;
  t0 = uptime_ticks();
  wr(REG_30, 0x0200);
  wr(REG_30, STATE_TX);
  delay_ms(10);
  if (word) {
    wr(REG_PA, word);
    gpio2(1);
    pa_on = 1;
  }
  own = 0;
  if (bk_read_reg(REG_30) != STATE_TX) {
    tx_off();
    return -1;
  }
  return 0;
}

/* the PA on or off while keyed (CW keying with the PLL locked): 0, or -1 if not keyed. On is the
   word tx_on found; a radio that keyed with the PA off stays off */
int tx_pa(int on) {
  if (!keyed) return -1;
  own = 1;
  if (on && pa_word && !pa_on) {
    wr(REG_PA, pa_word);
    gpio2(1);
    pa_on = 1;
  } else if (!on && pa_on) {
    wr(REG_PA, PA_OFF);
    gpio2(0);
    pa_on = 0;
  }
  own = 0;
  return 0;
}

/* ---- the mic input while keyed (um_api_t level 2's mic, c/common/mic.h's samples) ----
 *
 * The RF chip's mic converter puts its 1-bit stream on GP0 with REG_34's select 12, and GP0
 * reaches PB1 (gp0find and micpb1 on the radio, 2026-12-25, docs/mic.md). The AT32F421's only
 * comparator can't take PB1, so the CPU reads it: mic_read reads PB1 `per` times a sample and
 * gives (2 x ones - per) scaled to MIC_FS. per comes from the reads 10 ms take at the open (the
 * radio read about 7.5 M a second, so about 940 a sample at MIC_HZ). It waits: n samples take
 * n / 8000 s, the transmitter's time limit checked every 64. */
#define MIC_PIN PIN(PORT_B, 1)
#define PB_IDT (*(volatile uint32_t *)(GPIO(PORT_B) + G_IDT))
static uint32_t mic_r34, mic_r33, mic_per;

static uint32_t reads_in(uint32_t ticks) {
  uint32_t t = uptime_ticks(), n = 0;
  while (uptime_ticks() == t) {
  }
  t = uptime_ticks();
  while (uptime_ticks() - t < ticks) {
    uint32_t ones = 0;
    for (uint32_t i = 0; i < 64u; i++) ones += (PB_IDT >> 1) & 1u;   /* as mic_read's loop */
    n += 64u + (ones & 0u);
  }
  return n;
}

/* MIC_GP0, or -1 (not keyed, open already, outside mic_air_ok) */
int tx_mic_open(void) {
  if (!keyed || mic_on || !mic_air_ok(hz_keyed)) return -1;
  gpio_pull(MIC_PIN, PULL_NONE);
  gpio_mode(MIC_PIN, MODE_IN);
  own = 1;
  mic_r34 = bk_read_reg(0x34);
  mic_r33 = bk_read_reg(REG_GPIO);
  wr(0x34, (mic_r34 & ~0x000Fu) | 12u);
  wr(REG_GPIO, mic_r33 & ~0x0100u);         /* GP0 an output */
  wr(REG_30, STATE_TX | STATE_MIC);
  own = 0;
  mic_on = 1;
  mic_per = reads_in(100) / 80u;           /* 10 ms of reads, per 125 us */
  if (mic_per < 16u) mic_per = 16u;
  return MIC_GP0;
}

int tx_mic_read(int16_t *buf, int n) {
  int k = 0;
  if (!mic_on || !buf) return 0;
  for (; k < n; k++) {
    if (!(k & 63) && !tx_poll()) break;
    uint32_t ones = 0, per = mic_per;
    for (uint32_t i = 0; i < per; i++) ones += (PB_IDT >> 1) & 1u;
    buf[k] = (int16_t)(((int32_t)(2u * ones) - (int32_t)per) * MIC_FS / (int32_t)per);
  }
  return k;
}

/* the converter off and REG_34 / REG_33 as they were; 0 */
int tx_mic_close(void) {
  if (!mic_on) return 0;
  own = 1;
  wr(0x34, mic_r34);
  wr(REG_GPIO, (bk_read_reg(REG_GPIO) & ~0x0100u) | (mic_r33 & 0x0100u));
  if (keyed) wr(REG_30, STATE_TX);
  own = 0;
  mic_on = 0;
  return 0;
}

void tx_off(void) {
  if (!keyed) return;
  tx_mic_close();
  own = 1;
  wr(REG_PA, PA_OFF);
  wr(REG_30, 0);
  keyed = 0;
  pa_on = 0;
  gpio2(0);
  wr(0x70, 0);
  wr(0x40, r40);
  wr(0x52, r52);
  wr(0x37, 0x9F1F);
  own = 0;
  deadman_reload();
  bk_tune(bk_tuned_hz(), bk_tuned_wide());
}

/* keys down when the time is up; 1 while keyed */
int tx_poll(void) {
  if (keyed && uptime_ticks() - t0 >= limit_ticks) tx_off();
  return (int)keyed;
}
