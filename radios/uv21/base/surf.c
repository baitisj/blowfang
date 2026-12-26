/* The UV-21 Pro base in C, stage C: SURF (../surf/uv21_surf.c, the radio's only screen) on the C
 * drivers. This fills SURF's uv_api_t (../surf/uv21_surf.h) and does the housekeeping its poll
 * asks for. SPDX-License-Identifier: MIT
 *
 * What each callback does is what the Rust port's glue (fw/src/surf.rs, this project's own code)
 * does, on the facts in FACTS.md "SURF (stage C)":
 *   key        polls the keypad and takes events until one is SURF's (each look polls again), and
 *              any event keeps the backlight on;
 *   poll       the power switch (high for 10 looks 20 ms apart: the RF chip off, the latch
 *              dropped), then every 50 ms the battery and the backlight timer, every 10 s the
 *              alive line;
 *   fill, text and the pixel window are clipped to the screen.
 * Stage D: SURF's state is the bottom of the 12 KB arena that RAM modules and the sotto receiver
 * get whole once SURF has left (umod.c, sotto.c); poll leaves when the cable asks for it (`um b`,
 * `um s`) or a long 0 asks for the receiver, and surf_run hands the arena on. A long VFO/MR (or
 * `um t`) asks Sotto-Micro to say SURF's frequency (sotto.c tts_run), in the same arena. */
#include "../surf/uv21_surf.h"
#include "base.h"
#include "hw.h"

#define STATE_WORDS 518u                  /* SURF's state and its 128 remembered peaks */
#define NPM 128u
#define SOTTO_LISTEN_S 60u                /* a long 0 listens this long on the wake frequency */
_Static_assert(STATE_WORDS * 8u + UM_LINE_MAX <= ARENA_BYTES, "umod's line sits above SURF");

/* the 12 KB arena: SURF's state while it runs, a module's or the receiver's whole once it left */
static uint64_t arena64[ARENA_BYTES / 8u];
uint8_t *const arena = (uint8_t *)arena64;

extern int surf_sense_ok;
extern uint32_t surf_backlight_time;
extern uint8_t surf_batt_t[6];

static uint32_t t_house, t_alive, bl_idle, bars = 4, wake_hz = 440850000u, home_hz;
static uv_api_t *volatile api_p;          /* SURF's api while it runs (its wake_hz moves) */

static uint32_t wake_now(void) { return api_p ? api_p->wake_hz : wake_hz; }

/* milliseconds that wrap at 2^32 (uptime / 10 would jump back to 0 after 4.97 days, as the Rust
   port's does): the same values until then */
static uint32_t ms_last, ms_now, ms_rem;
static uint32_t ms(void) {
  uint32_t t = uptime_ticks(), d = t - ms_last + ms_rem;
  ms_last = t;
  ms_now += d / 10u;
  ms_rem = d % 10u;
  return ms_now;
}

static uint32_t bars_of(uint32_t raw) {
  uint32_t v = (raw >> 4) & 0xFFu;
  const uint8_t *t = surf_batt_t;
  return v > t[5] ? 4 : v > t[4] ? 3 : v > t[3] ? 2 : v > t[2] ? 1 : 0;
}

void surf_note_activity(void) { bl_idle = (surf_backlight_time * 100u) & 0xFFFFu; }

static uint16_t fd_read(uint8_t reg) { return bk_read_reg(reg); }
static void fd_write(uint8_t reg, uint16_t v) { bk_write_reg(reg, v); }
static void tune(uint32_t hz, int wide) { bk_tune(hz, wide); }
static void delay(uint32_t us) { delay_us(us); }

static int key(void) {
  for (;;) {
    keys_poll();
    key_event_t e;
    if (!keys_pop(&e)) return 0;
    surf_note_activity();
    if (e.key == K_0 && e.kind == KEV_LONG) {          /* the sotto receiver, where the wake is */
      umod_request_sotto(wake_now(), SOTTO_LISTEN_S);
      continue;
    }
    if (e.key == K_VM && e.kind == KEV_LONG) {         /* Sotto-Micro says where SURF is */
      umod_request_tts(0);
      continue;
    }
    int c = keys_surf_code(e);
    if (c) return c;
  }
}

