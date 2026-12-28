/* pluto_sotto: hears SOTTO TRX (the K6's c/k6/mod/sottotrx.c) and the UV-5R Mini's hssotto on one
 * channel and decodes the voice, on the Pluto's own ARM. Receive only.
 *
 *   iio_readdev -b 131072 cf-ad9361-lpc voltage0 voltage1 | pluto_sotto LO_HZ RATE HZ [SAMPLES]
 *
 * stdin: int16 I,Q pairs at RATE (the AD9361's 12 bits, full scale 2048), centred on LO_HZ.
 * SAMPLES: stop after that many (0 or none: at the end of the input).
 *
 * What it hears (minilink.h has the packet): plain 2-FSK at 2400 baud, the sync 07 6B 3E 36, 64
 * bytes PN9-whitened with a CRC-16, 'S' data packets of up to 6 (ML_DATA) or 9 (ML_WIDE) sotto 1200
 * superframes of 40 ms, each sent once or more. A talk's superframes are put in order, the ones
 * that never came are concealed by the decoder, and the talk is decoded once it is over: when no
 * packet has come for the module's own times (ST_RX_END_SHORT_MS after a packet that was not full,
 * ST_RX_END_LONG_MS after a full one), and after a full one only once the carrier has gone too, so
 * a talk with a few packets lost in a row stays one talk.
 *
 * stdout: records, each a tag byte, the length (u32, little-endian) and that many bytes:
 *   'L' JSON, once a second: the channel's level (dBFS), its floor, the input's peak and how many
 *       samples were at the converter's limit
 *   'P' JSON, a packet: good or not, what is in it, level, carrier error, deviation; of a bad one
 *       its 64 bytes as they came (air)
 *   'O' JSON, a talk that has ended; then its 'S' (the superframes, 6 bytes each) and its
 *       'W' (a WAV, 8 kHz mono 16-bit)
 *   'E' JSON, the end: totals, and whether it kept up
 *
 * The signal's way: mix to 0 Hz and a 63-tap FIR to 160 kS/s, a 63-tap FIR to 32 kS/s (tools/
 * pluto_chan's stages, one channel, opened to +-10 kHz), a mix by the carrier's measured error, the
 * channel filter (+-6 kHz), the discriminator, a low-pass, the search for the sync, the slicer.
 *
 * It cannot transmit: before it reads a sample it gives up root and the right to open any file or
 * device (lock_down below), and has nothing but the pipes it was started with. The program that
 * reads the radio is the Pluto's own iio_readdev, which only receives.
 *
 * Build: build.sh (static for the Pluto: its glibc is older than the build box's).
 * SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <errno.h>
#include <grp.h>
#include <math.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include "../../c/k6/mod/minilink.h"
#include "../../sotto/c/sotto.h"

#define FSA 160000                 /* after stage A */
#define FS1 32000                  /* after stage B: the modem's rate */
#define LA 63                      /* taps */
#define LB 63
#define LCH 47
#define LSY 27
#define BLK 16384                  /* samples of input at a time */
#define MAXP 4800                  /* the longest LO table */
#define HOP 320                    /* 10 ms at FS1: the level and the carrier's error */
#define AFC_MAX 5000.0f            /* Hz */
#define SPS ((float)FS1 / ML_BAUD)
#define NSYNC 40                   /* the known bits: a byte of preamble and the sync */
#define NBITS (8 * ML_LEN)
#define NPRE 32                    /* bits of preamble looked at ahead of those, for a packet that fails its check */
#define SYNC_MIN 0.65f             /* the correlation that counts as a sync */
#define YN 65536                   /* the demodulated signal's ring (2 s) */
#define TALK_MAX 1500u             /* superframes: 60 s */
#define END_SHORT_MS 1200          /* sottotrx.c ST_RX_END_SHORT_MS, ST_RX_END_LONG_MS */
#define END_LONG_MS 2600
#define END_MOST_MS 15000          /* a talk ends after this without a packet, carrier or not */
#define AIR_TAG 'S'
#define UP_DB 6.0f                 /* this much over the floor: a carrier */

/* ---- no way to a transmitter ----
 * The hard limit of 3 open files (stdin, stdout, stderr) makes every open, socket and pipe fail
 * from here on, and as nobody the limit cannot be raised again, nor a root-only file written. */
