/* miccodec.c: the UV-5R Mini's microphone line through the AC695N's audio codec (mic preamp up to
 * 28 dB and a 16-bit converter), where micrec heard it through the 10-bit SARADC and a soft voice
 * stayed under one step (2026-12-09).
 *
 * Why this pin: micprobe found PC6, JieLi's MIC input (MIC_HW_IO), on the jack's mic line: at the
 * top rail with the K-plug cable in, about 924 of 1023 with live noise with it out, and the step
 * between the two looks passed through a capacitor (a slow settle when the SARADC starts loading
 * it), the way JieLi's own boards feed the codec ("mic_capless 0": a capacitor in front of the
 * pin, the mic biased outside the chip).
 *
 * What it does: opens the codec's mic channel with JieLi's own driver (audio_adc.c.o from media.a,
 * linked with mini_mod.py --jl-lib media.a:audio_adc.c.o; Apache-2.0, see NOTICE) in the plain
 * mode: no capless DC servo, no internal mic bias. PC7, the chip's internal bias pin, is this
 * board's band switch and is never touched (mic_bias_inside 0, mic_bias_keep 0, and
 * audio_mic_ldo_en is never called). The driver's interrupt is not taken: the loop polls the
 * channel's pending bit and calls JieLi's handler itself. Before it starts, the module does the
 * part of JieLi's audio_dac_init that the converter shares (the audio clock from the PLL, the
 * DAC's analog defaults), without the DAC itself or its interrupt.
 *
 * At MC_RATE (8000/s), MC_GAIN (0 to 14, 2 dB a step) it records REC_MS: the first RAW_MS from
 * RAW_AT_MS kept raw (16 bits) and every 250 ms summed into one window line: mean, low, high,
 * mean absolute step from the last window's mean, and the 1000 Hz and 1250 Hz correlations (sums
 * of x * sin and x * cos, scaled by 2^14, over the window; amplitude = 2 * sqrt(i*i + q*q) / n).
 * Every register it moves is read first and written back as found at the end (the PLL: only
 * the bit it set), and the lines say both.
 *
 * -D MC_CABLE_OUT=1: the screen says PULL CABLE / THEN MENU, MENU starts it (and the cue with
 * -D MC_CUE=1), PLUG CABLE / THEN MENU before anything is said. 0: it runs at once, cable in.
 * -D MC_TALK_MS=n: after the first recording the backlight flashes and the screen says TALK LOUD
 * / PRESS MENU; MENU starts a second recording of n ms (raw, TALK NOW with the seconds left).
 * -D MC_R64=1 (default with the cable out): the BK4829's mic bits on over its bus during the
 * recordings and its mic level (0x64) read every 5 ms into the windows (r64, r64max).
 * Every step that waits for MENU flashes the backlight (PB7, left as found after).
 * -D MC_CUE=1: AG7EW in Morse at pa 1 where the image listens before recording, for the bench's
 * `pluto cue` (as micprobe); needs --level 3.
 *
 * Lines: "mk start", "mk reg <name> was <hex> run <hex>", "mk sum ...", "mk w <ms> <gain> <mean>
 * <lo> <hi> <mad> <i1k> <q1k> <ir> <qr>", "mk r <index hex> <hex4 * 40>", "mk done".
 * Returns the count of samples taken, or < 0.
 * SPDX-License-Identifier: MIT */
#include "mini_mod.h"
#include "mm_libc.h"

#ifndef MC_CABLE_OUT
#define MC_CABLE_OUT 0
#endif
#ifndef MC_CUE
#define MC_CUE 0
#endif
#ifndef MC_RATE
#define MC_RATE 8000u
#endif
#ifndef MC_GAIN
#define MC_GAIN 10u                     /* 20 dB */
#endif
#ifndef REC_MS
#define REC_MS (MC_CUE ? 40000u : 8000u)
#endif
#ifndef RAW_MS
#define RAW_MS 4000u
#endif
#ifndef RAW_AT_MS
#define RAW_AT_MS 0u
#endif
#ifndef MC_TALK_MS
#define MC_TALK_MS 0u                   /* > 0: after the first recording, a second one of the voice */
#endif
#ifndef MC_R64
#define MC_R64 MC_CABLE_OUT             /* 1: the BK4829's mic level (0x64) beside, mic bits on */
#endif
#ifndef MC_SELFTEST
#define MC_SELFTEST 0                   /* 1: PC6's own pulls switched at 1 kHz in 2-4 s and 5-7 s */
#endif
#ifndef WAIT_MS
#define WAIT_MS 1200000u                /* 20 minutes: inside the job's 1600 s */
#endif
#if MC_CUE && MM_NEED_LEVEL < 3
#error "build with --level 3 or more for the cue (tx_on)"
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;

