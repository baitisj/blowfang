/* afload: [S13] is the UV-21 Pro's voice quiet because of the RF chip's audio output? (Jeff,
   2026-12-26: the neural voice plays "at least 9 dB down from the loudness of the static that comes
   over the speaker when I set MON enabled"; a louder digital chain "only served to cause distortion.
   The problem lies elsewhere, probably in some audio path related register setting.")
   On the K6 (docs/k6-mic-probe.md) the MCU's PWM reaches the speaker amplifier's input through about
   22 kohm of filter, the BK48xx's AF output through only 2.2 kohm: a muted AF output that still
   drives its pin holds that node down. This plays the same 1 kHz tone (-6 dBFS) and the same speech
   (peaks at -1 dBFS, as the voice plays) under each state of the chip's audio output:
     1  REG_47 AF muted (0x6040)                       what the voice does now
     2  REG_47 0x6042, the stock UV-21's and Mini's mute word (bit 1 set)
     3  1 and REG_30's AF DAC bit (9) off
     4  REG_47 = 0, REG_48 = 0: how the RT-950 takes its idle BK4829 off the shared audio bus
     5  4 and REG_30's AF DAC bit off
     6  1 and REG_30 = 0 (the receiver off, K6 Aura's park for its FM chip)
     7  6 and REG_37's low four bits off (the stock K6's battery save, 0x1D00, by analogy)
     8  1 again
   The amplifier (PB2) is off for 30 ms around each change, so a pop doesn't hide the answer.
   Each state is set just before its sound and put back after it (REG_37, REG_48, REG_30 by way of 0,
   REG_47), and the receiver is tuned back to SURF's frequency at the end. No radio is keyed; every
   write passes the firmware's receive-only filter. Armed as tonelvl.c: an hour's wait, the backlight
   on, the screen saying what to press, the go the radio's own PTT (cable out), PTT again replays.
   Lines: "af ready 30=.. 37=.. 47=.. 48=..", "ARM ready name=UV21_AF_TEST go=PTT ...", "af go", "af n=N 30=.. 37=.. 47=.. 48=.." (read back
   while it plays), "af done late=N". AF_EMU=1 (the emulator's test) paces by delay_us. MIT */
#include "uv21_mod.h"
#include "tonelvl_clip.h"

#ifndef AF_TONE_N
#define AF_TONE_N 8000                     /* 1 s */
#endif
#ifndef AF_WAIT_MS
#define AF_WAIT_MS 3600000u                /* an hour armed */
#endif
#ifndef AF_CLIP_N
#define AF_CLIP_N CLIP_N
#endif
#ifndef AF_EMU
#define AF_EMU 0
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
static void step_no(int n, const char *name) {
  char t[8] = {'S', 'T', 'E', 'P', ' ', (char)('0' + n), 0};
  box(0, 36, 128, 40, 0);
  text(4, 40, t, 0xFFFF);
  text(4, 58, name, 0xFFE0);
}

/* ---- the sound ---- */
typedef struct { const um_api_t *api; uint32_t due, late; } snd_t;

