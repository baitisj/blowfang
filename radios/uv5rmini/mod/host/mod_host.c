/* mod_host.c: a Mini RAM module run on the PC, for its screen and its behaviour.
 *
 * Built with the PC's compiler together with a module's source (mod/surf.c), this stands in
 * for the image's table of calls (mod/mini_mod.h): a 128 x 128 screen kept as pixels, a clock
 * that the module's waits and the stand-in's own costs move (a tune costs what the image's
 * costs, 30 ms), keys pressed by a script, and a receiver whose level register answers from a
 * made-up band: a quiet floor with a little noise and a few carriers, some keyed on and off.
 * It is not the radio and not the instruction simulator (system/emu_system.py runs the real
 * module on the real image): it is quick, and it draws what the module's C draws.
 *
 *   mod_host [--ms N] [--hz HZ] [--seed N] [--carrier HZ:RAW[:ON_MS:OFF_MS]]...
 *            [--key DOWN_MS:UP_MS:CODE]... [--shot MS:FILE.ppm]... [--quiet]
 *
 * --ms: how long the module runs before the cable "asks it to stop" (default 10000).
 * --hz: where the image listens (rx_hz; default 440850000). --carrier: a signal, RAW its level
 * register on its frequency (109 is the floor, 2 a dB), keyed ON_MS on and OFF_MS off when
 * given. --key: CODE as mm_api_t.keys gives it, hex (02 UP, 01 DOWN, 1FF the upper PTT).
 * --shot: the screen at that time as a PPM. The module's lines come out with their times;
 * the last line is "end RETURN ms=N tunes=N".
 * SPDX-License-Identifier: MIT */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../mini_mod.h"

#define W 128
#define H 128
#define FLOOR 109
#define TUNE_US 31000u          /* the image's tune: its 30 ms and the bus */
#define BUS_US 120u             /* a register read or write */
#define PX_US 2u                /* a pixel on the display's bus */

static uint16_t fb[W * H];
static uint64_t now_us;
static uint32_t end_ms = 10000, home_hz = 440850000u, tuned, tunes, seed = 1;
static uint16_t reg[128];
static int quiet, spk_on;

static struct {
  uint32_t hz, on, off;
  int raw;
} car[16];
static int ncar;
static struct {
  uint32_t down, up, code;
} key[64];
static int nkey;
static struct {
  uint32_t ms;
  const char *file;
  int done;
} shot[32];
static int nshot;

static uint32_t ms_now(void) { return (uint32_t)(now_us / 1000u); }

static void shots(void) {
  for (int i = 0; i < nshot; i++) {
    FILE *f;
    if (shot[i].done || ms_now() < shot[i].ms) continue;
    shot[i].done = 1;
    if (!(f = fopen(shot[i].file, "wb"))) {
      perror(shot[i].file);
      exit(2);
    }
    fprintf(f, "P6\n%d %d\n255\n", W, H);
    for (int k = 0; k < W * H; k++) {
      uint16_t c = fb[k];
      uint8_t rgb[3] = {(uint8_t)((c >> 11) * 255 / 31), (uint8_t)((c >> 5 & 63) * 255 / 63),
                        (uint8_t)((c & 31) * 255 / 31)};
      fwrite(rgb, 1, 3, f);
    }
    fclose(f);
  }
}

static void pass(uint64_t us) {
  now_us += us;
  shots();
}

/* the level register on the tuned frequency: the loudest carrier through a channel filter
   (flat to 6 kHz off, then 2 dB a kHz), over the floor, with a unit or two of noise */
static uint16_t level(void) {
  int best = FLOOR;
  seed = seed * 1103515245u + 12345u;
  for (int i = 0; i < ncar; i++) {
    int64_t d = (int64_t)tuned - (int64_t)car[i].hz;
    int raw = car[i].raw;
    if (car[i].on && ms_now() % (car[i].on + car[i].off) >= car[i].on) continue;
    if (d < 0) d = -d;
    if (d > 6000) raw -= (int)((d - 6000) * 4 / 1000);
    if (raw > best) best = raw;
  }
  return (uint16_t)(best + (int)(seed >> 16 & 3) - 1);
}

static void h_say(const char *s) {
  if (!quiet) printf("%7u %s\n", ms_now(), s);
}

static uint32_t h_ticks(void) {
  pass(5);
  return (uint32_t)(now_us / 100u);
}

static uint16_t h_fd_read(uint8_t r) {
  pass(BUS_US);
  if (r == 0x67) return level();
  return r < 128 ? reg[r] : 0;
}

static int h_fd_write(uint8_t r, uint16_t v) {
  pass(BUS_US);
  if (r == 0x33 || r == 0x36 || r == 0x37 || r >= 128) return -1;
  if (r == 0x30 && v != 0x0200 && v != 0xBFF1) return -1;
  reg[r] = v;
  return 0;
}

static void h_delay_us(uint32_t us) { pass(us); }

static void h_tune(uint32_t hz, int wide) {
  (void)wide;
  tuned = hz;
  tunes++;
  spk_on = 0;                             /* (the image's tune switches the audio off) */
  reg[0x47] = 0x6042;
  reg[0x43] = 0x3028;
  pass(TUNE_US);
}

/* image 5's hop: the frequency alone, four writes on the bus; the audio stays as it is */
static void h_hop(uint32_t hz, uint32_t settle_us) {
  tuned = hz;
  tunes++;
  pass(4 * BUS_US + (settle_us > 100000u ? 100000u : settle_us));
}

static uint32_t h_rx_hz(void) { return home_hz; }

