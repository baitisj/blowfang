/* voicecut: [S14] can the UV-21 Pro's voice get louder without distortion by leaving out the bass its
   speaker can't play? (Jeff, 2026-12-26: with the receiver off while it speaks, PR #632, the voice
   is "much better but still not quite as loud as the PA audio"; the louder chain of PR #628, with its
   24 dB limiter and soft clip, "only served to cause distortion".) No clipping here: every variant ends
   in the player's own compressor (sotto/loud.h, peaks held at -1 dBFS) with the receiver off, as
   tts_run plays. Sotto-Micro saying "four four zero" (voicecut_clip.h), twice per step:
     1  NOW       loud.h, 12 dB up at most, as the radio plays it now
     2  CUT 300   a 300 Hz high-pass (2nd-order Butterworth), peaks back to -1 dBFS, then loud.h
     3  CUT 400   the same at 400 Hz
     4  CUT 300+  2 with loud.h allowed 18 dB up
     5  NOW       1 again
   Armed as afload.c: an hour's wait (VC_WAIT_MS), the backlight on, the go the radio's own PTT with the
   cable out, PTT again replays. REG_30 = 0 for the whole run (the amplifier off across both
   switches), back as found at the end and the receiver tuned again. Lines: "vc ready 30=....",
   "ARM ready name=UV21_VOICE_CUT go=PTT ...", "vc go", "vc n=N peak=P", "vc done late=N" (said
   again at the end, when the cable may be back). VC_EMU=1 (the emulator's test) paces by delay_us. MIT */
#include "uv21_mod.h"
#include "voicecut_clip.h"

