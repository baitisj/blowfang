/* k6_mod: run a small native module from the K6's RAM, sent over the air.

   A module arrives as whitened L or XL packets with magic 0xAB
   (docs/k6-modules.md). De-whitened, each packet is

     0xAB, transfer id, chunk number, chunk count, data (len - 6 bytes), CRC-16 (big-endian)

   Magic 0xAE instead of 0xAB marks the same packet "reply wanted" (ARQ, images from 2026-11-06
   on): the K6 then answers over the air, on 440.850 MHz only, with 0xAF report packets
   (km_report_status / km_report_text below): which chunks are still missing, 2 s after the
   sender's last packet, and once the module has run, its result and its say lines.

   and the chunks, in order, make the module image:

     0  'K' '6' 'M' 1      magic and ABI major 1
     4  code length        u16, little-endian
     6  entry              u16, byte offset of the entry function in the code (even)
     8  serial             u32, must be newer than the last module this boot accepted
     12 API level, flags   u8 (the k6_api_t level it needs, at most KM_LEVEL), u8 (flags: 0, or
                           KM_F_LIB to keep it in the SPI library instead of running it, k6_lib.h),
                           u8 telemetry parts (0-12: with a reply-wanted upload, the K6 sends
                           this many 0xAF text packets of the module's say lines after it runs),
                           1 byte: the library slot with KM_F_LIB, else 0
     16 code               position-independent Thumb (clang -fropi), no data or bss
     16 + code length      SipHash-2-4 tag (8 bytes, little-endian) of bytes 0 .. 15 + code length
                           under the 16-byte key the library was built with (KM_KEY)

   The chunks land straight in the pager's message store, which the radio then lacks a message
   for: the first chunk of a new transfer empties the store (sp_init with 0 bytes), and the
   caller re-initialises it with sp_init once the transfer is over. Without KM_KEY (the CI
   build) every module is refused.

   The module runs on the caller's stack, once, as int entry(const k6_api_t *api): it reaches
   the radio only through the table. The table is append-only within ABI major 1.
   SPDX-License-Identifier: MIT */
#ifndef K6_MOD_H
#define K6_MOD_H
#include <stdint.h>
#include "../common/radio_api.h"
#include "rcc_bits.h"
#include "../common/ssbtx.h"

/* the power knob: PA15 (POW_DET) reads high once its switch opens (flux_radio, tcarwash/flux_radio
   c556d5c, MIT); a module loop that sees it leaves, so Aura can power down */