static void lock_down(void)
{
    struct rlimit no = {3, 3};
    if (setrlimit(RLIMIT_NOFILE, &no)) {
        perror("pluto_sotto: setrlimit");
        exit(3);
    }
    if (geteuid() == 0 && (setgroups(0, NULL) || setgid(65534) || setuid(65534))) {
        perror("pluto_sotto: giving up root");
        exit(3);
    }
    if (geteuid() == 0 || prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0)) {
        fprintf(stderr, "pluto_sotto: still has its rights, stopping\n");
        exit(3);
    }
}

/* ---- records ---- */
static void put(char tag, const void *p, uint32_t n)
{
    uint8_t h[5] = {(uint8_t)tag, (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24)};
    if (fwrite(h, 1, 5, stdout) != 5 || (n && fwrite(p, 1, n, stdout) != n) || fflush(stdout)) {
        fprintf(stderr, "pluto_sotto: nobody reads the output any more\n");
        exit(1);
    }
}

#define PUT_JSON(tag, ...) do { \
        char j_[512]; \
        int n_ = snprintf(j_, sizeof j_, __VA_ARGS__); \
        put(tag, j_, (uint32_t)n_); \
    } while (0)

/* ---- filters ---- */
static double sinc(double x) { return x == 0 ? 1.0 : sin(M_PI * x) / (M_PI * x); }

/* windowed-sinc low-pass, cutoff fc (Hz) at fs, DC gain 1 (Hamming, as scipy firwin) */
static void firwin(float *h, int n, double fc, double fs)
{
    double s = 0, w[128];
    for (int k = 0; k < n; k++) {
        w[k] = sinc(2 * fc / fs * (k - (n - 1) / 2.0)) * (0.54 - 0.46 * cos(2 * M_PI * k / (n - 1)));
        s += w[k];
    }
    for (int k = 0; k < n; k++)
        h[k] = (float)(w[k] / s);
}

/* a decimating FIR over a complex stream: push samples at r[n], i[n], then take what is whole */
typedef struct {
    float h[LA], *r, *i;
    int taps, dec, n, p;
} fir_t;

static void fir_init(fir_t *f, int taps, int dec, double fc, double fs, int room)
{
    f->taps = taps; f->dec = dec; f->p = 0;
    firwin(f->h, taps, fc, fs);
    f->r = calloc(taps + room, sizeof(float)); f->i = calloc(taps + room, sizeof(float));
    f->n = taps - 1;                             /* zero history */
}

static int fir_take(fir_t *restrict f, float *restrict or_, float *restrict oi)
{
    int m = 0;
    const float *restrict h = f->h;
    const int taps = f->taps;
    while (f->p + taps <= f->n) {
        const float *restrict r = f->r + f->p, *restrict i = f->i + f->p;
        float sr = 0, si = 0;
        for (int k = 0; k < taps; k++) {
            sr += h[k] * r[k];
            si += h[k] * i[k];
        }
        or_[m] = sr; oi[m] = si; m++;
        f->p += f->dec;
    }
    int keep = f->n - f->p;
    memmove(f->r, f->r + f->p, keep * sizeof(float));
    memmove(f->i, f->i + f->p, keep * sizeof(float));
    f->n = keep; f->p = 0;
    return m;
}

/* ---- state ---- */
static fir_t fa, fb, fc;
static float *lor, *loi;                         /* the LO: one period */
static int lop, lok;
static float lo_rest;                            /* what the table leaves of the offset, Hz (under 500) */
static float nco_ph, afc_hz, afc_was;            /* the carrier's error, turned out before fc; the last hop's */
static float acr, aci, hop_p;                    /* the hop's lag-1 correlation and power */
static float av_r, av_i, last_r, last_i;
static float dr = 1, di;                         /* the discriminator's last sample */
static float hsy[LSY], ybuf[LSY];
static int yb_k;
static float y[YN], lv[YN / HOP + 1];            /* the modem's signal (Hz), and the level a hop (dBFS) */
static int64_t n_y, scan;                         /* samples made; the next sync position to try */
static float ref[NSYNC], ref_nn;                 /* the known bits as +-1, mean off; their energy */
static uint32_t ref_at[NSYNC];                   /* and where their middles are, in samples from the first's */
static uint8_t ref_bit[NSYNC];
static float level = -120, floor_db = 1e9f;
static int64_t n_good, n_bad, n_copy, n_other, n_talks;