/* ---- JieLi's audio ADC driver: the structures as its header gives them (fw-AC63_BT_SDK
 * include_lib/media/media_develop/media/cpu/br23/asm/audio_adc.h) ---- */
struct list_head {
  struct list_head *next, *prev;
};
struct adc_platform_data {
  u8 mic_channel;
  u8 mic_ldo_isel;
  u8 mic_capless;
  u8 mic_bias_res;
  u8 mic_ldo_vsel : 2;
  u8 mic_bias_inside : 1;
  u8 mic_bias_keep : 1;
  u8 reserved : 4;
  u8 ladc_num;
  const void *ladc;
};
struct capless_low_pass {
  u16 bud;
  u16 count;
  u16 pass_num;
  u16 tbidx;
};
struct audio_adc_output_hdl {
  struct list_head entry;
  void *priv;
  void (*handler)(void *, s16 *, int);
};
struct audio_adc_hdl {
  struct list_head head;
  const struct adc_platform_data *pd;
  int ref;
  u8 channel;
  u8 input;
  u8 state;
  u8 mic_ldo_state : 1;
  struct capless_low_pass lp;
  int last_dacr32;
};
struct adc_mic_ch {
  u8 gain;
  u8 buf_num;
  u16 buf_size;
  u16 sample_rate;
  s16 *bufs;
  struct audio_adc_hdl *hdl;
};
void audio_adc_init(struct audio_adc_hdl *, const struct adc_platform_data *);
void audio_adc_add_output_handler(struct audio_adc_hdl *, struct audio_adc_output_hdl *);
void audio_adc_del_output_handler(struct audio_adc_hdl *, struct audio_adc_output_hdl *);
void audio_adc_irq_handler(struct audio_adc_hdl *);
int audio_adc_mic_open(struct adc_mic_ch *, int, struct audio_adc_hdl *);
int audio_adc_mic_set_sample_rate(struct adc_mic_ch *, int);
int audio_adc_mic_set_gain(struct adc_mic_ch *, int);
int audio_adc_mic_set_buffs(struct adc_mic_ch *, s16 *, u16, u8);
int audio_adc_mic_start(struct adc_mic_ch *);
int audio_adc_mic_close(struct adc_mic_ch *);

/* what the driver asks of its system: no log (the tag off lets the link drop every log call),
 * no interrupts to hold off (none is taken), and "the DAC is not set up" so that closing the
 * mic puts the shared analog parts down too (the module writes them back as found after) */
const unsigned char log_tag_const_i_AUD_ADC = 0;
void log_print(int level, const char *tag, const char *fmt, ...);
void log_print(int level, const char *tag, const char *fmt, ...) {
  (void)level;
  (void)tag;
  (void)fmt;
}
int printf(const char *fmt, ...);
int printf(const char *fmt, ...) {
  (void)fmt;
  return 0;
}
void local_irq_disable(void);
void local_irq_disable(void) {}
void local_irq_enable(void);
void local_irq_enable(void) {}
int audio_dac_init_status(void);
int audio_dac_init_status(void) { return 0; }

/* ---- registers (fw-AC63_BT_SDK include_lib/driver/cpu/br23/asm/br23.h) ---- */
#define R32(a) (*(volatile u32 *)(a))
#define R16(a) (*(volatile u16 *)(a))
#define PLL_CON1 0x1E0044u
#define DAA_CON0 0x1E19C0u
#define DAA_CON1 0x1E19C4u
#define DAA_CON2 0x1E19C8u
#define DAA_CON3 0x1E19CCu
#define DAA_CON7 0x1E19DCu
#define ADA_CON0 0x1E19E0u
#define ADA_CON1 0x1E19E4u
#define ADA_CON2 0x1E19E8u
#define ADA_CON3 0x1E19ECu
#define ADA_CON4 0x1E19F0u
#define AUD_DAC_CON 0x1E2F00u
#define AUD_DAC_DTV 0x1E2F30u
#define AUD_DAC_DTB 0x1E2F34u
#define AUD_ADC_CON 0x1E2F40u
#define AUD_ADC_HWP 0x1E2F50u
#define AUD_ADC_SRP 0x1E2F54u
#define PC_DIR 0x1E5088u
#define PC_DIE 0x1E508Cu
#define PC_PU 0x1E5090u
#define PC_PD 0x1E5094u
#define ADC_PND (1u << 7)
#define PC7 (1u << 7)