static inline int km_power_switch_off(void) {
  return (*(volatile const uint32_t *)(uintptr_t)0x48000010u & (1u << 15)) != 0;
}
#ifdef __cplusplus
extern "C" {
#endif

#define KM_MAGIC 0xAB
#define KM_MAGIC_ARQ 0xAE           /* a module chunk, reply wanted */
#define KM_MAGIC_REPORT 0xAF        /* the K6's answer (L, 64 bytes) */
#define KM_TLM_MAX 12               /* telemetry parts at most */
#define KM_TLM_PART 57              /* text bytes a part */
#define KM_HDR 16
#define KM_TAG 8
#define KM_ABI 1
#define KM_LEVEL 22

typedef struct k6_api {
  /* The shared BK48xx/FD6818 prefix (c/common/radio_api.h), the K6's ABI-1 layout as it was:
       abi, level   KM_ABI, KM_LEVEL
       say          a serial report line, "K6 MOD say <s>" (up to 60 chars)
       ticks        uptime in 100 us ticks, 16 bits: wraps every 6.5536 s
     level 2: the receiver. Receive only: fd_write refuses the registers that switch the chip's
     state, power, PA and band GPIOs (0x30 0x33 0x36 0x37) and returns -1; tune is the way to
     move. After the module returns, the radio goes back to its own frequency and the pager's
     receive set-up. A module that uses these declares K6_MODULE_LEVEL 2.
       fd_read      FD6818 register
       fd_write     0, or -1 if refused
       delay_us     busy wait
       tune         receive on hz (band switch, PLL, filter, RX on)
       rx_hz        the frequency the pager listens on
       ms           ms since the module started, 32 bits (it sums 100 us ticks in ms and
                    delay_us: a module that calls neither for 6.5 s loses time) */
  RADIO_API_PREFIX_FIELDS;
  int (*key_down)(void);                        /* 1 while any key is held: a long module's way out */
  void *(*scratch)(uint32_t *bytes);            /* RAM free while the module runs (the rest of the
                                                   module store, word aligned), its size in *bytes:
                                                   a module's tables and buffers, since it has no
                                                   statics and only about 700 B of stack */
  /* level 3: a guarded transmitter (Jeff OK'd a module TX API, 2026-11-06). tx_on keys up on
     the pager's own frequency (rx_hz) only, inside Aura's TX band lock (144-148, 420-450 MHz),
     FM, low power, no CTCSS, mic ADC off, for at most max_ms (clamped to 120 s on images after
     2026-11-07, for a 110.6 s WSPR frame; 20 s before): every other
     call (fd_write, delay_us, ms, ticks, key_down, tx_pa) checks the time and keys down when
     it is up, and the core keys down when the module returns. The module makes the modulation
     (REG_3B, the crystal value; the tone oscillator REG_70/71) and sends its own CW ID.
     REG_30/33/36/37 stay refused. A module that uses these declares K6_MODULE_LEVEL 3. */
  int (*tx_on)(uint32_t max_ms);                /* 0 on the air, -1 refused, -2 already on */
  void (*tx_off)(void);
  int (*tx_pa)(int on);                         /* PA on/off while keyed (CW keying, PLL locked);
                                                   -1 if not keyed */
  /* level 4 (2026-11-06): a cheap key check and the radio's calibration record. key_poll drives
     every keypad row at once and reads the four columns: about 5 us, against key_down's ~60 us
     (Aura's six-row scan with a 5 us wait a row), so a streaming module can check it in its hot
     loop. cal_read / cal_write: the calibration record in SPI flash (KM_CAL_ADDR, one 4 KB
     sector of its own, after sotto's codebooks), up to KM_CAL_BYTES; its format is
     c/k6/mod/k6_cal.h's. cal_write erases the sector and writes n bytes: once a module run,
     never while keyed. A module that uses these declares K6_MODULE_LEVEL 4. */
  int (*key_poll)(void);                        /* 1 while any key is held */
  int (*cal_read)(void *buf, uint32_t n);       /* n (at most KM_CAL_BYTES), or -1 */
  int (*cal_write)(const void *buf, uint32_t n);/* 0, or -1 (twice this run, keyed, n too big) */
  /* level 5 (2026-11-07, Jeff approved): the SPI flash, for the repeater table (c/k6/rt.h).
     fl_read reads anywhere in 0x0F0000-0x1FFFFF (the table, sotto's codebooks, the calibration
     record); fl_prog programs up to 256 bytes inside one page and fl_erase erases one 4 KB
     sector, both inside the table's 64 KB (KM_FL_LO .. KM_FL_HI) only. The firmware refuses,
     with -1: anything outside those ranges, a program that crosses a page, any write while
     keyed, and more than KM_FL_ERASES erases in one module run (or one EXPLORE session). The
     three calls are rt_flash_t's (c/k6/rt.h) without its ctx. A module that uses these declares
     K6_MODULE_LEVEL 5. */
  int (*fl_read)(uint32_t addr, void *buf, uint32_t n);        /* 0, or -1 */
  int (*fl_prog)(uint32_t addr, const void *buf, uint32_t n);  /* 0, or -1 */
  int (*fl_erase)(uint32_t addr);                              /* 0, or -1 */
  /* level 6 (2026-11-07, for the WSPR modules' screens): the module's own screen while it runs.
     The firmware keeps six text lines of 21 characters (FONT_6X10, baselines y = 9, 19 .. 59;
     line 0 is an inverted title bar), a bar after any line's text, and a pointer to a waterfall
     in the module's memory: up to KM_WF_ROWS rows of 128 pixels (16 bytes, bit 7 of byte 0
     leftmost) from y = KM_WF_TOP down, in place of lines 2-4, ring[head] on top. The first
     three only fill that state; lcd_flush draws it all and sends it to the display (a whole
     frame: about 20-40 ms, so a few times a second at most). The pager's own screen comes back
     when the module returns. A module that must also run on older images reads api->level
     at run time and calls these only when it is 6 or more (K6_MODULE_LEVEL stays its other
     needs), so one build serves both. */
  void (*lcd_text)(int line, const char *s);                   /* 0-5; "" clears the line */
  void (*lcd_bar)(int line, uint32_t num, uint32_t den);       /* den 0 removes it */
  void (*lcd_wf)(const uint8_t *ring, int rows, int head);     /* rows 0 removes it */
  int (*lcd_flush)(void);                                      /* 0, or -1 (no display) */
  /* level 7 (2026-11-08, Jeff asked for it): the green RX LED by the volume knob (MCU PA3, Aura's
     G_LED). The pager blinks it once a packet while its modem receives (chip FSK and the coded
     4FSK session); a module may blink it for its own receive activity. The core turns it off
     when the module returns. Same run-time check as level 6 for a module that also runs on
     older images. */
  void (*led)(int on);                                         /* 1 lit, 0 dark */
  /* level 8 (2026-11-09, Jeff OK'd it): the radio's UTC clock, kept by the core from one module
     run to the next until a reboot (docs/k6-aprs-clock.md, "Making it the radio's clock").
     A module that hears the time (aisclk, aprsclk) hands it a fix: utc_ms, UTC milliseconds of
     day at the moment of the call (0 .. 86,399,999); date, day | month << 8 | year << 16
     (year in full, 2026; 0 for any part not known); w_ms, a bound: UTC is within w_ms of
     utc_ms. The core runs the fix on from its own uptime and widens the bound by 1 ms every
     4 s (250 ppm: the MCU's clock is an RC oscillator, AIS run 3 saw it 134 ppm fast and
     wandering +-100). A fix replaces the clock only if w_ms is no wider than the clock's
     bound at that moment, and date parts it lacks come from the old fix. clock_set returns 1
     taken, 0 kept the better fix it had, -1 refused (utc_ms past the day, or an image with no
     clock: the lean ones). clock_get fills whichever pointers aren't NULL and returns 0, or -1
     with no clock (none set since boot, the fix 59 hours old, or an image with none). Same
     run-time check as level 6 for a module that also runs on older images. */
  int (*clock_set)(uint32_t utc_ms, uint32_t date, uint32_t w_ms);
  int (*clock_get)(uint32_t *utc_ms, uint32_t *date, uint32_t *w_ms);
  /* level 9 (2026-11-12, for surf's surfer and speaker, Jeff picked them): the module's own
     glyphs on its screen. lcd_glyphs points the firmware at n (at most KM_GLYPHS) glyphs of
     KM_GLYPH_COLS columns each in the module's memory (valid until it returns or calls again;
     n 0 takes them away); a text line's byte 0x80 + k then draws glyph k in that character's
     cell: column c at x = 6 * cell + c (from one pixel left of the cell, so a glyph in cell 0
     starts at the screen's edge), bit r of a column the row y - 8 + r of a line whose
     baseline is y (bits 0-9: on the title bar, rows 1-10). It is drawn in the line's ink (dark
     on the title bar) over the line's text; the cell itself stays empty. Images before level 9
     show '?' for those bytes, so a module that also runs there reads api->level and writes
     plain text instead (same run-time check as level 6). */
  void (*lcd_glyphs)(const uint16_t *cols, int n);
  /* level 10 (2026-11-17, Jeff asked for a backlight timeout in a Settings module): the radio's
     own settings, for the SETTINGS module (c/k6/mod/settings.c). setting(id, value, save):
     value -1 reads it, 0 or more sets it at once (for this power-on); save 1 also writes Aura's
     settings record (its wear-levelled region in SPI flash, where Aura's own menu keeps them),
     so it holds at the next power-on. Returns the value now, or -1: an id it doesn't know, a
     value out of range, a save while keyed or past KM_SET_SAVES this run, or a lean image.
     KM_SET_LIGHT: the backlight's idle time, 0 always on, 1-7 = 5, 10, 15, 20, 30, 60, 120 s
     (Aura's ABR 0-4 and blowfang's 5-7). The core lights the screen on any key (a module's
     key_down / key_poll too), a good packet, a message playing and PTT, and puts it out when
     the time is up. A module that uses this declares K6_MODULE_LEVEL 10.
     KM_SET_LOCK (level 18; an older image returns -1 for it): the keypad's auto-lock, seconds
     with no key before it locks, 0 off or 5-120 (saved default 10). Holding * for 3 s toggles
     the lock whatever this says; 0 only stops the lock coming back by itself.
     KM_SET_TOT (images from 2026-12-24 on; an older one returns -1): the transmit timeout, the
     longest one key-up may last, 1-8 in 15 s steps, never off (Aura's own TOT byte; default 8,
     2 min). Set lower, tx_on refuses (-1) a module that asks for more, before it keys: an over
     cut short would lose the CW ID at its end. */
  int (*setting)(int id, int value, int save);
  /* level 11 (2026-11-19, Jeff: "proceed with playback"; docs/k6-sotto-play.md): a sotto
     receiver's way to play what it heard. sotto_play(sf, n, codec, flags, from) only notes
     where the message is and returns: n slots of 6 bytes at sf (in the module's scratch), in
     the codec whose voice-packet magic is codec (KM_SOTTO_1200), and up to 10 characters of
     the caller's callsign (from, NUL-ended; 0 or "" when it isn't known). Once the module
     returns, the core moves them into the message store (it overlaps the module's code), plays
     them as VOICE MSG plays a message, and leaves them there (VOICE MSG's play key replays
     them, until the store is wanted again). With KM_PLAY_RERUN in flags and the module run
     from the SPI library, the core loads it from its slot again after playback, so the radio
     listens again; a key during playback stops that. A RAM module sent over the air isn't run
     again (the store took its place). The last call before the module returns counts; n 0
     cancels it. Returns 0, or -1 (n longer than the store holds, sf not in the module's
     memory), -2 (a codec this image doesn't play). A module that must also run on older
     images reads api->level at run time and calls it only when it is 11 or more. */
  int (*sotto_play)(const uint8_t *sf, unsigned n, unsigned codec, unsigned flags, const char *from);
  /* msg_mem(&bytes): where a receiver keeps the message it hears, outside the shared block, so
     the block is all code and working memory. At level 11: the bootloader's own RAM,
     0x20000100-0x20000FFF (3,840 B, 25 s of sotto 1200), idle once Aura runs. From level 12 it
     returns 0 with *bytes 0: the core's own buffers live there (docs/k6-ram0.md) and the shared
     block grew by their 3,200 B instead, so a receiver keeps its message in its scratch. Call
     it and fall back to scratch when it returns 0. Its size in *bytes */
  void *(*msg_mem)(uint32_t *bytes);
  /* level 12 (2026-11-19, Jeff: "consolidate the RAM arena so other modules can benefit";
     docs/k6-ram0.md): no new calls. The shared block is 14,976 bytes instead of 11,776 (header,
     code, tag and scratch: 3,200 B more scratch), and 0x20000100-0x20000FFF belongs to the core
     (msg_mem above). A module that needs the bigger block declares K6_MODULE_LEVEL 12, so that
     older images refuse it (header level > their KM_LEVEL) instead of running it short. */
  /* level 13 (2026-11-19, docs/k6-ram0.md): no new calls. The shared block is 15,408 bytes
     (432 more scratch than level 12): sotto's C statics and EXPLORE's state moved to
     0x20000100-0x20000FFF too. A module that needs more than 14,976 declares K6_MODULE_LEVEL 13. */
  /* level 14 (2026-11-19, Jeff: "mic probe first"; docs/k6-mic-probe.md): no new calls. fd_write
     takes REG_30 when only its three audio block enables change: bit 9 the AF DAC, bit 2 the
     MICIN ADC, bit 1 the TX DSP (the tone oscillator). Every other bit (VCO, PLL, RX link, PA
     gain, RX DSP) must be written as it reads, or the write is refused with -1 as before, so
     this keys nothing and tx_on stays the only way onto the air. A module never puts the mic
     on the air: the MICIN bit is refused while the PA is on, and tx_pa(1) clears it first.
     tx_on, tx_off, tune and the core after the module write REG_30 whole again. A module that
     writes REG_30 declares K6_MODULE_LEVEL 14. */
  /* level 15 (2026-11-20, Jeff: "Core SPI outbox"; docs/k6-fm-sotto.md): no new calls. fl_prog
     and fl_erase also work in the FuSotto outbox, KM_OB_LO .. KM_OB_HI (64 KB after the module
     library), with the same checks (a page at a time, a 4 KB sector at a time, never keyed, at
     most KM_FL_ERASES erases a run), but for one: fl_prog takes an outbox page while keyed too
     when REG_36 says the PA is off (2026-11-21, Jeff: "record to SPI"; the mic is live only then,
     micsotto); erase the outbox before keying. FM SOTTO writes what it codes there and a sender module
     reads it back with fl_read; the layout is fmsotto.c's ("The outbox"). A module that writes
     the outbox declares K6_MODULE_LEVEL 15 or checks api->level at run time. */
  /* level 15, also (2026-11-20, Jeff: LZ4 packed uploads and library slots, "add help API too";
     docs/k6-lz4.md): packed images (header flag KM_F_LZ4, k6_lib.h) and one new call. help(name)
     shows the help cards of screen name (up to 8 characters; usually the module's MENU name cut
     to 8, a space written as _: "AIS_SHIP" for AIS SHIPS, docs/manual/cards/modules.txt) from
     the decks in library slots 13-15, as a held MENU does for the core's screens, over the
     module's screen: UP/DOWN turn its pages, any other key closes it (and is used up). It
     returns once the viewer closes: the pages it had, 0 at once when no deck has a card of that
     name, or -1 (keyed, or an image without the help viewer). The module's own screen comes back
     at its next lcd_flush. A module that must also run on older images reads api->level at run
     time and calls it only when it is 15 or more. */
  int (*help)(const char *name);
  /* level 17 (2026-11-28, Jeff: "something super lightweight that provides hooks for a framebuffer
     if needed for testing"): the screen tap. The ST7565 can't be read back and the voice + EXPLORE
     image keeps no copy of the screen, so the core keeps none for this either: screen_tap(f, ctx)
     has it call f(page, bytes, ctx) with each page (0-7, 128 bytes, bit 0 the top row) it sends
     to the display, until screen_tap(NULL, 0) or the module returns. redraw() then draws the
     core's own screen again (VOICE MSG, the MENU, a help card: what comes back when the module
     returns), 8 pages through the tap, and returns 8; lcd_flush sends the module's own screen
     through it too. Both return -1 in an image that doesn't draw a page at a time (only voice +
     EXPLORE does), and redraw -2 while EXPLORE is on (its list is where the module now is).
     c/k6/mod/scrgrab.c keeps the 1 KB in its scratch and prints it in c/common/scrgrab.h's lines
     (format 3, SCR_ST7565). */
  int (*screen_tap)(void (*f)(int page, const uint8_t *bytes, void *ctx), void *ctx);
  int (*redraw)(void);
  /* level 18 (2026-12-18, Jeff: "a basic serial cable API to our core that creates watchdog
     check-ins"): the cable's bytes. cable_read(buf, n) moves up to n bytes that came in on the
     cable (USART1, 115200 8N1) into buf and returns how many: 0 when none are waiting; it never
     waits. The core's receive interrupt keeps them in its 256-byte ring as always (a module
     that reads too seldom loses the newest), and while a module runs nothing else in the core
     takes them, so they are the module's; what it leaves there goes to the cable session once
     it returns. Like every call but ms, ticks, delay_us and clock_get, it is a watchdog
     check-in (docs/watchdog.md): bytes arriving count for nothing, a module asking for them
     does, so a loop that waits on the cable checks in by asking. PigAlarm's alarm reads "PIG
     QUIET" this way instead of turning the core's interrupt off and reading USART1 itself. A
     module that must also run on older images reads api->level at run time and calls it only
     when it is 18 or more. */
  int (*cable_read)(uint8_t *buf, uint32_t n);
  /* level 18, PigAlarm's asks (handoff doc 2026-12-18; Jeff 2026-12-19: "pull in several of
     their requests"), each a watchdog check-in:
     key_held(ms): the key held now as a character, k6ui.h's names ('0'-'9', '*', '#', 'M'
       menu, 'X' exit, 'U' up, 'D' down, 'V' VM, 'W' A/B, 'N' band, 'A' side 1, 'B' side 2), 0
       none, and into *ms (if not null) how long it has been held, counted from the first call
       that saw it, so call it at least every few hundred ms while timing a hold. A locked
       keypad reads 0, as key_down does; the core times the * hold that unlocks it here too.
     battery_mv(): the battery in mV with the radio's own calibration (the core's average of
       its last four reads, every 500 ms; K6 BATT on the cable).
     lamp(which, on): KM_LAMP_LIGHT the screen's backlight, KM_LAMP_FLASH the flashlight; on 1
       lights it, 0 puts it out, -1 reads. Returns 1 lit, 0 dark, -1 an unknown lamp. The
       backlight's idle time still runs (it goes out on time and the next key lights it); a
       flashlight left on is put out when the module returns.
     lcd_big(line, on): line 1-4's text drawn twice the size (the 5x7 font doubled, 12 pixels a
       character, its first 10 characters) over that line and the next, whose own text and bar
       aren't drawn; on 0 back to normal. Cleared when the module returns.
     udiv(n, d): n / d (0 when d is 0), and dec(p, v, w): v in decimal at p, at least w digits
       zero filled (w up to 10), then a 0, returning the end: the core's arithmetic for a
       module with no run-time library. These two are plain arithmetic, not watchdog check-ins
       (like ms and ticks).
     spk(op, s, n): the speaker for a module's own sounds, at KM_SPK_HZ (16 kHz) on the PWM pin
       the voice prompts use. KM_SPK_OPEN mutes the RF chip's audio, starts the PWM, lets its
       filter settle (30 ms) and switches the amplifier on: 0, or -1 while keyed or already
       open. KM_SPK_PLAY plays n samples from s (signed, +-1000 full scale, clipped; n / 16
       ms, written as the timer asks, so the call returns when they are out) and returns 1
       when a key is down (key_poll's answer), else 0. KM_SPK_CLOSE puts the amplifier, PA11
       and the timer back as they were (a receiver module's input works again) and the chip's
       audio on. A sound left open is closed when the module returns. Draw the screen between
       sounds: a flush stops the samples for 20-40 ms. */
  int (*key_held)(uint32_t *ms);
  int (*battery_mv)(void);
  int (*lamp)(int which, int on);
  void (*lcd_big)(int line, int on);
  uint32_t (*udiv)(uint32_t n, uint32_t d);
  char *(*dec)(char *p, uint32_t v, int w);
  int (*spk)(int op, const int16_t *s, int n);
  /* level 19 (2026-12-19, PigAlarm's ask; Jeff: "Just build it and keep it on the next flash
     list"): key_locked() is 1 while the keypad is locked (hold * 3 s, or the auto-lock), else 0,
     so a module's hint can say LOCKED: HOLD * 3S. While locked the core's key calls (key_down,
     key_poll, key_held) read "no key"; a module that scans the keypad itself sees every key and
     can use this to do the same. A read, and a watchdog check-in as every call is. */
  int (*key_locked)(void);
  /* level 20 (2026-12-23, Jeff: "Go ahead and add the mic input in the base firmware image";
     docs/mic.md, c/common/mic.h): the mic input and the transmit gate.
     mic(KM_MIC_OPEN, buf, n), keyed only (tx_on): the core claims COMP1, TIM3 and TIM15, turns the
       FD6818's mic converter on with its 1-bit stream on GP0 (REG_30 bit 2, REG_34 = 12, REG_33
       bit 8 clear) and counts it (c/k6/mic_k6.c, as c/k6/mod/gp0gate.h): TIM15's interrupt puts
       a sample every 125 us (KM_MIC_HZ; signed, +-KM_MIC_FS at all ones / all zeros, the
       stream's offset left in) into buf, a ring of n samples (a power of two, 16 or more) that
       stays the module's until it closes (its scratch). Returns the source, KM_MIC_GP0, or -1
       (not keyed, open already, or no vector table), -2 (TIM3 or TIM15 in use: the module has
       them itself), -3 (the ring), -4 (the PA is on outside the transmit gate). The mic gains
       (REG_18, REG_7D) and the transmit audio mute (REG_50 bit 15) stay the module's: fd_write
       takes them.
     mic(KM_MIC_READ, buf, n) moves up to n samples into buf and returns how many: 0 when none
       are waiting (or closed); it never waits. Read at least every ring's worth.
     mic(KM_MIC_CLOSE, 0, 0) puts it all back (the parts, REG_30's mic bit, REG_33 bit 8, REG_34's
       select) and returns the samples lost to a full ring. tx_off and the module's return close
       it too.
     The transmit gate: while keyed by tx_on (the radio's low power, the module band lock) on a
     frequency mic_air_ok takes (430-450 MHz, or the standing 145.750 / 223.440 test channels,
     10 kHz in from each edge), the mic bit may be on with the PA on: fd_write takes it then and
     tx_pa(1) leaves it. Anywhere else, as before: refused with the PA on, and tx_pa(1) clears
     it. REG_36 and REG_37 stay refused, so the PA is never above the radio's low power. Every
     transmission still IDs as AG7EW (the module's part). A module that must also run on older
     images reads api->level at run time and calls it only when it is 20 or more. */
  int (*mic)(int op, int16_t *buf, int n);
  /* level 21 (2026-12-25, Jeff's USB transceiver;
     docs/k6-usbvfo.md): tx_hz and ssb. The transmit gate (mic_air_ok) is the US amateur 2 m,
     1.25 m and 70 cm bands, 144-148, 222-225 and 430-450 MHz, 10 kHz in from each edge (it was 70
     cm and the two test channels). Inside it, keyed by tx_on, fd_write takes REG_36, the PA's
     level, for a polar SSB envelope: each field (APC target [15:8], driver gain [5:3], PA gain
     [2:0], bit 6) at most the radio's calibrated low power word there (c/common/mic.h mic_pa_ok),
     PACTL [7] on or off. So the PA goes from off to the radio's low power, never above it.
     REG_36 stays refused unkeyed and outside the gate, REG_37 always. tx_on's band lock adds
     222-225 MHz. 6 m stays receive only: the K6's low-pass filter is built for 2 m, so 6 m
     transmit waits for an outboard filter and then a harmonic check (Jeff 2026-12-25; mic.h
     MIC_AIR_6M).
     tx_hz(hz): the next tx_on keys on hz instead of the pager's own frequency (rx_hz), so a VFO
       transmits where it listens. hz must be inside tx_on's band lock: 0, -1 outside it (or a
       lean image), -2 while keyed. Each module run starts on rx_hz. The gate above follows the
       frequency keyed.
     ssb(KM_SSB_OPEN, ring, slots): the polar SSB player (c/common/ssbtx.h). The module fills
       ring->w[] with SSBTX_PAIR(REG_70, REG_36) (slots of them, a power of two, 16 or more) and
       moves ring->head; the core's mic interrupt writes one pair a sample, 8 kHz, with its own
       fast bus (about 7 us a write against fd_write's 100), REG_70 then REG_36. Every pair is
       checked on its way out: REG_70 tone 2 only (high byte 0), REG_36 within mic_pa_ok. The
       first that fails stops the player (ring->bad = 1) and nothing of it is written. An empty
       ring writes nothing (ring->dry counts the ticks), a tick that finds the core's driver on
       the bus waits for the next (ring->late). Needs tx_on inside the gate and the mic open (the
       player rides its interrupt, so mic samples and pairs keep step): 0, -1 not so (or a lean
       image), -2 open already, -3 the ring. The open clears head, tail and the counts.
       KM_SSB_CLOSE stops it; so do a mic close, tx_off and the module's return. The ring must
       stay the module's while it plays. A module that uses these declares K6_MODULE_LEVEL 21.
     level 22 (2026-12-26, 16 kHz GP0 mic capture & SSB SPI dedup): mic(KM_MIC_OPEN_16K, buf, n)
       opens the GP0 mic stream at KM_MIC_HZ_16K (16 kHz, 6000-cycle TIM15 compare) with a running
       1-pole DC blocker (alpha = 1/512, ~5 Hz corner; +-KM_MIC_FS full scale), while ssb()
       divides the 16 kHz interrupt by 2 to stay at 8 kHz and skips redundant REG_70 / REG_36 SPI
       writes when a word repeats the previous tick. KM_MIC_OPEN (0) stays 8 kHz with raw DC for
       existing callers. A module that probes api->level >= 22 and falls back to KM_MIC_OPEN may
       keep K6_MODULE_LEVEL 21 so one build serves both. */
  int (*tx_hz)(uint32_t hz);
  int (*ssb)(int op, ssbtx_ring_t *ring, uint32_t slots);
} k6_api_t;

/* A packed image (KM_F_LZ4): the header's code length (bytes 4-5) counts the packed body, which
   is the unpacked code length (u16 LE) and then one LZ4 block (lz4d.h) of that code; the tag
   covers the header and that body, so it checks before anything is decoded. The entry offset is
   into the unpacked code. Unpacking takes the block it unpacks in (km_unpack) to have this many
   bytes more than the unpacked image, and a byte more for every 128 packed ones, so that
   decoding in place never writes over bytes it has still to read (modem/lz4.py checks every
   stream it makes against the same layout). */
#define KM_LZ4_MARGIN 8u

#define KM_SOTTO_1200 0xA9u         /* sotto_play's codec: sotto 1200, 6-byte 40 ms slots */
#define KM_PLAY_RERUN 1u            /* sotto_play's flag: listen again after playback */
#define KM_FROM_MAX 10u             /* sotto_play's from: characters kept */

#define KM_SET_LIGHT 0
#define KM_LIGHT_MAX 7
#define KM_SET_LOCK 1               /* level 18 */
#define KM_SET_TOT 4                /* c/common/prefs.h PREF_TOT */
#define KM_LAMP_LIGHT 0             /* lamp(): level 18 */
#define KM_LAMP_FLASH 1
#define KM_SPK_OPEN 0               /* spk(): level 18 */
#define KM_SPK_PLAY 1
#define KM_SPK_CLOSE 2
#define KM_SPK_HZ 16000u
#define KM_MIC_OPEN 0               /* mic(): level 20 (8 kHz, raw DC) */
#define KM_MIC_READ 1
#define KM_MIC_CLOSE 2
#define KM_MIC_OPEN_16K 3           /* mic(): level 22 (16 kHz, 1-pole DC blocker) */
#define KM_MIC_GP0 1                /* mic(KM_MIC_OPEN*)'s source: c/common/mic.h MIC_GP0 */
#define KM_SSB_OPEN 0               /* ssb(): level 21 */
#define KM_SSB_CLOSE 1
#define KM_MIC_HZ 8000u
#define KM_MIC_HZ_16K 16000u
#define KM_MIC_FS 24000
#define KM_LOCK_MAX_S 120
#define KM_SET_SAVES 4

#define KM_GLYPH_COLS 6
#define KM_GLYPHS 8

#define KM_DATE(day, mon, yr) ((uint32_t)(day) | (uint32_t)(mon) << 8 | (uint32_t)(yr) << 16)
#define KM_DAY_MS 86400000u

#define KM_WF_TOP 21                /* lcd_wf's first pixel row */
#define KM_WF_ROWS 30

#define KM_FL_LO 0x0F0000u          /* the repeater table: fl_prog and fl_erase */
#define KM_FL_HI 0x100000u
#define KM_FL_READ_HI 0x200000u     /* fl_read: KM_FL_LO up to here */
#define KM_FL_ERASES 32u
#define KM_OB_LO 0x190000u          /* level 15: the FuSotto outbox, fl_prog and fl_erase too */
#define KM_OB_HI 0x1A0000u

#define KM_CAL_ADDR 0x10F000u
#define KM_CAL_BYTES 64u

/* A module's name, for the module list (the release plan, Jeff 2026-11-13; k6_lib.h kl_info):
   K6_MODULE_NAME("SURF") once in the source, up to 12 characters (the list shows A-Z, 0-9,
   space and - / .). module.ld puts the block first in the code, so the name sits at a fixed
   place in a library slot (slot + 16) and nothing has to be loaded to read it. */
typedef struct {
  char magic[4];                    /* 'K' '6' 'N' 'M' */
  char name[12];                    /* NUL padded */
} km_name_t;
#define K6_MODULE_NAME(s) \
  __attribute__((used, section(".k6name"))) const km_name_t k6_module_name = {{'K', '6', 'N', 'M'}, s}

/* REG 0x67 bits 8:1 = RSSI in dB above -174 dBm (as Aura's get_rssi) */
#define KM_RSSI_DBM(reg67) ((int)(((reg67) & 0x1FF) >> 1) - 174)

/* km_packet results */
enum {
  KM_NOT_MINE = 0,                  /* not a module packet: hand it to the pager */
  KM_CHUNK = 1,                     /* a new chunk stored */
  KM_DUP = 2,                       /* a chunk already held */
  KM_READY = 3,                     /* the last chunk: the module checks; km_run it */
  KM_BAD_CRC = -1,
  KM_BAD_CHUNK = -2,                /* chunk number or count out of range for the store */
  KM_BAD_HDR = -3,                  /* magic, ABI, API level, entry or length wrong */
  KM_BAD_TAG = -4,                  /* the SipHash tag doesn't check: not ours */
  KM_NO_KEY = -5,                   /* this build has no key: modules are off */
  KM_OLD = -6                       /* serial not newer than the last one run (a replay) */
};

typedef struct {
  uint8_t xfer, have, count, active;   /* transfer id, chunks held / expected, 1 while partway */
  int8_t last;                         /* the last km_packet result */
  uint8_t chunk;                       /* the last chunk number seen */
  uint16_t code_len;                   /* from the header, once the module checks */
  uint32_t serial;                     /* of the last module accepted */
  uint8_t reply;                       /* 1: this transfer's chunks came as 0xAE (reply wanted) */
  uint8_t tlm;                         /* telemetry parts the module's header asks for */
  uint8_t missing;                     /* chunks of this transfer not yet held */
  uint8_t pad;
} km_status_t;

/* The K6's report packet (KM_MAGIC_REPORT), L: 64 bytes, whitened with PN9 like every packet,
   CRC-16/CCITT-FALSE of bytes 0..61 in 62..63 (big-endian). De-whitened:
     0 0xAF   1 kind (KM_REP_*)   2 report seq (counts every report this boot)
     3 part   4 parts             (status = part 0; text parts 1..parts-1)
   kind STATUS:
     5 xfer  6 have  7 count  8 r (the last km_packet result, int8)
     9 state (KM_ST_*) in bits 0-3, and from the images of 2026-11-16 the rate ladder (k6_rate.h)
       above it: KM_RATE_D24 this image takes D/2400, KM_RATE_AT_D24 the K6 is on it now, bits
       6-7 why it last dropped back to F/1800 since the previous report (KR_WHY_*: 1 CRC
       failures, 2 silence, 3 no good packet after the switch). Reports go at F/1800 always
     10..13 serial (u32 LE, of the module once it checked)
     14..45 missing chunks: bit i of byte i/8 set = chunk i not held (resend it)
     46..51 the station's call, ASCII, NUL padded
     52..55 the module's return value (int32 LE)  56..59 ms it ran  60..61 stack_free (u16 LE)
   kind TEXT: 5..61 text (KM_TLM_PART bytes, NUL padded): the module's say lines, '\n' after each */
enum { KM_REP_STATUS = 1, KM_REP_TEXT = 2 };
enum { KM_ST_PARTWAY = 0, KM_ST_RAN = 1, KM_ST_REFUSED = 2 };
#define KM_RATE_D24 0x10u
#define KM_RATE_AT_D24 0x20u
#define KM_RATE_WHY_SHIFT 6

/* payload: the packet as received (whitened), len 64 or 128. arena: the message store. */
int km_packet(const uint8_t *payload, int len, void *arena, unsigned arena_bytes);
/* After KM_READY: run the module once and return what it returned (-100 if none is ready,
   or on a machine that can't run Thumb code). */
int km_run(void *arena, const k6_api_t *api);
void km_reset(void);                  /* drop a transfer partway */
int km_armed(void);                   /* 1 while km_run would run a module */
const km_status_t *km_status(void);
/* The report packets, whitened and ready for the chip's FIFO (64 bytes). status: from km_status
   and the chunks held; call: up to 6 characters. text: n bytes of tlm at part (1..parts-1). */
void km_report_status(uint8_t out[64], uint8_t seq, uint8_t parts, uint8_t state, const char *call,
                      int32_t ret, uint32_t ms, uint16_t stack_free);
void km_report_text(uint8_t out[64], uint8_t seq, uint8_t part, uint8_t parts, const char *text,
                    unsigned n);
/* For the SPI library (k6_lib.c): the tag check alone (0, KM_NO_KEY or KM_BAD_TAG), and arming
   km_run for a checked image already in the block (air 0: from the library, no serial check and
   no upload reply: k6_lib.h) */
int km_tag_check(const uint8_t *a, unsigned code);
/* Run the last module again (Jeff, 2026-11-10: a key re-runs it instead of a resend). The image
   that ran is still at a (the core keeps it until the store is wanted again); this checks its
   SipHash tag again (it covers the header, so the header's own checks hold from its arrival),
   so a module that wrote over its own code, or anything else that wrote into the block since,
   is refused, and arms km_run as a library load does (no serial check, no upload reply). A
   library image or a code page (byte 13 set) is refused. The code length, or KM_BAD_HDR (also:
   longer than cap) / KM_BAD_TAG / KM_NO_KEY. */
int km_again(const uint8_t *a, unsigned cap);
void km_arm(const uint8_t *a, int air);
/* Unpack the packed image img (KM_F_LZ4, its tag already checked; anywhere inside the cap bytes
   at a) in place to a: its header, the code, and a new tag over them under this radio's key,
   with KM_F_LZ4 cleared and the code length the unpacked one, so the image is an ordinary one
   from here on. The unpacked code length, or KM_BAD_HDR (doesn't fit, or doesn't decode to its
   length) / KM_NO_KEY. */
int km_unpack(uint8_t *a, const uint8_t *img, unsigned cap);
/* SipHash-2-4 (Aumasson and Bernstein), for the tag and the tests */
uint64_t km_siphash(const uint8_t key[16], const uint8_t *m, unsigned n);

#ifdef __cplusplus
}
#endif
#endif