static struct {
    uint8_t sf[TALK_MAX * SOTTO_BYTES_PER_FRAME], got[TALK_MAX];
    uint32_t n;                                  /* superframes, the last one heard + 1 (0: no talk) */
    uint32_t good, bad, copies, last_n;
    int64_t t0, t_last;                          /* samples at FS1 */
    double level, over, ferr, dev;               /* sums over the good packets */
    char call[6];
} tk;

static double secs(int64_t n) { return (double)n / FS1; }

/* ---- a talk ---- */
static void le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static uint32_t voice(short *pcm)                /* the talk's superframes -> samples */
{
    struct sotto_lr_dec *d = sotto_lr_dec_create();
    short x[SOTTO_LR_SAMPLES_PER_FRAME];
    uint32_t k = 0, n = 0;
    if (!d)
        return 0;
    for (; k < tk.n + SOTTO_LR_DEC_DELAY; k++) {
        if (k < tk.n)
            sotto_lr_decode(d, tk.sf + k * SOTTO_BYTES_PER_FRAME, tk.got[k], x);
        else if (!sotto_lr_dec_flush(d, x))
            break;
        if (k >= SOTTO_LR_DEC_DELAY) {           /* the decoder's delay off the front */
            memcpy(pcm + n, x, sizeof x);
            n += SOTTO_LR_SAMPLES_PER_FRAME;
        }
    }
    sotto_lr_dec_destroy(d);
    return n;
}

static void talk_end(void)
{
    if (!tk.n)
        return;
    uint32_t have = 0;
    for (uint32_t k = 0; k < tk.n; k++)
        have += tk.got[k];
    uint8_t *wav = malloc(44 + tk.n * SOTTO_LR_SAMPLES_PER_FRAME * sizeof(short));
    uint32_t bytes = wav ? 2 * voice((short *)(void *)(wav + 44)) : 0;
    double g = tk.good;
    n_talks++;
    PUT_JSON('O', "{\"t\":%.3f,\"t_end\":%.3f,\"call\":\"%s\",\"superframes\":%u,\"heard\":%u,\"voice_s\":%.2f,"
             "\"packets_good\":%u,\"packets_bad\":%u,\"copies\":%u,\"level_dbfs\":%.1f,\"over_floor_db\":%.1f,"
             "\"carrier_hz\":%.0f,\"deviation_hz\":%.0f}", secs(tk.t0), secs(tk.t_last), tk.call, tk.n, have,
             tk.n * 0.04, tk.good, tk.bad, tk.copies, tk.level / g, tk.over / g, tk.ferr / g, tk.dev / g);
    put('S', tk.sf, tk.n * SOTTO_BYTES_PER_FRAME);
    if (bytes) {
        static const uint8_t head[44] = "RIFF\0\0\0\0WAVEfmt \20\0\0\0\1\0\1\0\100\037\0\0\200\076\0\0\2\0\20\0data";
        memcpy(wav, head, 44);
        le32(wav + 4, 36 + bytes);
        le32(wav + 40, bytes);
        put('W', wav, 44 + bytes);
    }
    free(wav);
    memset(&tk, 0, sizeof tk);
}

/* a good packet's superframes into the talk, as sottotrx.c's rx_packet. -> 1: something new in it */
static int talk_packet(const uint8_t *p, int64_t at)
{
    uint32_t first = p[5] | (uint32_t)p[6] << 8, n = p[7], fresh = 0;
    const uint8_t *s = p + 8;
    for (uint32_t k = 0; k < n && tk.n; k++)     /* another superframe where one has been heard: a new talk */
        if (first + k < TALK_MAX && tk.got[first + k]
            && memcmp(tk.sf + (first + k) * SOTTO_BYTES_PER_FRAME, s + k * SOTTO_BYTES_PER_FRAME, SOTTO_BYTES_PER_FRAME))
            talk_end();
    if (!tk.n)
        tk.t0 = at;
    if (p[1] == ML_DATA && !tk.call[0])
        for (int k = 0; k < 5; k++)              /* a call sign, or nothing that could upset a reader */
            tk.call[k] = (p[46 + k] >= 'A' && p[46 + k] <= 'Z') || (p[46 + k] >= '0' && p[46 + k] <= '9') ? (char)p[46 + k] : '?';
    for (uint32_t k = 0; k < n && first + k < TALK_MAX; k++) {
        if (tk.got[first + k])
            continue;
        memcpy(tk.sf + (first + k) * SOTTO_BYTES_PER_FRAME, s + k * SOTTO_BYTES_PER_FRAME, SOTTO_BYTES_PER_FRAME);
        tk.got[first + k] = 1;
        fresh = 1;
        if (first + k + 1 > tk.n)
            tk.n = first + k + 1;
    }
    tk.last_n = n;
    tk.t_last = at;
    return (int)fresh;
}

