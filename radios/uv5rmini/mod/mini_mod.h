/* mini_mod.h: what a UV-5R Mini RAM module gets (radios/uv5rmini/system/arena.c).
 *
 * A module is C built by tools/mini_mod.py with the pi32v2 compiler, linked at the arena's
 * fixed address in RAM (module.ld), in c/common/mod_core.h's image (magic M5M) and signed
 * with the radio's module key. It is sent over the cable into RAM while the system image
 * runs, run once, and dropped: nothing is written to either flash. It returns an int the
 * image says on the cable ("BFSY n mod end rrrrrrrr"); its own lines go out with api->say.
 *
 * It lives in RAM at an address known when it is built, so it may have statics that change
 * (unlike the other radios' modules, which run wherever they land); mm_crt.c clears its bss
 * and hands mm_main the rest of the arena.
 *
 * Every register write goes through the image's driver, which refuses the chip's state, pins,
 * power amplifier and power registers; api->tune is the way to move, and from image 6 on
 * api->tx_on is the only way to transmit (70 cm, the image's power and time limits).
 * A module that runs long calls api->poll often (it feeds the watchdog and looks at the
 * cable and the power knob; from image 5 on the cable's "BFID", "BFRS" and "BFSG" are answered
 * there, the screen grab only while no block of pixels is open) and returns when poll says so. One that neither returns nor
 * polls is ended by the watchdog after 4 s, and the image comes back up without it.
 * SPDX-License-Identifier: MIT */
#ifndef MINI_MOD_H
#define MINI_MOD_H
#include <stdint.h>
#include "../../../c/common/radio_api.h"
#include "mm_arena.h"                   /* MM_ARENA, MM_ARENA_SIZE */