static const struct {
  u32 a;
  char name[6];
} REGS[] = {
    {PLL_CON1, "pll1"},
    {DAA_CON0, "daa0"},
    {DAA_CON1, "daa1"},
    {DAA_CON2, "daa2"},
    {DAA_CON3, "daa3"},
    {DAA_CON7, "daa7"},
    {ADA_CON0, "ada0"},
    {ADA_CON1, "ada1"},
    {ADA_CON2, "ada2"},
    {ADA_CON3, "ada3"},
    {ADA_CON4, "ada4"},
    {AUD_DAC_CON, "dac"},
    {AUD_DAC_DTV, "dtv"},
    {AUD_DAC_DTB, "dtb"},
    {AUD_ADC_CON, "adc"},
    {PC_DIR, "pcdir"},
    {PC_DIE, "pcdie"},
    {PC_PU, "pcpu"},
    {PC_PD, "pcpd"},
};
#define NREG (sizeof REGS / sizeof REGS[0])
static u32 was[NREG], run[NREG];

static void regs_read(u32 *v) {
  for (u32 k = 0; k < NREG; k++) v[k] = R32(REGS[k].a);
}

/* back as found: the converter off first, then the analog parts, the DAC word, the PLL's audio
 * bit alone, and PC6's pad (PC7 is checked, never written) */
static void regs_restore(void) {
  R32(AUD_ADC_CON) = was[14];
  for (u32 k = 1; k <= 10; k++) R32(REGS[k].a) = was[k];
  R32(AUD_DAC_CON) = was[11];
  R16(AUD_DAC_DTV) = (u16)was[12];
  R16(AUD_DAC_DTB) = (u16)was[13];
  if (!(was[0] & (1u << 30))) R32(PLL_CON1) &= ~(1u << 30);
  for (u32 k = 15; k < NREG; k++) R32(REGS[k].a) = (R32(REGS[k].a) & ~(1u << 6)) | (was[k] & (1u << 6));
}

/* the part of JieLi's audio_dac_init (media.a audio_dac.c.o) that the converter shares: the
 * audio clock from the PLL, the DAC's analog word to its defaults, the DAC itself left off */
static void audio_base(void) {
  R32(PLL_CON1) |= 1u << 30;
  R32(DAA_CON0) |= 0x1000u;
  R32(DAA_CON0) &= ~0x1E000u;
  R32(DAA_CON0) = (R32(DAA_CON0) & ~(3u << 17)) | 2u << 17;
  R32(AUD_DAC_CON) &= ~0x100u;
  R32(DAA_CON3) &= ~0x40u;
  R32(AUD_DAC_CON) = 0;
  R16(AUD_DAC_DTV) = 0;
}

/* ---- the recording ---- */
#define WIN_N (MC_RATE / 4u)            /* 250 ms */
#define PTS 256u                        /* samples a buffer: one pending each 32 ms */
#define MAX_WIN ((REC_MS + MC_TALK_MS) / 250u + 4u)

typedef struct {
  int32_t sum;
  s16 lo, hi;
  u32 mad;
  int32_t i1, q1, ir, qr;
  u32 r64sum;
  u16 r64max, r64n;
  u16 n;
  u8 gain, seg;
} win_t;

/* sin over 32 steps, scaled 2^14: 1000 Hz at 8000/s is 4 steps a sample, 1250 Hz 5 */
static const s16 SIN32[32] = {
    0,      3196,   6270,   9102,   11585,  13623,  15137,  16069,
    16384,  16069,  15137,  13623,  11585,  9102,   6270,   3196,
    0,      -3196,  -6270,  -9102,  -11585, -13623, -15137, -16069,
    -16384, -16069, -15137, -13623, -11585, -9102,  -6270,  -3196,
};

