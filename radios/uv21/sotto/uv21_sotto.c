/* uv21_sotto: [S12] the UV-21 Pro's sotto 1200 receiver and player, built into the image
   (radios/uv21/Makefile links libsotto_uv21.a into the base; radios/uv21/base/sotto.c calls it). It runs like a RAM module, with the
   whole 12 KB arena while SURF is paused, through the same um_api_t, and returns to SURF.

     receive  the K6 voice pager's packets (radios/uv21/mod/sottorx_core.h, which the sottorx
              module checks on the radio) at its D/2400 rung, direct 2-FSK (build.sh's RXPHY):
              the BK4829 never syncs on the K6's default F/1800 FFSK. Profile XL, 0xA9 sotto
              1200 voice packets; send with `python -m modem.k6 tx ... --phy D --baud 2400`
     store    c/k6/sotto_pager.c (-DSP_LR, stream mode): each 6-byte slot in its place, lost
              ones concealed; the decoder's pool in the arena (SP_DEC_POOL)
     decode   the fixed-point sotto 1200 decoder, the codebook read from SPI flash at 0x1F0000
              (sp_flash_read in surf.rs maps the K6's 0x100000 there; radios/uv21/mod/cbspi.c
              wrote it once); bit for bit the K6's (tests/test_uv21_sotto.py)
     play     TMR1 CH4 PWM on PA11 (AF2) at 48 kHz, repetition 6, so its overflow DMA request
              (DMA1 channel 5, fixed) writes the next compare value at 8 kHz from a two-half ring;
              the stock firmware's voice-prompt path (TMR1, repetition 5, channel 5 to C4DT).
              The RF chip's audio is muted meanwhile (REG_47 base, the K6's AfOutState::Mute)
              and put back after; the speaker amplifier (PB2) stays as the port holds it, on

   It listens up to listen_s seconds for a message, then plays it as it streams in, and returns
   listen_s seconds after the last packet once playback is over. Lines (the serial console):
     so start hz=.. cb=r store=frames pool=bytes
     so pk n=N r=R seq=SSSS                    each packet, R sp_packet's result (-1 bad CRC ...)
     so play gain=G                            playback starts
     so end pk=N good=N frames=got/total played=N late=N
     so pcm=HHHHHHHH n=samples
   pcm= is the FNV-1a hash of the samples played (sp_pcm_hash): c/k6/pager_host_lr prints the
   same hash for the same packets, so a bench run checks playback without anyone listening.
   Returns the frames played, or a negative number (-1: no codebook in SPI flash, -2: no room).

   modules  (Jeff 2026-11-30: RAM modules over the air for speaker and mic tests, the cable out)
            the same listen takes a signed RAM module's chunks (c/common/mod_rx.h: the K6's 0xAB
            chunks, XL at D/2400, `python -m modem.uv21mod air`) into the store's place: a voice
            message playing stops, and its packets are ignored while the module comes in. Once
            the image is whole and checks (c/common/mod_core.h: magic U2M, the radio's key, a
            newer serial than any module this boot) the listen ends, and the port runs it from
            there as it runs one from the cable (umod.rs). A voice packet partway through drops
            the transfer (messages win, as on the K6). Lines:
     so mod r=R n=HAVE/COUNT                   each module chunk, R mod_rx's result
     so mod ok bytes=N serial=S                the image checks: the listen ends, it runs
     so mod bad r=R                            it doesn't (mod_core's MC_*), dropped
   SPDX-License-Identifier: MIT */
#include "../mod/sottorx_core.h"
#include "../../../c/k6/sotto_pager.h"
#include "../../../c/common/sp_cb.h"
#include "../../../c/common/mod_core.h"
#include "../../../c/common/mod_rx.h"
#include "loud.h"
#include "tts_cut.h"
#include "uv21_tts.h"

#define REG(a) (*(volatile uint32_t *)(a))
#define CRM_AHBEN REG(0x40021014u)
#define CRM_APB2EN REG(0x40021018u)
#define GPIOA_CFGR REG(0x48000000u)
#define GPIOA_MUXH REG(0x48000024u)
#define TMR1 0x40012C00u
#define T_CTRL1 REG(TMR1 + 0x00)
#define T_IDEN REG(TMR1 + 0x0C)
#define T_SWEVT REG(TMR1 + 0x14)
#define T_CM2 REG(TMR1 + 0x1C)
#define T_CCTRL REG(TMR1 + 0x20)
#define T_DIV REG(TMR1 + 0x28)
#define T_PR REG(TMR1 + 0x2C)
#define T_RPR REG(TMR1 + 0x30)
#define T_C4DT REG(TMR1 + 0x40)
#define T_BRK REG(TMR1 + 0x44)
#define DMA1 0x40020000u
#define D_CLR REG(DMA1 + 0x04)
#define D5_CTRL REG(DMA1 + 0x58)
#define D5_DTCNT REG(DMA1 + 0x5C)
#define D5_PADDR REG(DMA1 + 0x60)
#define D5_MADDR REG(DMA1 + 0x64)