static void speaker(int on) { gpio_set(SPEAKER_AMP, on != 0); }

static void say(const char *line) {
  int n = 0;
  while (n < 64 && line[n]) con_putc(line[n++]);
  con_nl();
}

static void fill(int x, int y, int w, int h, uint16_t c) {
  if (w <= 0 || h <= 0 || x >= LCD_W || y >= LCD_H) return;   /* (so x + w cannot overflow) */
  int x0 = x > 0 ? x : 0, y0 = y > 0 ? y : 0;
  int x1 = w < LCD_W - x ? x + w : LCD_W, y1 = h < LCD_H - y ? y + h : LCD_H;
  if (x1 <= x0 || y1 <= y0) return;
  panel_fill(x0, y0, x1 - x0, y1 - y0, c);
}

static int text(int x, int y, const char *s, uint16_t fg, uint16_t bg, int font) {
  return text_draw(x, y, s, fg, bg, font);
}

/* a pixel window only if it fits; pixels and the end only into a window that was opened */
static int px_open;

static void px_begin(int x, int y, int w, int h) {
  px_open = !(x < 0 || y < 0 || w <= 0 || h <= 0 || w > LCD_W - x || h > LCD_H - y);
  if (px_open) panel_window(x, y, w, h);
}

static void px_put(const uint16_t *px, int n) {
  if (px_open && px && n > 0) panel_put(px, n);
}

static void px_end(void) {
  if (px_open) panel_end();
  px_open = 0;
}

static int front_end(int step) {
  int m = (int)rx_path_get_mode();
  if (step) {
    int n = (int)(((uint32_t)m + (uint32_t)step) & 3u);   /* (mod 4, negative steps too) */
    rx_path_mode((uint32_t)n);
    bk_rf_gpio56(n == 0 || n == 3);
    return n;
  }
  return m;
}

void surf_check_power_off(void) {
  if (!(surf_sense_ok && gpio_get(POWER_SENSE))) return;
  for (int i = 0; i < 10; i++) {
    delay_ms(20);
    if (!gpio_get(POWER_SENSE)) return;
  }
  bk_rf_off(cal.factory ? cal.audio[3] : 25u);
  gpio_set(POWER_LATCH, 0);
  for (;;) __asm volatile("wfi");
}

static void kv_battery(void) {
  con_kv_dec("bat_adc", adc_read(BATT_ADC_CH));
  bars = bars_of(adc_read(BATT_ADC_CH));
  con_kv_dec("bars", bars);
}

/* the receiver's alive line while it waits (state 0), every 10 s */
void surf_alive_while_waiting(int state) {
  uint32_t now = ms();
  if (state != 0 || now - t_alive < 10000u) return;
  t_alive = now;
  con_puts("alive sotto");
  con_kv_hex("s", now / 1000u, 4);
  kv_battery();
  con_nl();
}

static int poll(void) {
  surf_check_power_off();
  if (umod_service() || umod_sotto_requested() || umod_tts_requested()) return 1;   /* the arena is asked for: leave */
  uint32_t now = ms();
  if (now - t_house >= 50u) {
    t_house = now;
    bars = bars_of(adc_read(BATT_ADC_CH));
    if (bl_idle) bl_idle--;
    gpio_set(LCD_BL, surf_backlight_time == 0 || bl_idle > 0);
  }
  if (now - t_alive >= 10000u) {
    t_alive = now;
    con_puts("alive surf");
    con_kv_hex("s", now / 1000u, 4);
    con_kv_hex("stk", stack_spare(), 4);
    kv_battery();
    con_nl();
    sotto_say_last();
  }
  return 0;
}

static void wake(uint32_t hz, int dbm, int floor) {
  con_puts("uv21 wake");
  con_kv_hex("hz", hz, 8);
  con_kv_hex("dbm", (uint32_t)dbm & 0xFFFFu, 4);
  con_kv_hex("floor", (uint32_t)floor & 0xFFFFu, 4);
  con_nl();
}