static const mm_api_t *A;
static struct audio_adc_hdl hdl;
static struct adc_mic_ch mic;
static struct audio_adc_output_hdl out;
static const struct adc_platform_data PD = {
    .mic_channel = 0,
    .mic_ldo_isel = 2,                  /* JieLi's boards' setting */
    .mic_capless = 0,                   /* a capacitor in front of PC6: no DC servo */
    .mic_bias_res = 0,
    .mic_ldo_vsel = 2,
    .mic_bias_inside = 0,               /* never PC7: the band switch here */
    .mic_bias_keep = 0,
};
static s16 dma[PTS * 2u];
static win_t *wins;
static s16 *raw;
static u32 raw_cap, raw_n, raw_from, nwin, taken, settle, ph1, phr, buffers, maxbuf;
static int32_t last_mean;
static int recording, raw_on;
static u32 seg;

static void on_samples(void *priv, s16 *d, int bytes) {
  u32 n = (u32)bytes / 2u;
  (void)priv;
  buffers++;
  if (n > maxbuf) maxbuf = n;
  if (!recording) return;
  for (u32 k = 0; k < n; k++) {
    int32_t x = d[k];
    win_t *w;
    if (settle) {                       /* the first samples after the start: dropped */
      settle--;
      continue;
    }
    if (raw_on && taken >= raw_from && raw_n < raw_cap) raw[raw_n++] = (s16)x;
    taken++;
    if (nwin >= MAX_WIN) continue;
    w = &wins[nwin];
    if (!w->n) {
      w->lo = w->hi = (s16)x;
      w->gain = mic.gain;
      w->seg = (u8)seg;
    }
    w->sum += x;
    if (x < w->lo) w->lo = (s16)x;
    if (x > w->hi) w->hi = (s16)x;
    w->mad += (u32)(x > last_mean ? x - last_mean : last_mean - x);
    w->i1 += (x * SIN32[ph1] + 8192) >> 14;   /* rounded: a floor would add -1000 a window */
    w->q1 += (x * SIN32[(ph1 + 8u) & 31u] + 8192) >> 14;
    w->ir += (x * SIN32[phr] + 8192) >> 14;
    w->qr += (x * SIN32[(phr + 8u) & 31u] + 8192) >> 14;
    ph1 = (ph1 + 4u) & 31u;
    phr = (phr + 5u) & 31u;
    if (++w->n == WIN_N) {
      last_mean = w->sum / (int32_t)WIN_N;
      nwin++;
    }
  }
}

/* ---- the cue (as micprobe.c) ---- */
#if MC_CUE
#define HZ 440850000u
#define MCW_WORD 8260u                  /* 0x71: 800 Hz */
#define MCW_ON 0xBC00u
#define MCW_UNIT_MS 48u
#define CUE_PA 1u
static const char CALL[] = "AG7EW";
static u32 morse(char c) {              /* elements, first in bit 0, 1 = dah; count in 4..7 */
  switch (c) {
    case 'A': return 2u << 4 | 0x2u;
    case 'G': return 3u << 4 | 0x3u;
    case '7': return 5u << 4 | 0x03u;
    case 'E': return 1u << 4 | 0x0u;
    case 'W': return 3u << 4 | 0x6u;
    default: return 0;
  }
}

static void wait_ms(u32 ms) {
  u32 t0 = A->ms();
  while (A->ms() - t0 < ms) A->delay_us(1000);
}

static int cue(void) {
  int on;
  A->tune(HZ, 1);
  A->fd_write(0x71, MCW_WORD);
  A->fd_write(0x70, 0);
  on = A->tx_on(8000, CUE_PA);
  if (on) return on;
  wait_ms(200);
  for (const char *c = CALL; *c; c++) {
    u32 m = morse(*c), n = (m >> 4) & 15u;
    for (u32 e = 0; e < n; e++) {
      A->fd_write(0x70, MCW_ON);
      wait_ms(((m >> e) & 1u ? 3u : 1u) * MCW_UNIT_MS);
      A->fd_write(0x70, 0);
      wait_ms(MCW_UNIT_MS);
    }
    wait_ms(2u * MCW_UNIT_MS);
  }
  A->tx_off();
  A->fd_write(0x71, 0);
  A->tune(HZ, 1);
  return 0;
}
#endif