#define SCLK 120000000u
#define TOP (SCLK / 48000u)              /* 2500: 48 kHz carrier, the K6's */
#define HALF SP_FRAME_SAMPLES            /* 160 samples, 20 ms */
#define STORE 6144u                      /* 992 slots, 39.7 s of sotto 1200 (stream mode rings it) */
#define UV21_MOD_MAGIC "U2M"              /* umod.rs MAGIC: the UV-21's module table, ABI 2 */
#define UV21_MOD_LEVEL 1                 /* umod.rs LEVEL */
#define UV21_MOD_RAM_MIN 256u            /* umod.rs: a module gets at least this much RAM above it */
#define REG_AF_OUT 0x47
#define AF_MUTE 0x6040u

/* the last run's summary, for the port's alive line (uv21_sotto_last): with the cable out (as
   the speaker check is made) the "so" lines go nowhere,
   so the port repeats this one after the cable is back */
static struct {
  uint32_t runs, pk, good, frames, total, played, late, pcm, n;
} last;

/* a module that came over the air and checks (mod_core's MC_READY): where in the arena, how long.
   umod.rs reads it once uv21_sotto has returned (uv21_sotto_module) and runs it */
static mr_t mrx;
static uint32_t mod_off, mod_len;

/* 1 and where the checked module is (offset into the arena, image bytes), once, after uv21_sotto */
int uv21_sotto_module(uint32_t *off, uint32_t *len) {
  if (!mod_len) return 0;
  *off = mod_off, *len = mod_len;
  mod_len = 0;
  return 1;
}

/* "so last ..." into out (at least 64 bytes); 0 if the receiver hasn't run since boot */
int uv21_sotto_last(char *out) {
  if (!last.runs) return 0;
  char *p = um_put(out, "so last pk=");
  p = um_int(p, (int32_t)last.pk);
  p = um_int(um_put(p, " g="), (int32_t)last.good);
  p = um_int(um_put(p, " f="), (int32_t)last.frames);
  p = um_int(um_put(p, "/"), (int32_t)last.total);
  p = um_int(um_put(p, " late="), (int32_t)last.late);
  um_hex(um_put(p, " pcm="), last.pcm, 8);
  return 1;
}

static void say2(const um_api_t *api, const char *a, int32_t x, const char *b, int32_t y) {
  char t[64];
  char *p = um_put(t, a);
  p = um_int(p, x);
  p = um_put(p, b);
  um_int(p, y);
  api->say(t);
}

static void pwm_start(uint16_t *ring) {
  CRM_AHBEN |= 1u << 0;                  /* DMA1 */
  CRM_APB2EN |= 1u << 11;                /* TMR1 */
  T_CTRL1 = 0;
  D5_CTRL = 0;
  D_CLR = 0xFu << 16;                    /* channel 5's flags */
  D5_PADDR = TMR1 + 0x40;                /* C4DT */
  D5_MADDR = (uint32_t)ring;
  D5_DTCNT = 2 * HALF;
  /* priority high, 16-bit both sides, memory increments, circular, memory to peripheral */
  D5_CTRL = (2u << 12) | (1u << 10) | (1u << 8) | (1u << 7) | (1u << 5) | (1u << 4);
  T_DIV = 0;
  T_PR = TOP - 1;
  T_RPR = 5;                             /* an overflow event every 6 periods: 8 kHz */
  T_C4DT = TOP / 2;
  T_CM2 = (T_CM2 & ~0xFF00u) | (6u << 12) | (1u << 11);   /* CH4: PWM mode A, preload */
  T_CCTRL |= 1u << 12;                   /* C4EN */
  T_BRK |= 1u << 15;                     /* OEN */
  T_SWEVT = 1;
  T_IDEN |= 1u << 8;                     /* OVFDEN: the overflow's DMA request */
  D5_CTRL |= 1u;                         /* CHEN */
  GPIOA_MUXH = (GPIOA_MUXH & ~(0xFu << 12)) | (2u << 12); /* PA11 AF2: TMR1_CH4 */
  GPIOA_CFGR = (GPIOA_CFGR & ~(3u << 22)) | (2u << 22);
  T_CTRL1 = (1u << 7) | 1u;              /* PRBEN, TMREN */
}

