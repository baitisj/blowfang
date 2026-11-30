/* tonelvl: [S12] how loud the UV-21 Pro's MCU audio path gets (Jeff, 2026-11-30: sotto played well but
   quiet, the volume knob at full). No radio is keyed and no RF register but the AF mute is written.
   Armed ahead: it waits with no timeout (an hour) with the backlight on and the screen saying what to
   press, the cable may be pulled, and the go is the radio's own PTT (PA10, the serial receive pin: with
   the cable out it only reads the button). It plays, each with its number on the screen:
     1-5    1 kHz at -24, -18, -12, -6, -1 dB of full scale       (is full scale loud enough?)
     6-13   300 500 1000 1500 2000 2500 3000 3500 Hz at -6 dB     (what the filter takes away)
     14, 16 sotto speech as the port plays it
     15, 17 the same speech, 12 dB up with its peaks held          (does compression fix it?)
   then PTT plays it again. The power switch works throughout. MIT
   Lines: "tl ready", "tl go", "tl done late=N". TL_EMU=1 (the emulator's test) paces by delay_us. */
#include "uv21_mod.h"
#include "tonelvl_clip.h"

#ifndef TL_EMU
#define TL_EMU 0
#endif
#define REG(a) (*(volatile uint32_t *)(a))
#define GA 0x48000000u
#define GB 0x48000400u
#define GC 0x48000800u
#define GF 0x48001400u
#define HI(g, n) (REG((g) + 0x18) = 1u << (n))
#define LO(g, n) (REG((g) + 0x28) = 1u << (n))
#define TMR1 0x40012C00u
#define CYC REG(0xE0001004u)
#define SCLK 120000000u
#define TOP 2500u

static int ptt(void) { return !(REG(GA + 0x10) & (1u << 10)); }

/* the power switch (PA15 high: off): off for 200 ms straight, the latch (PA8) let go */
static void power(const um_api_t *api) {
  if (!(REG(GA + 0x10) & (1u << 15))) return;
  for (int i = 0; i < 10; i++) {
    api->delay_us(20000);
    if (!(REG(GA + 0x10) & (1u << 15))) return;
  }
  LO(GA, 8);
  for (;;) __asm volatile("wfi");
}

/* ---- the screen: 3 x 5 letters, three times up ---- */
static void lcd(uint32_t b) {
  while (!(REG(0x40003808u) & 2u)) {}
  REG(0x4000380Cu) = b & 0xFF;
}
static void lcd_idle(void) { while (REG(0x40003808u) & 0x80u) {} }
static void lcd_cmd(uint32_t c) { LO(GC, 15); LO(GB, 12); lcd(c); lcd_idle(); HI(GB, 12); }
static void lcd_win(uint32_t c, uint32_t a, uint32_t b) {
  lcd_cmd(c);
  HI(GC, 15), LO(GB, 12);
  lcd(0), lcd(a), lcd(0), lcd(b);
  lcd_idle();
  HI(GB, 12);
}
static void box(int x, int y, int w, int h, uint32_t c) {
  lcd_win(0x2A, (uint32_t)x, (uint32_t)(x + w - 1));
  lcd_win(0x2B, (uint32_t)y, (uint32_t)(y + h - 1));
  lcd_cmd(0x2C);
  HI(GC, 15), LO(GB, 12);
  for (int i = w * h; i > 0; i--) lcd(c >> 8), lcd(c);
  lcd_idle();
  HI(GB, 12);
}
/* 15 bits a glyph, rows top down, left bit high: 0-9, A-Z */
static const uint16_t font[36] = {
  0x7B6F, 0x2C97, 0x73E7, 0x73CF, 0x5BC9, 0x79CF, 0x79EF, 0x7249, 0x7BEF, 0x7BCF,
  0x7BED, 0x6BAE, 0x7927, 0x6B6E, 0x79A7, 0x79A4, 0x796F, 0x5BED, 0x7497, 0x126F, 0x5BAD, 0x4927, 0x5FED,
  0x6B6D, 0x7B6F, 0x7BE4, 0x7B7B, 0x7BAD, 0x79CF, 0x7492, 0x5B6F, 0x5B6A, 0x5BFD, 0x5AAD, 0x5BD2, 0x72A7};