/* ---- the BK4829's mic bits over its bus (micprobe.c, the K6's micadc.h rule: receive only,
 * the amplifier idle, read back, cleared at the end) and its mic level 0x64 ---- */
#define PA_BASE 0x1E5000u
#define PB_BASE 0x1E5040u
#define PC_BASE 0x1E5080u
#if MC_R64
static void bus_pin(u32 port, u32 pin, int level) {
  u32 m = 1u << pin;
  if (level) R32(port) |= m;
  else R32(port) &= ~m;
  R32(port + 8u) &= ~m;
}

static void bus_write(u32 reg, u32 v) {
  u32 word = (reg & 0x7Fu) << 16 | (v & 0xFFFFu);
  bus_pin(PC_BASE, 1, 0);
  A->delay_us(3);
  for (int i = 23; i >= 0; i--) {
    bus_pin(PA_BASE, 10, 0);
    bus_pin(PC_BASE, 0, (word >> i) & 1u);
    A->delay_us(3);
    bus_pin(PA_BASE, 10, 1);
    A->delay_us(3);
  }
  bus_pin(PC_BASE, 1, 1);
  A->delay_us(3);
  bus_pin(PA_BASE, 10, 0);
  bus_pin(PC_BASE, 0, 0);
}

static int mic_bits(int on) {
  u32 now = A->fd_read(0x30), want = on ? now | 0x0006u : now & ~0x0006u;
  if ((now & ~0x0006u) != 0xBFF1u || (A->fd_read(0x36) & 0x0080u)) return -1;
  if (want == now) return 0;
  bus_write(0x30, want);
  return A->fd_read(0x30) == want ? 1 : -1;
}
#endif

/* ---- the backlight (PB7) flashes while a step waits for MENU (Jeff 2026-12-09: "better
 * warning such as flashing light and waiting for button presses") ---- */
#define BL (1u << 7)

static void show(const char *a, const char *b) {
  const char *l[4] = {"MIC CODEC", a, b, ""};
  A->lines(l, 3);
}

#if MC_CABLE_OUT
static int menu(void) {
  u32 t0 = A->ms(), bl = R32(PB_BASE) & BL, n = 0;
  int down = 0, rc = 0;
  while (A->ms() - t0 < WAIT_MS) {
    u32 k = A->keys() & 0xFFu;
    if (k == MM_KEY_MENU) down = 1;
    else if (down && k == MM_KEY_NONE) {
      rc = 1;
      break;
    }
    if (A->poll()) break;
    if (++n % 15u == 0) R32(PB_BASE) ^= BL;   /* 300 ms on, 300 ms off */
    A->delay_us(20000);
  }
  R32(PB_BASE) = (R32(PB_BASE) & ~BL) | bl;
  return rc;
}
#endif

/* polls the converter for ms: JieLi's handler for every pending buffer. -> 0, or -1 when no
 * buffer came for 200 ms */
/* -D MC_SELFTEST=1: a known signal on PC6 from the chip itself, cable in: its pull-up (2-4 s)
 * and then pull-up against pull-down (5-7 s) switched every 0.5 ms, a 1 kHz square through
 * the pin's pulls only (no output driver). Seen in the codec: PC6 is its input; not seen: the
 * codec is not listening on PC6. */
#if MC_SELFTEST
static u32 st_t0, st_last, st_on;
#endif
static void selftest(void) {
#if MC_SELFTEST
  u32 now = A->ticks(), t = (now - st_t0) / 10u;  /* ms */
  int phase = t >= 2500u && t < 4500u ? 1 : t >= 5500u && t < 7500u ? 2 : 0;
  if (now - st_last < 5u) return;
  st_last = now;
  st_on ^= 1u;
  if (!phase) {
    R32(PC_PU) &= ~(1u << 6);
    R32(PC_PD) &= ~(1u << 6);
  } else if (st_on) {
    R32(PC_PD) &= ~(1u << 6);
    R32(PC_PU) |= 1u << 6;
  } else {
    R32(PC_PU) &= ~(1u << 6);
    if (phase == 2) R32(PC_PD) |= 1u << 6;
  }
#endif
}