#ifndef VC_WAIT_MS
#define VC_WAIT_MS 3600000u                /* an hour armed */
#endif
#ifndef VC_CLIP_N
#define VC_CLIP_N VC_N
#endif
#ifndef VC_EMU
#define VC_EMU 0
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
  if (VC_EMU) {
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

static char *hex4(char *p, uint32_t v) {
  for (int i = 12; i >= 0; i -= 4) *p++ = "0123456789abcdef"[v >> i & 15];
  *p = 0;
  return p;
}

static int32_t ulaw(uint32_t u) {          /* G.711 */
  u = ~u & 0xFFu;
  int32_t s = (int32_t)((((u & 0x0Fu) << 3) + 0x84u) << (u >> 4 & 7u)) - 0x84;
  return u & 0x80u ? -s : s;
}

/* 2nd-order Butterworth high-passes at 8 kHz, Q14 (scipy.signal.butter(2, f / 4000, "high")), and the
   gain (Q8) that puts this clip's peak back at -1 dBFS after each */
typedef struct { int16_t b0, b1, b2, a1, a2, post; } hp_t;
static const hp_t hp[2] = {
  {13868, -27737, 13868, -27348, 11741, 317},   /* 300 Hz */
  {13117, -26234, 13117, -25576, 10508, 358},   /* 400 Hz */
};

/* loud.h's compressor with its most gain as an argument (Q8) */
static int32_t loudg(int32_t x, int32_t *env, int32_t gain_q8) {
  int32_t a = x < 0 ? -x : x, e = *env - (*env >> 9);
  if (a > e) e = a;
  *env = e;
  return x * (e > 29000 * 256 / gain_q8 ? 29000 * 256 / e : gain_q8) >> 8;
}

/* one pass of the clip through variant n; its output's peak */
static int32_t play(snd_t *s, int n) {
  const hp_t *f = n == 2 || n == 4 ? &hp[0] : n == 3 ? &hp[1] : 0;
  int32_t gmax = n == 4 ? 2031 : 1020;     /* Q8: 18 dB, 12 dB (loud.h's LOUD_GAIN) */
  int32_t env = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0, peak = 0;
  for (int k = 0; k < VC_CLIP_N; k++) {
    int32_t x = ulaw(vc_clip[k]), v = x;
    if (f) {
      int64_t acc = (int64_t)f->b0 * x + (int64_t)f->b1 * x1 + (int64_t)f->b2 * x2
                    - (int64_t)f->a1 * y1 - (int64_t)f->a2 * y2;      /* (can pass 2^31) */
      int32_t y = (int32_t)(acc >> 14);
      x2 = x1, x1 = x, y2 = y1, y1 = y;
      v = y * f->post >> 8;
    }
    v = loudg(v, &env, gmax);
    int32_t a = v < 0 ? -v : v;
    if (a > peak) peak = a;
    out(s, v);
  }
  return peak;
}

int um_main(const um_api_t *api, uint8_t *ram, uint32_t ram_len) {
  static const char name[6][9] = {"", "NOW", "CUT 300", "CUT 400", "CUT 300+", "NOW"};
  char (*keep)[64] = (char (*)[64])ram;   /* the last run's lines, said again at the end */
  if (ram_len < 8 * 64) return -2;
  snd_t s = {api, 0, 0};
  uint16_t r30 = api->fd_read(0x30), r47 = api->fd_read(0x47);
  if (r30 & 0x000Eu) return -1;            /* transmitting: not here */
  hex4(um_put(keep[0], "vc ready 30="), r30);
  api->say(keep[0]);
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
  text(4, 4, "VOICE CUT", 0xFFE0);
  text(4, 64, "UNPLUG", 0xFFFF);
  text(4, 82, "CABLE", 0xFFFF);
  text(4, 106, "HOLD PTT", 0x07E0);
  text(4, 124, "TO START", 0x07E0);
  {
    char t[64];
    um_int(um_put(t, "ARM ready name=UV21_VOICE_CUT go=PTT dtmf=-1 cue=0 wait_s="), (int32_t)(VC_WAIT_MS / 1000u));
    api->say(t);                           /* the runner's arm step (docs/armed-tests.md) */
  }

  uint32_t t0 = api->ms();
  int runs = 0;
  while (api->ms() - t0 < VC_WAIT_MS) {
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
      if (now - t0 >= VC_WAIT_MS) goto end;
      api->delay_us(2000);
    }
    api->say("vc go");
    api->fd_write(0x47, 0x6040);           /* the amplifier is off (SURF left it so): no pop */
    api->fd_write(0x30, 0);                /* the receiver off, as tts_run (PR #632) */
    box(0, 36, 128, 124, 0);
    text(4, 106, "PLAYING", 0x07E0);
    s.late = 0, s.due = CYC;
    quiet(&s, 30);
    HI(GB, 2);                             /* the amplifier */
    quiet(&s, 700);
    for (int n = 1; n <= 5; n++) {
      step_no(n, name[n]);
      s.due = CYC;
      int32_t pk = play(&s, n);
      quiet(&s, 400);
      s.due = CYC;
      play(&s, n);
      quiet(&s, 900);
      um_int(um_put(um_int(um_put(keep[n], "vc n="), n), " peak="), pk);
      api->say(keep[n]);
    }
    LO(GB, 2);
    um_int(um_put(keep[6], "vc done late="), (int32_t)s.late);
    api->say(keep[6]);
    api->delay_us(20000);
    api->fd_write(0x30, r30);
    api->fd_write(0x47, r47);
    runs++;
    box(0, 36, 128, 124, 0);
    text(4, 64, "DONE", 0x07E0);
    text(4, 106, "HOLD PTT", 0xFFFF);
    text(4, 124, "AGAIN", 0xFFFF);
  }
end:
  if (!runs) api->say("ARM no via=timeout");
  for (int i = 0; runs && i < 7; i++) api->say(keep[i]);
  REG(GA) = (REG(GA) & ~(3u << 22)) | (cfg0 & (3u << 22));
  REG(GA + 0x24) = (REG(GA + 0x24) & ~(0xFu << 12)) | (mux0 & (0xFu << 12));
  REG(TMR1) = 0;
  REG(TMR1 + 0x20) &= ~(1u << 12);
  api->fd_write(0x47, r47);
  api->tune(api->rx_hz(), 1);
  return runs;
}