static void talk_clock(void)
{
    if (!tk.n)
        return;
    int64_t ms = (n_y - tk.t_last) * 1000 / FS1;
    if (ms >= END_MOST_MS || (tk.last_n < 6 && ms >= END_SHORT_MS)
        || (ms >= END_LONG_MS && level < floor_db + UP_DB))
        talk_end();
}

/* ---- the modem ---- */
static float y_at(double t)                      /* the signal at a sample's fraction */
{
    int64_t k = (int64_t)t;
    float f = (float)(t - (double)k);
    return y[(uint32_t)k % YN] * (1 - f) + y[(uint32_t)(k + 1) % YN] * f;
}

/* the correlation of the known bits with the signal, the first one's middle at sample at */
static float sync_corr(int64_t at)
{
    float v[NSYNC], m = 0, e = 0, c = 0;
    for (int k = 0; k < NSYNC; k++) {
        v[k] = y[((uint32_t)at + ref_at[k]) % YN];
        m += v[k];
    }
    m /= NSYNC;
    for (int k = 0; k < NSYNC; k++) {
        e += (v[k] - m) * (v[k] - m);
        c += v[k] * ref[k];
    }
    return e > 0 ? c / sqrtf(e * ref_nn) : 0;
}

/* a packet behind the sync whose first known bit is at t. -> 1: good */
static int packet_at(double t, float c)
{
    float hi = 0, lo = 0;
    int nh = 0;
    for (int k = 0; k < NSYNC; k++) {            /* the two levels, from the known bits */
        float v = y_at(t + k * SPS);
        if (ref_bit[k] == (c > 0)) hi += v, nh++; else lo += v;
    }
    hi /= nh; lo /= NSYNC - nh;
    int wrong = 0;
    for (int k = 1; k <= NPRE; k++)              /* the preamble ahead of it: 0 1 0 1 back from the first bit */
        wrong += (y_at(t - k * (double)SPS) > 0.5f * (hi + lo)) != ((k & 1) == (c > 0));
    uint8_t air[ML_LEN] = {0}, p[ML_LEN];
    float s1 = 0, s0 = 0, v1 = 0;                /* bits between two like them: the whole deviation */
    int n1 = 0, n0 = 0, run = 0, was = -1;
    for (int k = 0; k < NBITS; k++) {            /* they follow the signal, slowly */
        float v = y_at(t + (NSYNC + k) * (double)SPS);
        const int bit = v > 0.5f * (hi + lo);
        run = bit == was ? run + 1 : 1;
        if (run >= 3) {
            if (bit) s1 += v1, n1++; else s0 += v1, n0++;
        }
        was = bit; v1 = v;
        if (bit) {
            air[k >> 3] |= (uint8_t)(0x80 >> (k & 7));
            hi += 0.1f * (v - hi);
        } else {
            lo += 0.1f * (v - lo);
        }
    }
    const int64_t at = (int64_t)t, h0 = at / HOP, h1 = (int64_t)(t + (NSYNC + NBITS) * SPS) / HOP;
    float pw = 0;
    for (int64_t h = h0; h < h1; h++)
        pw += powf(10, lv[h % (YN / HOP)] / 10);
    const float lvl = 10 * log10f(pw / (float)(h1 - h0) + 1e-20f), over = lvl - floor_db;
    if (n1 && n0) hi = s1 / n1, lo = s0 / n0;
    const float ferr = 0.5f * (hi + lo), dev = 0.5f * (hi - lo);
    const int way = ml_open(air, p);
    if (!way) {
        if (over < UP_DB || wrong > NPRE / 4)    /* noise, a voice or Morse that looked like a sync */
            return 0;
        n_bad++;
        tk.bad += tk.n > 0;
        char hex[2 * ML_LEN + 1];
        for (int k = 0; k < ML_LEN; k++)
            snprintf(hex + 2 * k, 3, "%02x", air[k]);
        PUT_JSON('P', "{\"t\":%.3f,\"good\":0,\"level_dbfs\":%.1f,\"over_floor_db\":%.1f,\"carrier_hz\":%.0f,"
                 "\"deviation_hz\":%.0f,\"air\":\"%s\"}", secs(at), lvl, over, ferr, dev, hex);
        return 0;
    }
    const int is_voice = (p[1] == ML_DATA || p[1] == ML_WIDE) && p[3] >= 4 && p[4] == AIR_TAG && p[7]
                         && 4 + p[7] * SOTTO_BYTES_PER_FRAME <= p[3] && (p[5] | p[6] << 8) < (int)TALK_MAX;
    int fresh = 0;
    n_good++;
    if (is_voice) {
        fresh = talk_packet(p, at);
        tk.good++;
        tk.copies += !fresh;
        n_copy += !fresh;
        tk.level += lvl; tk.over += over; tk.ferr += ferr; tk.dev += dev;
    } else {
        n_other++;
    }
    PUT_JSON('P', "{\"t\":%.3f,\"good\":1,\"type\":%d,\"seq\":%d,\"voice\":%d,\"first\":%d,\"n\":%d,\"copy\":%d,"
             "\"way\":%d,\"level_dbfs\":%.1f,\"over_floor_db\":%.1f,\"carrier_hz\":%.0f,\"deviation_hz\":%.0f}",
             secs(at), p[1], p[2], is_voice, is_voice ? p[5] | p[6] << 8 : 0, is_voice ? p[7] : 0, is_voice && !fresh,
             way, lvl, over, ferr, dev);
    return 1;
}