static int pump(u32 ms, int countdown) {
  u32 t0 = A->ms(), last = t0, spin = 0, shown = 0xFFFFu;
#if MC_R64
  u32 r64t = A->ticks();
#endif
  while (A->ms() - t0 < ms) {
    if (MC_SELFTEST) selftest();
    if (countdown) {
      u32 left = (ms - (A->ms() - t0) + 999u) / 1000u;
      if (left != shown) {
        char d[12], *q = mm_int(mm_put(d, "SECONDS "), (int32_t)left);
        *q = 0;
        shown = left;
        show("TALK NOW", d);
      }
    }
#if MC_R64
    if (A->ticks() - r64t >= 50u && !settle && nwin < MAX_WIN) {   /* every 5 ms */
      u32 v = A->fd_read(0x64);
      win_t *w = &wins[nwin];
      r64t = A->ticks();
      w->r64sum += v;
      w->r64n++;
      if (v > w->r64max) w->r64max = (u16)v;
    }
#endif
    if (R32(AUD_ADC_CON) & ADC_PND) {
      audio_adc_irq_handler(&hdl);
      last = A->ms();
    } else if (A->ms() - last > 200u) {
      return -1;
    }
    if (++spin >= 64u) {                /* the watchdog */
      spin = 0;
      A->delay_us(1);
    }
  }
  return 0;
}

/* one recording: the codec opened, ms of it pumped, closed, every register back as found */
static u32 ticks_all, b_all, pc7_moved;
static int mic_rc = 1;
static int record(u32 ms, int with_raw, int countdown) {
  u32 t0, b0, pc7 = R32(PC_DIR) & PC7;
  int rc;
  regs_read(was);
  audio_base();
  audio_adc_init(&hdl, &PD);
  audio_adc_mic_open(&mic, 1, &hdl);
  audio_adc_mic_set_sample_rate(&mic, MC_RATE);
  audio_adc_mic_set_gain(&mic, MC_GAIN);
  audio_adc_mic_set_buffs(&mic, dma, PTS * 2u, 2);
  out.handler = on_samples;
  out.priv = &hdl;
  audio_adc_add_output_handler(&hdl, &out);
  audio_adc_mic_start(&mic);
  regs_read(run);
#if MC_R64
  mic_rc = mic_bits(1);
#endif
  if (MC_TALK_MS > 0u && with_raw) raw_from = taken;
  raw_on = with_raw;
  settle = MC_RATE / 2u;                /* 0.5 s for the preamp and its capacitor */
  recording = 1;
#if MC_SELFTEST
  st_t0 = st_last = A->ticks();
#endif
  b0 = buffers;
  t0 = A->ticks();
  rc = pump(ms + 500u, countdown);
  ticks_all += A->ticks() - t0;
  b_all += buffers - b0;
  recording = 0;
  if (nwin < MAX_WIN && wins[nwin].n) nwin++;   /* a part window ends with the recording */
#if MC_R64
  mic_bits(0);
#endif
  audio_adc_del_output_handler(&hdl, &out);
  audio_adc_mic_close(&mic);
  regs_restore();
  if ((R32(PC_DIR) & PC7) != pc7) pc7_moved = 1;
  seg++;
  return rc;
}

