/* The UV-21 Pro base in C, stage D: the sotto 1200 receiver ([S12], docs/uv21-sotto1200.md), the
 * K6 voice pager's packets on the BK4829's FSK modem, decoded and played through TMR1 CH4 PWM. All
 * of that is ../sotto (MIT C, libsotto_uv21.a); this is what the Rust port's sotto.rs (ours) adds
 * around it: the console lines, the codebook's place in the SPI flash, the receiver's screen and
 * housekeeping, and a signed module that came over the air instead, which then runs as one from
 * the cable; and Sotto-Micro, the 8 KB neural voice, saying a frequency (tts_run).
 * SPDX-License-Identifier: MIT
 *
 * The decoder's codebook is in the SPI flash at CB_SPI (written once by ../mod/cbspi.c). The
 * library asks for it at the K6's address (c/common/sp_cb.h SP_CB_ADDR); sp_flash_read moves the
 * read there and reads anything else as erased flash. Sotto-Micro's token half is at TT_SPI (written
 * once by ../mod/ttsspi.c). Nothing here erases or programs. */
#include "base.h"
#include "hw.h"

#define CB_SPI 0x1F0000u          /* the codebook in this radio's SPI flash */
#define SP_CB_ADDR 0x100000u      /* where the library reads it from */
#define CB_WINDOW 0x8000u

typedef int (*sotto_hook_t)(int state, uint32_t good, uint32_t pk, uint32_t pcm, uint32_t late);
int uv21_sotto(const um_api_t *api, uint8_t *ram, uint32_t ram_len, uint32_t hz, uint32_t listen_s,
               sotto_hook_t hook);
int uv21_sotto_last(char *out);
int uv21_sotto_module(uint32_t *off, uint32_t *len);
int uv21_say(const um_api_t *api, uint8_t *ram, uint32_t ram_len, const uint8_t *ids, int n,
             sotto_hook_t hook);
int uv21_tts_freq_ids(uint32_t hz, uint8_t *ids, int max);

void sp_flash_read(uint32_t addr, void *buf, unsigned n) {
  uint32_t off = addr - SP_CB_ADDR;
  if (addr < SP_CB_ADDR || off >= CB_WINDOW || n > CB_WINDOW - off) {
    uint8_t *p = buf;
    while (n--) *p++ = 0xFF;
    return;
  }
  nor_read(CB_SPI + off, buf, n);
}

/* Sotto-Micro's part A (the voice's token side, written once by ../mod/ttsspi.c), read only */
#define TT_SPI 0x1F8000u
#define TT_WINDOW 0x1000u
void uv21_tts_spi_read(uint32_t off, uint8_t *buf, uint32_t n) {
  if (off >= TT_WINDOW || n > TT_WINDOW - off) return;
  nor_read(TT_SPI + off, buf, n);
}

/* the last receive's line ("so last pk= g= f=/ late= pcm="), after SURF's alive line */
void sotto_say_last(void) {
  char buf[72];
  if (!uv21_sotto_last(buf)) return;
  buf[71] = 0;
  con_puts(buf);
  con_nl();
}

/* ---- the receiver's screen and housekeeping ---- */

static int shown = -1, armed;

static void hex8(uint32_t v, char out[9]) {
  for (int i = 0; i < 8; i++) out[i] = "0123456789ABCDEF"[v >> (28 - 4 * i) & 15u];
  out[8] = 0;
}

static void dec3(uint32_t v, char out[4]) {
  if (v > 999) v = 999;
  out[0] = (char)('0' + v / 100), out[1] = (char)('0' + v / 10 % 10), out[2] = (char)('0' + v % 10);
  out[3] = 0;
}

static void say5(int x, int y, const char *s, uint16_t fg) { text_draw(x, y, s, fg, 0x0000, 0); }

/* the power switch, EXIT to leave, the backlight on, the alive line while it waits (not during a
   message: the write would hold the receiver up), and the screen when the state changes */