/* what a RAM module and the receiver reach (../mod/uv21_mod.h): SURF's own callbacks */
static uint32_t rx_hz(void) { return home_hz; }
/* a module's calls: each one checks the transmitter's time first (tx.c: it keys down when the
   time is up), as on the K6. A write the gate refuses while keyed gives -1 */
static int mod_fd_write(uint8_t reg, uint16_t v) {
  tx_poll();
  if (tx_keyed() && bk_tx_gate(reg & 0x7Fu, v) < 0) return -1;
  bk_write_reg(reg, v);
  return 0;                               /* (not keyed the gate masks; nothing is refused) */
}
static void m_say(const char *line) { tx_poll(); say(line); }
static uint32_t m_ticks(void) { tx_poll(); return uptime_ticks(); }
static uint16_t m_fd_read(uint8_t reg) { tx_poll(); return fd_read(reg); }
static void m_delay(uint32_t us) { tx_poll(); delay(us); }
static void m_tune(uint32_t hz, int wide) { tx_off(); tune(hz, wide); }   /* tuning keys down */
static uint32_t m_ms(void) { tx_poll(); return ms(); }
static int m_front_end(int step) { tx_poll(); return front_end(step); }
static int m_tx_on(uint32_t max_ms) { return tx_on(max_ms); }
static int m_mic(int op, int16_t *buf, int n) {
  tx_poll();
  if (op == UM_MIC_OPEN) return tx_mic_open();
  if (op == UM_MIC_READ) return tx_mic_read(buf, n);
  if (op == UM_MIC_CLOSE) return tx_mic_close();
  return -1;
}
static const um_api_t um_api = {UM_ABI, UM_LEVEL, m_say, m_ticks, m_fd_read, mod_fd_write, m_delay,
                                m_tune, rx_hz, m_ms, m_front_end, m_tx_on, tx_off, tx_pa, m_mic};

/* SURF until its poll asks to leave, then the module or the receiver that asked; SURF's last
   listening frequency (0 if it couldn't run) */
uint32_t surf_run(uint32_t start_hz) {
  t_house = t_alive = ms();
  px_open = 0;
  uv_api_t api = {fd_read, fd_write, tune, delay, ms, key, speaker, say, fill, text, poll, wake,
                  front_end, px_begin, px_put, px_end, wake_hz, start_hz};
  uint32_t room = STATE_WORDS * 8u, need = uv21_surf_state_size(), cen = 0;
  con_puts("surf ram");
  con_kv_hex("need", need + 8u * NPM, 4);
  con_kv_hex("room", room, 4);
  con_nl();
  if (need + 8u * 16u > room) {
    con_puts("surf no room");
    con_kv_hex("need", need, 4);
    con_nl();
  } else {
    api_p = &api;
    cen = uv21_surf(&api, arena, room);
    api_p = 0;
  }
  uint32_t hz, listen_s;
  if (umod_pending()) {
    home_hz = cen ? cen : start_hz;
    umod_run_session(&um_api, surf_check_power_off);
  }
  if (umod_take_sotto(&hz, &listen_s)) {
    home_hz = cen ? cen : start_hz;
    speaker(1);                           /* (SURF switched the amplifier off as it left) */
    sotto_run(&um_api, hz, listen_s);
    speaker(0);
  }
  if (umod_take_tts(&hz)) {
    /* the receiver off while it speaks: the RF chip's AF output, even muted, loads the speaker
       amplifier's input, and the voice came out well below MON's static (Jeff, 2026-12-26). With
       mod/afload.c Jeff heard the AF DAC off (REG_30 bit 9) louder than muted and REG_30 = 0
       louder again ("3=5 < 6=7"). The amplifier stays off across each switch (the DAC pops), and
       SURF tunes again as it comes back. */
    home_hz = cen ? cen : start_hz;
    uint16_t r30 = fd_read(0x30);
    fd_write(0x30, 0);
    delay_ms(20);
    speaker(1);
    tts_run(&um_api, hz ? hz : home_hz);
    speaker(0);
    delay_ms(20);
    fd_write(0x30, r30);
  }
  wake_hz = api.wake_hz;
  return cen;
}