int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len) {
  char t[200], *p;
  int rc = 0, cue_rc = 1;

  A = api;
  wins = (win_t *)ram;
  raw = (s16 *)(ram + MAX_WIN * sizeof(win_t));
  raw_cap = (ram_len - MAX_WIN * sizeof(win_t) - 256u) / 2u;
  if (raw_cap > RAW_MS * (MC_RATE / 1000u)) raw_cap = RAW_MS * (MC_RATE / 1000u);
  raw_from = RAW_AT_MS * (MC_RATE / 1000u);
  memset(wins, 0, MAX_WIN * sizeof(win_t));

  p = mm_int(mm_put(t, "mk start rate="), MC_RATE);
  p = mm_int(mm_put(p, " gain="), MC_GAIN);
  p = mm_int(mm_put(p, " rec="), REC_MS);
  p = mm_int(mm_put(p, " talk="), MC_TALK_MS);
  p = mm_int(mm_put(p, " raw="), (int32_t)raw_cap);
  p = mm_int(mm_put(p, " raw_at="), RAW_AT_MS);
  p = mm_int(mm_put(p, " cable_out="), MC_CABLE_OUT);
  p = mm_int(mm_put(p, " cue="), MC_CUE);
  p = mm_int(mm_put(p, " r64="), MC_R64);
  p = mm_int(mm_put(p, " bat="), (int32_t)(api->level >= 4 ? api->batt() : 0));
  api->say(t);
#if MC_CABLE_OUT
  show("PULL CABLE", "THEN MENU");
  api->say("mk armed: pull the cable, then MENU");
  if (!menu()) return -3;
#endif
#if MC_CUE
  show("QUIET", "TONES SOON");
  cue_rc = cue();
#endif
  show(MC_CABLE_OUT ? "QUIET" : "CABLE IN", MC_CUE ? "TONES" : "");
  rc = record(REC_MS, MC_TALK_MS ? 0 : 1, 0);
#if MC_TALK_MS
  if (!rc) {
    show("TALK LOUD", "PRESS MENU");
    if (menu()) rc = record(MC_TALK_MS, 1, 1);
    else rc = -6;
  }
#endif

#if MC_CABLE_OUT
  show("PLUG CABLE", "THEN MENU");
  if (!menu()) return -4;
#endif
  show("SENDING", "");
  p = mm_int(mm_put(t, "mk sum rc="), rc);
  p = mm_int(mm_put(p, " cue="), cue_rc);
  p = mm_int(mm_put(p, " mic="), mic_rc);
  p = mm_int(mm_put(p, " buffers="), (int32_t)b_all);
  p = mm_int(mm_put(p, " pts="), (int32_t)maxbuf);
  p = mm_int(mm_put(p, " taken="), (int32_t)taken);
  p = mm_int(mm_put(p, " ticks="), (int32_t)ticks_all);
  p = mm_int(mm_put(p, " fs="), (int32_t)(ticks_all >= 10u ? (taken + seg * MC_RATE / 2u) * 1000u / (ticks_all / 10u) : 0));
  p = mm_int(mm_put(p, " wins="), (int32_t)nwin);
  p = mm_int(mm_put(p, " raw="), (int32_t)raw_n);
  p = mm_int(mm_put(p, " pc7="), (int32_t)pc7_moved);
  api->say(t);
  for (u32 k = 0; k < NREG; k++) {
    p = mm_put(mm_put(t, "mk reg "), REGS[k].name);
    p = mm_hex(mm_put(p, " was "), was[k], 8);
    p = mm_hex(mm_put(p, " run "), run[k], 8);
    p = mm_hex(mm_put(p, " now "), R32(REGS[k].a), 8);
    api->say(t);
  }
  for (u32 k = 0; k < nwin; k++) {
    const win_t *w = &wins[k];
    p = mm_int(mm_put(t, "mk w "), (int32_t)(k * 250u));
    p = mm_int(mm_put(p, " "), w->gain);
    p = mm_int(mm_put(p, " "), w->n ? w->sum / (int32_t)w->n : 0);
    p = mm_int(mm_put(p, " "), w->lo);
    p = mm_int(mm_put(p, " "), w->hi);
    p = mm_int(mm_put(p, " "), (int32_t)(w->n ? w->mad / w->n : 0));
    p = mm_int(mm_put(p, " "), w->i1);
    p = mm_int(mm_put(p, " "), w->q1);
    p = mm_int(mm_put(p, " "), w->ir);
    p = mm_int(mm_put(p, " "), w->qr);
    p = mm_int(mm_put(p, " seg="), w->seg);
    p = mm_int(mm_put(p, " n="), w->n);
    p = mm_int(mm_put(p, " r64="), (int32_t)(w->r64n ? w->r64sum / w->r64n : 0));
    p = mm_int(mm_put(p, " r64max="), w->r64max);
    api->say(t);
    if (api->poll()) return -5;
  }
  for (u32 i = 0; i < raw_n; i += 40u) {
    p = mm_hex(mm_put(t, "mk r "), i, 5);
    *p++ = ' ';
    for (u32 k = i; k < i + 40u && k < raw_n; k++) p = mm_hex(p, (u16)raw[k], 4);
    *p = 0;
    api->say(t);
    if (api->poll()) return -5;
  }
  api->say("mk done");
  return rc ? rc : (int)taken;
}