static void out(snd_t *s, int32_t x) {     /* x: int16 */
  if (AF_EMU) {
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
  for (int i = 0; i < AF_TONE_N; i++, ph += st) out(s, sine(ph & 0xFFFF) * amp_q15 >> 15);
  quiet(s, 400);
}
static void speech(snd_t *s, int comp) {
  static const int8_t ix[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
  int32_t p = 0, env = 0;
  int i = 0;
  for (int k = 0; k < AF_CLIP_N; k++) {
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


static char *hex4(char *p, uint32_t v) {
  for (int i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[v >> i & 15];
  *p = 0;
  return p;
}
static void regs_line(const um_api_t *api, const char *head, int n, char *t) {
  static const uint8_t r[4] = {0x30, 0x37, 0x47, 0x48};
  char *p = um_put(t, head);
  if (n) *p++ = (char)('0' + n), *p = 0;
  for (int i = 0; i < 4; i++) {
    *p++ = ' ';
    *p++ = (char)('0' + (r[i] >> 4)), *p++ = (char)('0' + (r[i] & 15)), *p++ = '=';
    p = hex4(p, api->fd_read(r[i]));
  }
  api->say(t);
}

typedef struct { uint16_t r30, r37, r47, r48; } chip_t;

#define AF_MUTE 0x6040u
#define DAC_BIT 0x0200u

static void state(const um_api_t *api, const chip_t *c, int n) {
  api->fd_write(0x47, n == 2 ? 0x6042u : n == 4 || n == 5 ? 0 : AF_MUTE);
  if (n == 4 || n == 5) api->fd_write(0x48, 0);
  if (n == 3 || n == 5) api->fd_write(0x30, c->r30 & ~DAC_BIT);
  if (n == 6 || n == 7) api->fd_write(0x30, 0);
  if (n == 7) api->fd_write(0x37, c->r37 & ~0x000Fu);
}
static void restore(const um_api_t *api, const chip_t *c, int n) {
  if (n == 7) api->fd_write(0x37, c->r37), api->delay_us(10000);
  if (n == 4 || n == 5) api->fd_write(0x48, c->r48);
  if (n == 3 || n == 5 || n == 6 || n == 7)
    api->fd_write(0x30, 0), api->delay_us(1000), api->fd_write(0x30, c->r30);
  api->fd_write(0x47, AF_MUTE);
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char name[9][9] = {"", "MUTED", "STOCK", "DAC OFF", "BUS OFF", "BUS DAC", "RX OFF", "SLEEP", "MUTED"};
  char (*keep)[64] = (char (*)[64])ram;   /* the last run's lines, said again at the end, when the
                                              cable may be back in (with it out they go nowhere) */
  if (ram_len < 10 * 64) return -2;
  snd_t s = {api, 0, 0};
  chip_t c = {api->fd_read(0x30), api->fd_read(0x37), api->fd_read(0x47), api->fd_read(0x48)};
  if (c.r30 & 0x000Eu) return -1;          /* transmitting: not here */
  regs_line(api, "af ready", 0, keep[0]);
  api->fd_write(0x47, AF_MUTE);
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
  text(4, 4, "AF TEST", 0xFFE0);
  text(4, 64, "UNPLUG", 0xFFFF);
  text(4, 82, "CABLE", 0xFFFF);
  text(4, 106, "HOLD PTT", 0x07E0);
  text(4, 124, "TO START", 0x07E0);
  {
    char t[64];
    um_int(um_put(t, "ARM ready name=UV21_AF_TEST go=PTT dtmf=-1 cue=0 wait_s="), (int32_t)(AF_WAIT_MS / 1000u));
    api->say(t);                           /* the runner's arm step (docs/armed-tests.md) */
  }

  uint32_t t0 = api->ms();
  int runs = 0;
  while (api->ms() - t0 < AF_WAIT_MS) {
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
      if (now - t0 >= AF_WAIT_MS) goto end;
      api->delay_us(2000);
    }
    api->say("af go");
    HI(GB, 2);                             /* the amplifier: SURF switches it off as it leaves */
    box(0, 36, 128, 124, 0);
    text(4, 106, "PLAYING", 0x07E0);
    s.late = 0, s.due = CYC;
    quiet(&s, 1000);
    for (int n = 1; n <= 8; n++) {
      step_no(n, name[n]);
      LO(GB, 2);                           /* the amplifier off while the chip's output changes: */
      state(api, &c, n);                   /* an AF DAC switched off pops (mini_rf.c, k6-fm-chip.md) */
      s.due = CYC;
      quiet(&s, 30);
      HI(GB, 2);
      quiet(&s, 300);
      regs_line(api, "af n=", n, keep[n]);
      tone(&s, 1000, 16422);
      speech(&s, 0);
      LO(GB, 2);
      restore(api, &c, n);
      quiet(&s, 30);
      HI(GB, 2);
    }
    LO(GB, 2);
    um_int(um_put(keep[9], "af done late="), (int32_t)s.late);
    api->say(keep[9]);
    runs++;
    box(0, 36, 128, 124, 0);
    text(4, 64, "DONE", 0x07E0);
    text(4, 106, "HOLD PTT", 0xFFFF);
    text(4, 124, "AGAIN", 0xFFFF);
  }
end:
  if (!runs) api->say("ARM no via=timeout");
  for (int i = 0; runs && i < 10; i++) api->say(keep[i]);
  REG(GA) = (REG(GA) & ~(3u << 22)) | (cfg0 & (3u << 22));
  REG(GA + 0x24) = (REG(GA + 0x24) & ~(0xFu << 12)) | (mux0 & (0xFu << 12));
  REG(TMR1) = 0;
  REG(TMR1 + 0x20) &= ~(1u << 12);
  api->fd_write(0x47, c.r47);
  api->tune(api->rx_hz(), 1);
  return runs;
}