static int hook(int state, uint32_t good, uint32_t pk, uint32_t pcm, uint32_t late) {
  surf_check_power_off();
  gpio_set(LCD_BL, 1);
  key_event_t e;
  for (;;) {
    keys_poll();
    if (!keys_pop(&e)) break;
    surf_note_activity();
    if (e.key == K_EXIT && (e.kind == KEV_SINGLE || e.kind == KEV_LONG)) return 1;
  }
  surf_alive_while_waiting(state);
  if (state == shown) return 0;
  shown = state;
  panel_fill(0, 0, LCD_W, LCD_H, 0x0000);
  say5(2, 3, "SOTTO RX", 0xFFE0);
  say5(2, 20, state == 0 ? "READY" : state == 1 ? "RECEIVING" : state == 2 ? "PLAYING" : "PLAYED",
       0x07E0);
  if (state == 0 && armed) {
    say5(2, 40, "UNPLUG THE CABLE", 0xFFFF);
    say5(2, 52, "GO: KEY AN HT 2-5 S", 0xFFFF);
    say5(2, 64, "ON 440.850 (DTMF 1)", 0xFFFF);
  }
  if (state == 3) {
    char a[4], b[4], c[4], h[9];
    dec3(good, a), dec3(pk, b), dec3(late, c), hex8(pcm, h);
    say5(2, 40, "GOOD", 0xFFFF);
    say5(40, 40, a, 0xFFFF);
    say5(64, 40, "OF", 0xFFFF);
    say5(84, 40, b, 0xFFFF);
    say5(2, 52, "LATE", 0xFFFF);
    say5(40, 52, c, 0xFFFF);
    say5(2, 64, "PCM", 0xFFFF);
    say5(40, 64, h, 0xFFFF);
  }
  say5(2, 150, "EXIT LEAVES", 0xFFFF);
  return 0;
}

/* listens on hz for up to listen_s seconds (0: no timeout, armed for a bench check), plays what
   comes, and runs a signed module that came over the air instead */
void sotto_run(const um_api_t *api, uint32_t hz, uint32_t listen_s) {
  shown = -1;
  armed = listen_s == 0;
  con_puts("so begin");
  con_kv_hex("hz", hz, 8);
  con_kv_hex("s", listen_s, 4);
  con_nl();
  int r = uv21_sotto(api, arena, ARENA_BYTES, hz, listen_s, hook);
  con_puts("so ret");
  con_kv_hex("r", (uint32_t)r, 8);
  con_kv_hex("stk", stack_spare(), 4);
  con_nl();
  uint32_t off, len;
  if (uv21_sotto_module(&off, &len)) umod_run_air(api, off, len);
}

/* ---- Sotto-Micro says a frequency (../sotto/uv21_tts.c) ---- */

/* while it speaks: EXIT stops it (the screen is drawn once, before) */
static int tts_hook(int state, uint32_t played, uint32_t frames, uint32_t pcm, uint32_t late) {
  (void)state, (void)pcm, (void)late, (void)frames, (void)played;
  surf_check_power_off();
  gpio_set(LCD_BL, 1);
  key_event_t e;
  for (;;) {
    keys_poll();
    if (!keys_pop(&e)) return 0;
    surf_note_activity();
    if (e.key == K_EXIT && (e.kind == KEV_SINGLE || e.kind == KEV_LONG)) return 1;
  }
}

void tts_run(const um_api_t *api, uint32_t hz) {
  uint8_t ids[112];
  char f[12], d[4];
  uint32_t mhz = hz / 1000000u, khz = hz % 1000000u / 1000u;
  int k = 0;
  dec3(mhz, d);
  for (int i = 0; i < 3; i++)
    if (k || d[i] != '0' || i == 2) f[k++] = d[i];
  f[k++] = '.';
  dec3(khz, d);
  f[k++] = d[0], f[k++] = d[1], f[k++] = d[2], f[k] = 0;
  panel_fill(0, 0, LCD_W, LCD_H, 0x0000);              /* the frequency big, EXIT stops it */
  say5(2, 3, "SOTTO-MICRO SAYS", 0xFFE0);
  text_draw(2, 30, f, 0xFFFF, 0x0000, 2);
  say5(2, 60, "8 KB NEURAL VOICE", 0x07E0);
  say5(2, 150, "EXIT STOPS", 0xFFFF);
  int n = uv21_tts_freq_ids(hz, ids, sizeof ids);
  con_puts("tt begin");
  con_kv_hex("hz", hz, 8);
  con_kv_hex("n", (uint32_t)n, 4);
  con_nl();
  int r = n > 0 ? uv21_say(api, arena, ARENA_BYTES, ids, n, tts_hook) : -4;
  if (r == -5) {                                       /* part A missing: run mod/ttsspi.c */
    say5(2, 90, "NO VOICE IN SPI FLASH", 0xF800);
    delay_ms(2000);
  }
  con_puts("tt ret");
  con_kv_hex("r", (uint32_t)r, 8);
  con_kv_hex("stk", stack_spare(), 4);
  con_nl();
}