static uint32_t h_ms(void) {
  pass(20);
  return ms_now();
}

static int h_poll(void) {
  pass(10);
  return ms_now() >= end_ms;
}

static uint32_t h_keys(void) {
  pass(60);
  for (int i = 0; i < nkey; i++)
    if (ms_now() >= key[i].down && ms_now() < key[i].up) return key[i].code;
  return MM_KEY_NONE;
}

static void h_speaker(int on) {
  spk_on = on;
  reg[0x47] = on ? 0x6142 : 0x6042;
  pass(BUS_US);
}

static void h_lines(const char *const *lines, uint32_t n) { (void)lines, (void)n; }

static void h_fill(int x, int y, int w, int h, uint16_t c) {
  if (x < 0) w += x, x = 0;
  if (y < 0) h += y, y = 0;
  if (x + w > W) w = W - x;
  if (y + h > H) h = H - y;
  for (int j = 0; j < h; j++)
    for (int i = 0; i < w; i++) fb[(y + j) * W + x + i] = c;
  if (w > 0 && h > 0) pass(50 + (uint64_t)w * h * PX_US);
}

static int wx, wy, ww, wh, wn;

static void h_px_begin(int x, int y, int w, int h) {
  if (x < 0 || y < 0 || w <= 0 || h <= 0 || x + w > W || y + h > H) {
    fprintf(stderr, "a window off the glass: %d %d %d %d\n", x, y, w, h);
    exit(3);
  }
  wx = x, wy = y, ww = w, wh = h, wn = 0;
  pass(50);
}

static void h_px_put(const uint16_t *px, int n) {
  for (int i = 0; i < n; i++, wn++) {
    if (wn >= ww * wh) {
      fprintf(stderr, "more pixels than the window holds\n");
      exit(3);
    }
    fb[(wy + wn / ww) * W + wx + wn % ww] = px[i];
  }
  pass((uint64_t)n * PX_US);
}

static void h_px_end(void) {
  if (wn != ww * wh) {
    fprintf(stderr, "a window closed with %d of %d pixels\n", wn, ww * wh);
    exit(3);
  }
}

static uint32_t num(const char **p, int base) {
  char *e;
  uint32_t v = (uint32_t)strtoul(*p, &e, base);
  *p = *e == ':' ? e + 1 : e;
  return v;
}

/* no transmitter on the PC: tx_on is refused, as on a radio that is not tuned inside 70 cm */
static int h_tx_on(uint32_t max_ms, uint32_t pa) {
  (void)max_ms;
  (void)pa;
  return -1;
}
static void h_tx_off(void) {}
/* so its most is the level-3 clamp, as on a radio without a calibration; and the battery is
   the reading our radio gave on its charger */
static uint32_t h_tx_pa_max(void) { return MM_TX_PA_MAX; }
static uint32_t h_batt(void) { return 731; }

int main(int argc, char **argv) {
  static uint8_t ram[MM_ARENA_SIZE] __attribute__((aligned(8)));
  mm_api_t api = {MM_ABI, MM_LEVEL, h_say, h_ticks, h_fd_read, h_fd_write, h_delay_us, h_tune, h_rx_hz, h_ms,
                  0, h_poll, h_keys, h_speaker, h_lines, h_fill, h_px_begin, h_px_put, h_px_end, h_hop,
                  h_tx_on, h_tx_off, h_tx_pa_max, h_batt, 0,   /* bt: no Bluetooth on the PC */
                  0, 0, h_say,                /* enc, bus_retime: not on the PC; say_q = say */
                  0,                          /* app_data: no store on the PC */
                  0};                         /* setting: no preferences on the PC */
  int ret;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : "";
    if (!strcmp(a, "--quiet")) {
      quiet = 1;
      continue;
    }
    i++;
    if (!strcmp(a, "--ms")) end_ms = num(&v, 10);
    else if (!strcmp(a, "--hz")) home_hz = num(&v, 10);
    else if (!strcmp(a, "--seed")) seed = num(&v, 10);
    else if (!strcmp(a, "--carrier") && ncar < 16) {
      car[ncar].hz = num(&v, 10);
      car[ncar].raw = (int)num(&v, 10);
      car[ncar].on = num(&v, 10);
      car[ncar++].off = num(&v, 10);
    } else if (!strcmp(a, "--key") && nkey < 64) {
      key[nkey].down = num(&v, 10);
      key[nkey].up = num(&v, 10);
      key[nkey++].code = num(&v, 16);
    } else if (!strcmp(a, "--shot") && nshot < 32) {
      shot[nshot].ms = num(&v, 10);
      shot[nshot++].file = v;
    } else {
      fprintf(stderr, "mod_host: what is %s?\n", a);
      return 2;
    }
  }
  /* the registers SURF reads back and restores, as the image's start table leaves them */
  reg[0x47] = 0x6042, reg[0x13] = 0x03BE, reg[0x73] = 0x4691, reg[0x7E] = 0x303E, reg[0x3D] = 0x2AAB;
  reg[0x43] = 0x3028, reg[0x4D] = 0xA032, reg[0x4E] = 0x6F32, reg[0x4F] = 0x2828, reg[0x78] = 0x5957;
  tuned = home_hz;
  ret = mm_main(&api, ram, sizeof ram);
  now_us = (uint64_t)0xFFFFFFFFu * 1000u;       /* (every shot not yet taken: the last screen) */
  shots();
  printf("end %d ms=%u tunes=%u\n", ret, end_ms, tunes);
  return 0;
}