static void pwm_stop(uint32_t cfgr0, uint32_t muxh0) {
  T_CTRL1 = 0;
  T_IDEN &= ~(1u << 8);
  D5_CTRL = 0;
  T_CCTRL &= ~(1u << 12);
  GPIOA_CFGR = (GPIOA_CFGR & ~(3u << 22)) | (cfgr0 & (3u << 22));
  GPIOA_MUXH = (GPIOA_MUXH & ~(0xFu << 12)) | (muxh0 & (0xFu << 12));
}

/* sp_play_pwm with the compressor (loud.h) between the decoder and the compare values */
static int32_t loud_env;
static int play(uint16_t *out, int gain_q8) {
  int16_t *pcm = (int16_t *)out;         /* decoded in place, as sp_play_pwm does */
  int r = sp_play_frame(pcm);
  for (int i = 0; i < HALF && r; i++) {
    int32_t y = r == 1 ? loud((pcm[i] * gain_q8) >> 8, &loud_env) : 0;   /* (SP_PLAY_WAIT: silence) */
    out[i] = (uint16_t)((int32_t)(TOP / 2) + ((y * (int32_t)(TOP / 2)) >> 15));
  }
  return r;
}

/* the half the DMA is in now (0 or 1) */
static int pwm_half(void) { return (2 * HALF - D5_DTCNT) >= HALF; }

/* hook: the port's housekeeping, about every 20 ms (the power switch, the keys, the backlight, the
   screen): state 0 waiting, 1 receiving, 2 playing, 3 played (good, total packets so far, the hash
   once played); nonzero leaves. listen_s 0: no timeout, it stays until the hook says to leave */