static void text(int x, int y, const char *s, uint32_t c) {
  for (; *s; s++, x += 12) {
    int k = *s >= '0' && *s <= '9' ? *s - '0' : *s >= 'A' && *s <= 'Z' ? *s - 'A' + 10 : -1;
    box(x, y, 12, 15, 0);
    for (int i = 0; k >= 0 && i < 15; i++)
      if (font[k] >> (14 - i) & 1) box(x + 3 * (i % 3), y + 3 * (i / 3), 3, 3, c);
  }
}
static void step_no(int n) {
  char t[8] = {'S', 'T', 'E', 'P', ' ', (char)('0' + n / 10), (char)('0' + n % 10), 0};
  text(4, 40, t, 0xFFFF);
}

/* ---- the sound ---- */
typedef struct { const um_api_t *api; uint32_t due, late; } snd_t;

static void out(snd_t *s, int32_t x) {     /* x: int16 */
  if (TL_EMU) {
    s->api->delay_us(125);
  } else {
    s->due += SCLK / 8000u;
    if ((int32_t)(CYC - s->due) > 0) s->late++;
    while ((int32_t)(CYC - s->due) < 0) {}
  }
  if (x > 32767) x = 32767;
  if (x < -32767) x = -32767;
  REG(TMR1 + 0x40) = (uint32_t)((int32_t)(TOP / 2) + ((x * (int32_t)(TOP / 2)) >> 15));
}
static void quiet(snd_t *s, int ms) {
  for (int i = 0; i < ms * 8; i++) out(s, 0);
  power(s->api);
  s->due = CYC;
}
static const int16_t qsin[17] = {0, 3212, 6393, 9512, 12539, 15446, 18204, 20787, 23170, 25329, 27245, 28898, 30273,
                                 31356, 32137, 32609, 32767};