#define MM_ABI 1
#define MM_LEVEL 8                      /* the newest image's level: 1 image 4, 2 image 5 (hop),
                                           3 image 6 (the guarded transmitter), 4 image 7 (the
                                           radio's own power limit and its battery), 5 image 8
                                           (Bluetooth in the image), 6 image 9 (sotto squish in
                                           the image, the radio chip's bus timed again), 7 image
                                           10 (apps in the settings flash, their data), 8 image
                                           14 (the preferences: setting) */
/* The level a module needs is given when it is built (tools/mini_mod.py build --level N, 1
   when nothing is said): it goes into the module's head, where an older image refuses it, and
   into MM_NEED_LEVEL for the module's own code. */
#ifndef MM_NEED_LEVEL
#define MM_NEED_LEVEL 1
#endif

/* keys, as mm_api_t.keys gives them: the low byte is the key that is down (0xFF none, 0xFE
 * more than one), bits 8 and 9 the two PTT keys */
#define MM_KEY_NONE 0xFFu
#define MM_KEY_MANY 0xFEu
#define MM_KEY_EXIT 0x00u
#define MM_KEY_DOWN 0x01u
#define MM_KEY_UP   0x02u
#define MM_KEY_MENU 0x03u
#define MM_PTT_A    0x100u
#define MM_PTT_B    0x200u
#define MM_KEY_LOCKED 0x400u            /* image 15: a key is down that the keypad lock keeps from
                                           the module (the low byte says none): enough to wake a
                                           dark screen, never to act on. Older images never set it */

/* The API is for the module's own loop only. A module that takes interrupts (mod/ble.c) must
 * call none of it from a handler: the image's clock, for one, gains 1.4 s when it is asked
 * from a handler in the middle of the loop's own ask (seen on the radio, 2026-12-07). */
/* Level 5 (image 8): JieLi's dual-mode Bluetooth controller lives in the image (system/bt.c).
 * A module is the host: it gives bt_run its two calls and runs inside it until it calls bt_end.
 *   in     what the controller sends up, in the module's loop (never from an interrupt): HCI
 *          events (type 4, copied, up to 72 bytes: a longer one, such as an extended inquiry
 *          result's 257, arrives cut to 72) and ACL data (type 2) IN THE CONTROLLER'S OWN
 *          BUFFER, which the host gives back when it is done with it: LE data with
 *          bt_sym("ll_hci_private_free_dma_rx"), classic with "lmp_hci_private_free_acl_packet"
 *   poll   the host's own work, between the controller's; keep it short (the headset's eSCO
 *          wants a pass every 5 ms or less), say nothing long on the cable while a link is up;
 *          call api->poll about every 100 ms and end on nonzero (the cable's stop). The image
 *          feeds the watchdog itself every 100 ms while the controller runs.
 * bt_run returns bt_end's rc (or -1: already running / no host, -203: the controller did not
 * start); everything is put back (interrupts, the crystal's capacitors). bt_acl sends data to
 * the controller (HCI ACL, as JieLi's H4 download). bt_sym gives a controller function by its
 * name (ll_hci_*, lmp_hci_*, lmp_private_*esco*: the table in system/bt.c), 0 for one it lacks. */
typedef struct mm_bt_host {
  const uint8_t *mac;                   /* the LE address (6 bytes, little end first); 0: the image's */
  uint32_t tx_step;                     /* JieLi's power step 0 to 9 (LE takes at most 4) */
  void (*in)(int type, const uint8_t *packet, int len);
  void (*poll)(uint32_t now_ms);
} mm_bt_host_t;
typedef struct mm_bt_api {
  int (*run)(const mm_bt_host_t *host);
  void (*end)(int rc);
  void (*acl)(int type, const uint8_t *packet, int len);
  void *(*sym)(const char *name);
} mm_bt_api_t;

/* Level 6 (image 9) on: sotto squish (system/enc.h), the full sotto analysis with the slim
 * 1200 coder, as image code; its state (state_bytes(), about 27.7 KB) lives in the module's
 * arena. One 10 ms block of 8 kHz audio in (block), 40 ms superframes of 6 bytes out (pop, after
 * every block: up to 16 wait); flush at the end of a talk. It needs the CPU at 120 MHz while it
 * codes (6.5 ms a block on average, the worst superframe 47 ms of 40) and about one block of
 * input queue beyond a superframe: the clock is the module's to set and put back (mod/hs_clk.h),
 * and after a clock change bus_retime (in mm_api_t) times the radio chip's bus again. */
typedef struct mm_enc_api {
  uint32_t (*state_bytes)(void);
  int (*open)(void *state, uint32_t bytes);     /* 4-byte aligned; 0, or -1 too small or unaligned */
  int (*block)(const int16_t pcm[80]);           /* superframes now waiting */
  int (*flush)(void);                            /* the talk's end: superframes now waiting */
  int (*pop)(uint8_t sf[6]);                     /* 1 and the next superframe, or 0 */
  void (*close)(void);
} mm_enc_api_t;

typedef struct mm_api {
  /* The shared BK48xx prefix (c/common/radio_api.h):
       abi, level   MM_ABI, MM_LEVEL
       say          a line on the cable
       ticks        uptime in 100 us ticks, 32 bits
       fd_read      BK4829 register
       fd_write     0, or -1 for registers 0x33 0x36 0x37 and on a radio whose chip did not
                    give its ID (nothing is written then). Register 0x30: level 1 refuses it;
                    from level 2 on its two receive values are written, 0x0200 and then 0xBFF1
                    (the chip takes a new frequency word from 0x38/0x39 only then), and every
                    other value is refused: the transmitter is switched in this register
       delay_us     a wait by the timer; feeds the watchdog
       tune         receive on hz, the band switch with it (wide only for now)
       rx_hz        where the image listens again once the module returns
       ms           ms since the image started */
  RADIO_API_PREFIX_FIELDS;
  uint32_t arena_end;                   /* the first address past the arena */
  int (*poll)(void);                    /* housekeeping; nonzero: the cable asked to stop, return */
  uint32_t (*keys)(void);               /* the keys right now (MM_KEY_*, MM_PTT_*) */
  void (*speaker)(int on);              /* the chip's receive audio and the speaker amplifier */
  /* the image's own text screen: up to four lines of ten characters (A-Z 0-9 . - space) */
  void (*lines)(const char *const *lines, uint32_t n);
  /* the 128 x 128 glass, 5-6-5 colour: a filled block, and a block of pixels (px_begin opens
     w x h at (x, y), px_put sends n of its pixels left to right then down, px_end closes it) */
  void (*fill)(int x, int y, int w, int h, uint16_t rgb565);
  void (*px_begin)(int x, int y, int w, int h);
  void (*px_put)(const uint16_t *px, int n);
  void (*px_end)(void);
  /* level 2 (image 5) on. hop: receive on hz the quick way, for what sweeps: only the frequency
     is written, the audio stays as it is, and the image then waits settle_us (at most 100,000)
     for the level to follow. It is tune that sets a receiver up; hop moves one that tune set up. */
  void (*hop)(uint32_t hz, uint32_t settle_us);
  /* level 3 (image 6) on: a guarded transmitter, as the K6's (c/k6/k6_mod.h, level 3). tx_on
     keys up where the image listens (tune first), and only from 430 to 450 MHz: FM from the
     chip's tone generator and its data modem, the microphone off, for at most max_ms (clamped to
     the transmit timeout: 10 s up to image 15; from image 16 the preference PREF_TOT, which
     setting(PREF_TOT, -1, 0) reads in 15 s steps, 30 s unless the owner changed it).
     pa is the power amplifier's step: 0 leaves the amplifier and this board's transmit
     switches off, so only the chip's own leak goes out (a bench's worth); 1 and up switch the
     transmit path in and set the amplifier's bias to that value, clamped to MM_TX_PA_MAX, far
     under the radio's low power (level 4 on: clamped to tx_pa_max()). Every later call (fd_read, fd_write, delay_us, poll, tune, hop,
     ms, ticks, keys) checks the time and keys down when it is up, and the image keys down when
     the module returns. While keyed fd_write also refuses the frequency (0x38, 0x39) and every
     value of the state (0x30). The module makes the modulation (the modem 0x58 to 0x5F and
     0x72, the tones 0x70 and 0x71) and identifies in Morse before it keys down.
     tx_on: 0 on the air, -1 refused (not tuned, out of 430 to 450 MHz, no chip), -2 keyed already,
     -3 (image 7 on) refused for the battery: under 6.31 V (MM_TX_BATT_MIN_MV, the stock
     firmware's low-battery mark) the image keys pa 0 only. */
  int (*tx_on)(uint32_t max_ms, uint32_t pa);
  void (*tx_off)(void);
  /* level 4 (image 7) on. tx_pa_max: the most pa can be where the image listens now: the bias
     the factory stored in this radio for the stock firmware's LOW power on that frequency, so a
     module never asks more of the amplifier than the stock firmware's low power does; on a radio
     whose calibration the image could not believe, MM_TX_PA_MAX. batt: the battery now, the
     board's divider through the chip's 10-bit converter (0: no answer). The stock firmware
     compares batt() >> 2 with its six thresholds; MM_BATT_MV makes millivolts of it. */
  uint32_t (*tx_pa_max)(void);
  uint32_t (*batt)(void);
  /* level 5 (image 8) on: Bluetooth (mm_bt_api_t above) */
  const mm_bt_api_t *bt;
  /* level 6 (image 9) on. enc: sotto squish (mm_enc_api_t above). bus_retime: the image times
     the BK4829's bus once at its start, by a CPU loop at the clock of that moment; a module
     that changes the CPU clock calls this after each change (and after putting it back), so
     fd_read and fd_write keep their margins: it times the bus again, checks it, and gives
     rf_bus() as the id line shows it (wait << 16 | microseconds a read), or 0 while keyed
     (nothing is done then). */
  const mm_enc_api_t *enc;
  uint32_t (*bus_retime)(void);
  /* say_q: a line on the cable without the wait (say holds the caller about 1 ms a character at
     9600 baud, too long beside a Bluetooth voice link). The line is copied (up to 206
     characters) and sent by DMA while the module goes on; poll, delay_us, ticks and ms start the
     next one. Eight wait at most: a ninth waits for the oldest. say sends what waits first, so
     the order holds. Lines still waiting when the watchdog ends a module are lost. */
  void (*say_q)(const char *s);
  /* level 7 (image 10) on. An app the launcher runs from the settings flash may keep data beside
     it there (tools/mini_mod.py data: an M5D block signed as modules are, checked right through
     before the app starts), read here without taking RAM: n bytes from off into buf, the bytes
     given (fewer at the end, 0 past it, for a module that came over the cable, or while a block of
     pixels is open: the flash shares SPI1 with the panel); n 0 gives the data's length. About
     1 us a byte. MENU held a second stops a module (poll says so) and opens the launcher; MENU
     pressed for less reaches keys() when it is let go. */
  uint32_t (*app_data)(uint32_t off, void *buf, uint32_t n);
  /* level 8 (image 14) on. setting(id, value, save): the radio's preferences, one table with the
     K6's (c/common/prefs.h): PREF_LOCK the keypad's auto-lock, seconds with no key before it
     locks again, 0 off or 5-120 (default 10; holding * 3 s toggles the lock whatever this says);
     PREF_SAVER (image 14 only) the screensaver, minutes with no key (nor cable word) before the
     image starts the app named SAVER from the settings flash, 0 off or 1-60 (default 10);
     image 15 refuses it and keeps PREF_SAVER_10S instead: tens of seconds, 0 never ("ALWAYS
     ON") or 1-60 (default 3, 30 s; Jeff 2026-12-19: 10 s, 20 s, 30 s, 60 s, 5 min, 10 min, on).
     An app that owns the screen for a long time (PIGALARM) reads it and goes dark itself.
     PREF_TOT (image 16) the transmit timeout, the longest tx_on keys for: 15 s steps, 1-8
     (default 2, 30 s), never off. An older image refuses it: 10 s there.
     value -1 reads, 0 or more sets it at once; save 1 also stores them all in the settings
     flash for the next power-on (8 stores a power-on at most). Returns the value now, or -1: an id the Mini doesn't keep, a
     value out of range, a store refused. c/common/prefs_menu.h's SETTINGS app uses it. */
  int (*setting)(int id, int value, int save);
} mm_api_t;
#define MM_TX_PA_MAX 0x20u              /* tx_on's clamp at level 3, and without a calibration */
/* The battery's 10-bit reading in millivolts, on the stock firmware's own scale: its voltage
   screen shows (reading >> 2) x 0.0435 V, so a count is 87/8 mV (a two-cell pack). Not yet
   checked with a meter on our radio. */
#define MM_BATT_MV(n10) ((uint32_t)(n10) * 87u / 8u)
#define MM_TX_BATT_MIN_MV 6310u         /* under it tx_on keys pa 0 only (image 7) */

/* the module: ram is the zeroed rest of the arena behind its image and statics, 8-aligned */
int mm_main(const mm_api_t *api, uint8_t *ram, uint32_t ram_len);

/* the level the chip reads, dBm x 2 (register 0x67: raw / 2 - 174) */
static inline int mm_rssi2(const mm_api_t *api) {
  return radio_rssi2((const radio_api_t *)api);
}

/* text without a libc */
static inline char *mm_put(char *p, const char *s) {
  while (*s) *p++ = *s++;
  *p = 0;
  return p;
}

static inline char *mm_hex(char *p, uint32_t v, int digits) {
  while (digits--) *p++ = "0123456789abcdef"[(v >> (4 * digits)) & 15];
  *p = 0;
  return p;
}

static inline char *mm_int(char *p, int32_t v) {
  char t[12];
  int n = 0;
  uint32_t u = v < 0 ? (uint32_t)-v : (uint32_t)v;
  if (v < 0) *p++ = '-';
  do t[n++] = (char)('0' + u % 10); while ((u /= 10) && n < 11);
  while (n) *p++ = t[--n];
  *p = 0;
  return p;
}

#endif