int uv21_sotto(const um_api_t *api, uint8_t *ram, uint32_t ram_len, uint32_t hz, uint32_t listen_s,
               int (*hook)(int state, uint32_t good, uint32_t pk, uint32_t pcm, uint32_t late)) {
  srx_t *rx = (srx_t *)ram;
  uint32_t at = (sizeof(srx_t) + 7u) & ~7u;
  uint8_t *store = ram + at;
  uint8_t *pool = store + STORE;
  uint32_t need = sp_dec_need();
  uint16_t *ring = (uint16_t *)(pool + ((need + 7u) & ~7u));
  if ((uint8_t *)(ring + 2 * HALF) > ram + ram_len) return -2;

  int cb = sp_cb_setup();
  sp_dec_pool(pool, need);
  int nmax = sp_init(store, STORE);
  char t[96];
  char *p = um_put(t, "so start hz=");
  p = um_int(p, (int32_t)hz);
  p = um_int(um_put(p, " cb="), cb);
  p = um_int(um_put(p, " store="), nmax);
  um_int(um_put(p, " pool="), (int32_t)need);
  api->say(t);
  if (cb <= 0 || !sp_cb_ready()) return -1;

  uint16_t af0 = api->fd_read(REG_AF_OUT);
  api->fd_write(REG_AF_OUT, AF_MUTE);
  uint32_t cfgr0 = GPIOA_CFGR, muxh0 = GPIOA_MUXH;
  srx_arm(api, rx, hz);
  mr_reset(&mrx);
  mod_len = 0;
  /* a module goes where the store, the pool and the ring are, with room above it for its RAM */
  uint32_t mcap = ram_len - at > UV21_MOD_RAM_MIN ? ram_len - at - UV21_MOD_RAM_MIN : 0;

  uint32_t pk = 0, good = 0, played = 0, late = 0, now = api->ms();
  uint32_t t_last = now, t_quiet_end = now + listen_s * 1000u, t_hook = now;
  int playing = 0, ended = 0, fill = 0, done = 0, gain = 256, played_msg = 0;
  for (;;) {
    now = api->ms();
    if (srx_poll(api, rx)) {
      int m = rx->got >= SR_LEN ? mr_packet(&mrx, rx->raw, SR_LEN, store, mcap) : MR_NOT_MINE;
      if (m != MR_NOT_MINE) {
        if (playing) pwm_stop(cfgr0, muxh0);
        playing = 0, played_msg = 0, good = 0;
        char *q = um_int(um_put(t, "so mod r="), m);
        q = um_int(um_put(q, " n="), mrx.have);
        um_int(um_put(q, "/"), mrx.count);
        api->say(t);
        t_quiet_end = now + listen_s * 1000u;
        if (m == MR_DONE) {
          int c = mc_check(store, mrx.bytes, UV21_MOD_MAGIC, UV21_MOD_LEVEL);
          if (c == MC_READY) {
            mod_off = (uint32_t)(store - ram);
            mod_len = MC_HDR + (store[4] | store[5] << 8) + MC_TAG;
            say2(api, "so mod ok bytes=", (int32_t)mod_len, " serial=", (int32_t)mc_serial());
            break;
          }
          say2(api, "so mod bad r=", c, "", 0);
          mr_reset(&mrx);
          sp_dec_pool(pool, need);       /* the chunks wrote over the receiver's store: afresh */
          sp_init(store, STORE);
        }
        continue;
      }
      if (mrx.active) {                  /* a voice packet partway through a module: messages win */
        mr_reset(&mrx);
        sp_dec_pool(pool, need);
        sp_init(store, STORE);
        api->say("so mod dropped: a voice packet came");
      }
      int r = rx->got >= SR_LEN ? sp_packet(rx->raw, SR_LEN) : SP_BAD_LENGTH;
      pk++;
      good += r >= 0;
      const uint8_t *d = sp_last_packet();
      char *q = um_put(t, "so pk n=");
      q = um_int(q, (int32_t)pk);
      q = um_int(um_put(q, " r="), r);
      um_hex(um_put(q, " seq="), (uint32_t)d[2] << 8 | d[3], 4);
      api->say(t);
      if (r >= 0) t_last = now, ended = 0, t_quiet_end = now + listen_s * 1000u;
      if (r == SP_NEW) {                 /* a new message: the store dropped the old one */
        if (playing) pwm_stop(cfgr0, muxh0);
        playing = 0, played_msg = 0;
      }
    }
    if (!ended && good && now - t_last > SP_GAP_MS) {
      sp_stream_end();                   /* the sender stopped: play what came */
      ended = 1;
    }
    if (!playing && !played_msg && good && (sp_stream_ready() || ended)) {
      for (int i = 0; i < 2 * HALF; i++) ring[i] = TOP / 2;   /* a half no frame fills is silence */
      sp_play_start();
      gain = sp_auto_gain_q8();
      loud_env = 0;
      int a = play(ring, gain);
      int b = a ? play(ring + HALF, gain) : 0;
      played += (a == 1) + (b == 1);
      pwm_start(ring);
      playing = 1, played_msg = 1, fill = 0, done = !b;
      say2(api, "so play gain=", gain, " frames=", (int32_t)played);
    } else if (playing && pwm_half() != fill) {
      /* the DMA has moved into the other half: the one it left is free */
      {
        if (done) {
          for (int i = 0; i < HALF; i++) ring[fill * HALF + i] = TOP / 2;
          if (++done > 2) {              /* both halves silent: the message is over */
            pwm_stop(cfgr0, muxh0);
            playing = 0;
            t_quiet_end = now + listen_s * 1000u;
          }
        } else {
          int r = play(ring + fill * HALF, gain);
          if (pwm_half() == fill) late++;  /* the DMA came back before the decode ended */
          if (r == 0) {                  /* the message is over: this half silent too */
            for (int i = 0; i < HALF; i++) ring[fill * HALF + i] = TOP / 2;
            done = 1;
          } else {
            played += r == 1;
          }
        }
        fill ^= 1;
      }
    }
    if (now - t_hook >= 20u) {
      t_hook = now;
      int state = playing ? 2 : played_msg ? 3 : good ? 1 : 0;
      unsigned hn = 0;
      if (hook(state, good, pk, state == 3 ? sp_pcm_hash(&hn) : 0, late)) break;
    }
    /* nothing came, or the message has played and nothing more came for listen_s */
    if (listen_s && !playing && (int32_t)(now - t_quiet_end) > 0 && (!good || played_msg)) break;
    api->delay_us(300);
  }
  if (playing) pwm_stop(cfgr0, muxh0);
  srx_off(api);
  api->fd_write(REG_AF_OUT, af0);

  sp_status_t st;
  sp_status(&st);
  unsigned n = 0;
  uint32_t h = sp_pcm_hash(&n);
  p = um_put(t, "so end pk=");
  p = um_int(p, (int32_t)pk);
  p = um_int(um_put(p, " good="), (int32_t)good);
  p = um_int(um_put(p, " frames="), st.frames_got);
  p = um_int(um_put(p, "/"), st.total);
  p = um_int(um_put(p, " played="), (int32_t)played);
  um_int(um_put(p, " late="), (int32_t)late);
  api->say(t);
  last.runs++, last.pk = pk, last.good = good, last.frames = st.frames_got, last.total = st.total;
  last.played = played, last.late = late, last.pcm = h, last.n = n;
  /* its own line: the console takes 64 characters a line (job s12flash1 lost the hash's tail) */
  p = um_hex(um_put(t, "so pcm="), h, 8);
  um_int(um_put(p, " n="), (int32_t)n);
  api->say(t);
  return (int)played;
}