static void search(void)
{
    const int64_t whole = (int64_t)((NSYNC + NBITS + 3) * SPS), look = (int64_t)(2 * SPS);
    if (scan < (int64_t)((NPRE + 1) * SPS))
        scan = (int64_t)((NPRE + 1) * SPS);
    for (; scan + look + whole < n_y; scan++) {
        float c = sync_corr(scan);
        if (fabsf(c) < SYNC_MIN)
            continue;
        int64_t best = scan;                     /* the top of it, within two bits */
        for (int64_t s = scan + 1; s <= scan + look; s++) {
            float d = sync_corr(s);
            if (fabsf(d) > fabsf(c)) c = d, best = s;
        }
        float a = fabsf(sync_corr(best > 0 ? best - 1 : 0)), b = fabsf(c), d = fabsf(sync_corr(best + 1));
        float q = a - 2 * b + d, fr = q < 0 ? 0.5f * (a - d) / q : 0;
        if (packet_at((double)best + fr, c))
            scan = best + (int64_t)((NSYNC + NBITS - 1) * SPS);
        else                                     /* the real one may begin inside a false one */
            scan = best + (int64_t)SPS;
    }
}

static void hop_end(void)
{
    level = 10 * log10f(hop_p / HOP + 1e-20f);
    lv[(n_y / HOP - 1) % (YN / HOP)] = level;
    if (n_y > FS1 / 10)                          /* the floor: down at once, up slowly, under a carrier hardly */
        floor_db = fminf(level, floor_db + (level < floor_db + UP_DB ? 0.002f : 0.0002f));
    av_r += 0.1f * (acr - av_r);                 /* the carrier's error: the mean over 100 ms or so */
    av_i += 0.1f * (aci - av_i);
    afc_hz = atan2f(av_i, av_r) * (FS1 / (2 * (float)M_PI));
    afc_hz = afc_hz > AFC_MAX ? AFC_MAX : afc_hz < -AFC_MAX ? -AFC_MAX : afc_hz;
    hop_p = acr = aci = 0;
}