static int32_t sine(uint32_t ph) {         /* 2^16 a cycle: a 64-step quarter table, interpolated */
  uint32_t q = ph >> 14 & 3, f = ph & 16383;
  if (q & 1) f = 16384 - f;
  uint32_t i = f >> 10, r = f & 1023;
  int32_t v = i >= 16 ? qsin[16] : qsin[i] + ((qsin[i + 1] - qsin[i]) * (int32_t)r >> 10);
  return q & 2 ? -v : v;
}
static void tone(snd_t *s, uint32_t hz, int32_t amp_q15) {
  uint32_t ph = 0, st = hz * 8192u / 1000u;
  for (int i = 0; i < 6400; i++, ph += st) out(s, sine(ph & 0xFFFF) * amp_q15 >> 15);
  quiet(s, 400);
}
static void speech(snd_t *s, int comp) {
  static const int8_t ix[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
  int32_t p = 0, env = 0;
  int i = 0;
  for (int k = 0; k < CLIP_N; k++) {
    uint32_t n = clip[k >> 1] >> (k & 1 ? 4 : 0) & 15;
    int32_t st = ima_step[i], v = st >> 3;
    if (n & 4) v += st;
    if (n & 2) v += st >> 1;
    if (n & 1) v += st >> 2;
    p = n & 8 ? p - v : p + v;
    if (p > 32767) p = 32767;
    if (p < -32768) p = -32768;
    i += ix[n & 7];
    i = i < 0 ? 0 : i > 88 ? 88 : i;
    int32_t y = p, a = p < 0 ? -p : p;
    env = a > env ? a : env - (env >> 9);  /* peaks held, 64 ms to let go */
    if (comp) {
      int32_t g = env > 7250 ? 29000 * 256 / env : 1020;      /* 12 dB up, peaks at -1 dB */
      y = p * g >> 8;
    }
    out(s, y);
  }
  quiet(s, 600);
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const int16_t lev[5] = {2067, 4125, 8231, 16422, 29204};
  static const uint16_t frq[8] = {300, 500, 1000, 1500, 2000, 2500, 3000, 3500};
  (void)ram, (void)ram_len;
  snd_t s = {api, 0, 0};
  uint16_t af0 = api->fd_read(0x47);
  api->fd_write(0x47, 0x6040);             /* the RF chip's audio muted */
  REG(0xE000EDFCu) |= 1u << 24;
  REG(0xE0001000u) |= 1u;
  REG(0x40021018u) |= 1u << 11;            /* TMR1 as pwmtone.c and uv21_sotto.c set it */
  REG(TMR1) = 0;
  REG(TMR1 + 0x28) = 0;
  REG(TMR1 + 0x2C) = TOP - 1;
  REG(TMR1 + 0x40) = TOP / 2;
  REG(TMR1 + 0x1C) = (REG(TMR1 + 0x1C) & ~0xFF00u) | (6u << 12) | (1u << 11);
  REG(TMR1 + 0x20) |= 1u << 12;
  REG(TMR1 + 0x44) |= 1u << 15;
  REG(TMR1 + 0x14) = 1;
  REG(TMR1) = 0x81;
  uint32_t mux0 = REG(GA + 0x24), cfg0 = REG(GA);
  REG(GA + 0x24) = (mux0 & ~(0xFu << 12)) | (2u << 12);
  REG(GA) = (cfg0 & ~(3u << 22)) | (2u << 22);
  HI(GF, 7);                               /* backlight */
  box(0, 0, 128, 160, 0);
  text(4, 4, "TONE TEST", 0xFFE0);
  text(4, 64, "UNPLUG", 0xFFFF);
  text(4, 82, "CABLE", 0xFFFF);
  text(4, 106, "HOLD PTT", 0x07E0);
  text(4, 124, "TO START", 0x07E0);
  api->say("tl ready");

  uint32_t t0 = api->ms();
  int runs = 0;
  while (api->ms() - t0 < 3600000u) {
    /* PTT: high for a second (the cable's unplugging settled), then low for 300 ms */
    uint32_t tu = api->ms(), td = 0;
    int up = 0;
    for (;;) {
      uint32_t now = api->ms();
      power(api);
      if (ptt()) {
        if (!td) td = now;
        if (up && now - td >= 300u) break;
        if (!up) tu = now;
      } else {
        td = 0;
        if (now - tu >= 1000u) up = 1;
      }
      if (now - t0 >= 3600000u) goto end;
      api->delay_us(2000);
    }
    api->say("tl go");
    HI(GB, 2);                             /* the amplifier: SURF switches it off as it leaves */
    box(0, 60, 128, 100, 0);
    text(4, 64, "PLAYING", 0x07E0);
    s.late = 0, s.due = CYC;
    quiet(&s, 1000);
    int n = 1;
    for (int k = 0; k < 5; k++) step_no(n++), s.due = CYC, tone(&s, 1000, lev[k]);
    for (int k = 0; k < 8; k++) step_no(n++), s.due = CYC, tone(&s, frq[k], lev[3]);
    for (int k = 0; k < 4; k++) step_no(n++), s.due = CYC, speech(&s, k & 1);
    LO(GB, 2);
    char t[32];
    um_int(um_put(t, "tl done late="), (int32_t)s.late);
    api->say(t);
    runs++;
    box(0, 60, 128, 100, 0);
    text(4, 64, "DONE", 0x07E0);
    text(4, 106, "HOLD PTT", 0xFFFF);
    text(4, 124, "AGAIN", 0xFFFF);
  }
end:
  REG(GA) = (REG(GA) & ~(3u << 22)) | (cfg0 & (3u << 22));
  REG(GA + 0x24) = (REG(GA + 0x24) & ~(0xFu << 12)) | (mux0 & (0xFu << 12));
  REG(TMR1) = 0;
  REG(TMR1 + 0x20) &= ~(1u << 12);
  api->fd_write(0x47, af0);
  return runs;
}