/* ---- Sotto-Micro speaking (uv21_tts.c) through the same PWM path ---- */

/* ids spoken from the arena; hook as above (state 2 while it speaks), nonzero stops it. The
   frames spoken, or < 0 from uv21_tts_start. Lines: "tt start frames=N", "tt end played=N
   late=N", "tt pcm=HASH n=SAMPLES" (the host's stts_cli build gives the same hash) */
int uv21_say(const um_api_t *api, uint8_t *ram, uint32_t ram_len, const uint8_t *ids, int n,
             int (*hook)(int state, uint32_t good, uint32_t pk, uint32_t pcm, uint32_t late)) {
  uint32_t ring_at = (ram_len - 4u * HALF) & ~7u;     /* the PWM ring at the top of the arena */
  uint16_t *ring = (uint16_t *)(ram + ring_at);
  char t[64];
  int frames = uv21_tts_start(ram, ring_at, ids, n);
  say2(api, "tt start frames=", frames, " ids=", n);
  if (frames <= 0) {
    if (frames == 0) uv21_tts_end(ram);
    return frames;
  }
  uint16_t af0 = api->fd_read(REG_AF_OUT);
  api->fd_write(REG_AF_OUT, AF_MUTE);                 /* the receiver quiet while it speaks */
  uint32_t cfgr0 = GPIOA_CFGR, muxh0 = GPIOA_MUXH;
  tts_cut_t tc = {0, 0, 0, 0, 0};       /* the 300 Hz cut and 18 dB compressor Jeff picked */
  int played = 0, late = 0, done = 0, fill = 0;
  /* both halves filled before the DMA starts, then each half as the DMA leaves it */
  for (int h = 0; h < 2; h++) {
    int16_t *pcm = (int16_t *)(ring + h * HALF);
    int r = !done && uv21_tts_frame(ram, pcm);
    for (int i = 0; i < HALF; i++) {
      int32_t y = r ? tts_cut(&tc, pcm[i]) : 0;
      ring[h * HALF + i] = (uint16_t)((int32_t)(TOP / 2) + ((y * (int32_t)(TOP / 2)) >> 15));
    }
    played += r, done = !r;
  }
  pwm_start(ring);
  uint32_t t_hook = api->ms();
  int quiet = 0;
  while (quiet < 2) {
    if (pwm_half() != fill) {
      int16_t *pcm = (int16_t *)(ring + fill * HALF);
      int r = !done && uv21_tts_frame(ram, pcm);
      if (pwm_half() == fill) late++;
      for (int i = 0; i < HALF; i++) {
        int32_t y = r ? tts_cut(&tc, pcm[i]) : 0;
        ring[fill * HALF + i] = (uint16_t)((int32_t)(TOP / 2) + ((y * (int32_t)(TOP / 2)) >> 15));
      }
      played += r;
      if (!r) done = 1, quiet++;
      fill ^= 1;
    }
    uint32_t now = api->ms();
    if (now - t_hook >= 20u) {
      t_hook = now;
      if (hook(2, (uint32_t)played, (uint32_t)frames, 0, (uint32_t)late)) break;
    }
  }
  pwm_stop(cfgr0, muxh0);
  api->fd_write(REG_AF_OUT, af0);
  say2(api, "tt end played=", played, " late=", late);
  char *p = um_hex(um_put(t, "tt pcm="), uv21_tts_hash(ram), 8);
  um_int(um_put(p, " n="), played * HALF);
  api->say(t);
  uv21_tts_end(ram);                                   /* the pool free for the next */
  return played;
}