static void modem(const float *r, const float *i, int n)
{
    static float cr[HOP], ci[HOP];
    while (n > 0) {
        int run = HOP - (int)(n_y % HOP);        /* to the hop's end: one frequency for the mix */
        if (run > n)
            run = n;
        for (int k = 0; k < run; k++) {          /* the carrier's error, turned out */
            const float sr = r[k], si = i[k], a = -2 * (float)M_PI * nco_ph, co = cosf(a), sn = sinf(a);
            fc.r[fc.n + k] = sr * co - si * sn;
            fc.i[fc.n + k] = sr * sn + si * co;
            acr += sr * last_r + si * last_i;
            aci += si * last_r - sr * last_i;
            last_r = sr; last_i = si;
            nco_ph += afc_hz / FS1;
            nco_ph -= floorf(nco_ph);
        }
        fc.n += run;
        fir_take(&fc, cr, ci);                   /* run samples out, LCH / 2 behind */
        for (int k = 0; k < run; k++) {
            const float x = cr[k], z = ci[k], mix = n_y % HOP < LCH / 2 ? afc_was : afc_hz;
            hop_p += x * x + z * z;
            ybuf[yb_k] = atan2f(z * dr - x * di, x * dr + z * di) * (FS1 / (2 * (float)M_PI)) + mix + lo_rest;
            dr = x; di = z;
            yb_k = (yb_k + 1) % LSY;
            float s = 0;
            for (int j = 0, q = yb_k; j < LSY; j++, q = q + 1 == LSY ? 0 : q + 1)
                s += hsy[j] * ybuf[q];
            y[(uint32_t)n_y % YN] = s;
            n_y++;
        }
        if (n_y % HOP == 0) {
            afc_was = afc_hz;
            hop_end();
        }
        r += run; i += run; n -= run;
    }
}

/* ---- the input, on a thread of its own: decoding a long talk must not hold up iio_readdev ---- */
#define RING 512                                 /* blocks: 3.5 s at 2.4 MS/s, 34 MB */
static int16_t ring[RING][2 * BLK];
static int ring_n[RING], ring_most, ring_w, ring_r, ring_have;
static int64_t want;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cv = PTHREAD_COND_INITIALIZER;

static void *reader(void *arg)
{
    int64_t total = 0;
    (void)arg;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (ring_have == RING)
            pthread_cond_wait(&cv, &mu);
        pthread_mutex_unlock(&mu);
        size_t n = BLK, have = 0;
        if (want && want - total < BLK)
            n = (size_t)(want - total);
        while (have < 4 * n) {
            ssize_t g = read(0, (char *)ring[ring_w] + have, 4 * n - have);
            if (g < 0 && errno == EINTR)
                continue;
            if (g <= 0)
                break;
            have += (size_t)g;
        }
        have /= 4;
        total += (int64_t)have;
        pthread_mutex_lock(&mu);
        ring_n[ring_w] = (int)have;
        ring_w = (ring_w + 1) % RING;
        if (++ring_have > ring_most)
            ring_most = ring_have;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mu);
        if (!have)
            return NULL;
    }
}

int main(int argc, char **argv)
{
    lock_down();
    if (argc != 4 && argc != 5) {
        fprintf(stderr, "usage: %s LO_HZ RATE HZ [SAMPLES]  (int16 IQ on stdin; records on stdout)\n", argv[0]);
        return 2;
    }
    const double off = atof(argv[3]) - atof(argv[1]);
    const int rate = atoi(argv[2]);
    want = argc == 5 ? atoll(argv[4]) : 0;
    if (rate < 4 * FSA || rate % FSA || rate / FSA * 1000 > MAXP * 10 || fabs(off) > rate / 2.0 - 40e3 || want < 0) {
        fprintf(stderr, "pluto_sotto: RATE is a multiple of %d, and HZ inside the stream\n", FSA);
        return 2;
    }
    long o0 = lrint(off / 1000.0) * 1000, g = rate, t = labs(o0);
    while (t) { long r = g % t; g = t; t = r; }
    lop = o0 ? (int)(rate / g) : 1;              /* the LO's period: at most rate / 1000 */
    lor = malloc(lop * sizeof(float)); loi = malloc(lop * sizeof(float));
    for (int k = 0; k < lop; k++) {
        lor[k] = (float)cos(-2 * M_PI * (double)o0 * k / rate);
        loi[k] = (float)sin(-2 * M_PI * (double)o0 * k / rate);
    }
    lo_rest = (float)((double)o0 - off);              /* seen as a carrier's error: taken off what is reported */
    fir_init(&fa, LA, rate / FSA, 60000, rate, BLK);
    fir_init(&fb, LB, FSA / FS1, 12000, FSA, BLK);
    fir_init(&fc, LCH, 1, 6000, FS1, HOP);
    firwin(hsy, LSY, 0.75 * ML_BAUD, FS1);
    float m = 0;
    for (int k = 0; k < NSYNC; k++) {
        static const uint8_t known[NSYNC / 8] = {0x55, 0x07, 0x6B, 0x3E, 0x36};
        ref_bit[k] = known[k >> 3] >> (7 - (k & 7)) & 1;
        ref[k] = ref_bit[k] ? 1.0f : -1.0f;
        ref_at[k] = (uint32_t)(k * SPS + 0.5f);
        m += ref[k] / NSYNC;
    }
    for (int k = 0; k < NSYNC; k++) {
        ref[k] -= m;
        ref_nn += ref[k] * ref[k];
    }

    pthread_t th;
    if (pthread_create(&th, NULL, reader, NULL)) {
        fprintf(stderr, "pluto_sotto: no thread\n");
        return 3;
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    static float ar[BLK], ai[BLK], br[BLK], bi[BLK];
    int64_t total = 0, sec_at = rate;
    int peak = 0, clip = 0;
    int64_t clips = 0;
    double sec_p = 0;
    int sec_n = 0;
    for (;;) {
        pthread_mutex_lock(&mu);
        while (!ring_have)
            pthread_cond_wait(&cv, &mu);
        pthread_mutex_unlock(&mu);
        const int n = ring_n[ring_r];
        const int16_t *restrict raw = ring[ring_r];
        if (!n)
            break;
        int hi = 0, lim = 0;
        for (int k = 0; k < 2 * n; k++) {
            int v = raw[k] < 0 ? -raw[k] : raw[k];
            hi = v > hi ? v : hi;
            lim += v >= 2047;
        }
        peak = hi > peak ? hi : peak;
        clip += lim;
        for (int s0 = 0; s0 < n;) {              /* runs inside one LO period: no modulo inside */
            int run = lop - lok < n - s0 ? lop - lok : n - s0;
            const float *restrict lr = lor + lok, *restrict li = loi + lok;
            float *restrict or_ = fa.r + fa.n + s0, *restrict oi = fa.i + fa.n + s0;
            const int16_t *restrict x = raw + 2 * s0;
            for (int k = 0; k < run; k++) {
                const float xr = x[2 * k] * (1.0f / 2048), xi = x[2 * k + 1] * (1.0f / 2048);
                or_[k] = xr * lr[k] - xi * li[k];
                oi[k] = xr * li[k] + xi * lr[k];
            }
            s0 += run;
            lok = (lok + run) % lop;
        }
        pthread_mutex_lock(&mu);
        ring_r = (ring_r + 1) % RING;
        ring_have--;
        pthread_cond_broadcast(&cv);
        pthread_mutex_unlock(&mu);
        fa.n += n;
        int na = fir_take(&fa, ar, ai);
        memcpy(fb.r + fb.n, ar, na * sizeof(float));
        memcpy(fb.i + fb.n, ai, na * sizeof(float));
        fb.n += na;
        modem(br, bi, fir_take(&fb, br, bi));
        search();
        talk_clock();
        total += n;
        sec_p += pow(10, level / 10); sec_n++;
        if (total >= sec_at) {
            PUT_JSON('L', "{\"t\":%.1f,\"level_dbfs\":%.1f,\"floor_dbfs\":%.1f,\"peak\":%.3f,\"clipped\":%d}",
                     total / (double)rate, 10 * log10(sec_p / sec_n), floor_db < 1e8f ? floor_db : level,
                     peak / 2048.0, clip);
            clips += clip;
            peak = clip = sec_n = 0; sec_p = 0;
            sec_at += rate;
        }
    }
    talk_end();
    clock_gettime(CLOCK_MONOTONIC, &t1);
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);
    const double el = (double)(t1.tv_sec - t0.tv_sec) + (double)(t1.tv_nsec - t0.tv_nsec) * 1e-9;
    const double cpu = (double)(ru.ru_utime.tv_sec + ru.ru_stime.tv_sec) + (double)(ru.ru_utime.tv_usec + ru.ru_stime.tv_usec) * 1e-6;
    PUT_JSON('E', "{\"input_s\":%.2f,\"took_s\":%.2f,\"cpu_s\":%.2f,\"backlog_most\":%.2f,\"talks\":%lld,"
             "\"packets_good\":%lld,\"packets_bad\":%lld,\"copies\":%lld,\"other\":%lld,\"clipped\":%lld}",
             total / (double)rate, el, cpu, ring_most / (double)RING, (long long)n_talks, (long long)n_good,
             (long long)n_bad, (long long)n_copy, (long long)n_other, (long long)(clips + clip));
    return 0;
}
