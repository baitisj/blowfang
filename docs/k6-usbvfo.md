# USB VFO on the K6

A simple, traditional VFO for upper sideband, as a RAM module (`c/k6/mod/usbvfo.c`, menu name
USB VFO). Asked for on 2026-12-25: "a K6 USB TRX module ... a simple traditional VFO which comes
up at 144.2 by default". USB VFO receives; USB TRX (`usbtrx.c`) is the same VFO with the transmit
half, on API level 21 (see [Transmit](#transmit)).

USB TRX is in the release library at slot 23, so MENU starts it with no cable. The slot was WSPR
IQ's, then USB VFO's (both 2026-12-25). `wspriq.c` and `usbvfo.c` still run over the cable.

## What it does

- It starts on 144.200 MHz in USB, whatever the radio was on.
- The receiver is the chip's own "USB": AF 5 at the zero IF (REG_3D 0), the AFC off, the
  narrowest IF filter, the squelch open and the speaker on (`c/common/bk_rx.inc`, as SURF's DSB).
  The local oscillator sits on the dial, so a voice 300-3000 Hz above the dial is heard as
  300-3000 Hz audio.
- It is really DSB: both sides of the dial fold into the audio
  ([k6-afsweep](k6-afsweep.md)). A station just under the dial is heard too. The open firmwares'
  "USB" has always worked this way, and on a quiet band it doesn't matter. True single-sideband
  receive on the K6 only exists through the GP0 IF tap (`ft8rx.c`). That tap is a 1-bit signal,
  limited to about -79 dBm, so it is too deaf for a VFO.
- It needs a level-6 image. On level 18 and later, the frequency is in the big font, and the
  title shows the battery.

## Screen

```
USB 2m           7.9V     mode, band, battery
144.200.00                the dial (MHz.kHz.10 Hz), big font
                          
STEP 100Hz  AGC           step, receiver gain
S7 -105dBm  ######        S-meter (S9 = -93 dBm, 6 dB an S-unit) and its bar
#STEP A/B:MODE *GAIN      keys, or a note
```

## Keys

| Key | What it does |
|---|---|
| UP / DOWN | dial one step up / down (held: repeats) |
| SIDE1 / SIDE2 | dial 10 Hz up / down, whatever the step |
| # | next step: 10, 50, 100, 500 Hz, 1, 5, 10, 100 kHz (starts at 100 Hz) |
| BAND | next band's calling frequency: 6 m 50.125, 2 m 144.200, 1.25 m 222.100, 70 cm 432.100 |
| 0-9, then * | type a frequency in MHz, * the point (`432*1` = 432.100); # or MENU tunes, DOWN deletes, EXIT drops it; 18-630 MHz |
| A/B | mode: USB, CW (listens 700 Hz under the dial: a carrier on the dial is a 700 Hz note), AM, FM |
| * | receiver gain: AGC, then fixed 0, -7, -12, -17, -22, -27, -33, -45 dB, then AGC |
| MENU | says the dial, mode and level on the serial port |
| PTT | "RECEIVE ONLY" (PA10 low for 50 ms). The transmitting build is USB TRX (`usbtrx.c`) |
| V/M | USB TRX only: the talk gate's settings, [below](#the-talk-gates-settings) |
| EXIT | leave |

Everything it changes (REG_47, 3D, 73, 43, 13, 7E, the squelch words, the speaker amp) is put
back when it leaves.

## Tests

`tests/test_k6_usbvfo.py` runs it on the emulated M0 with the real keypad matrix. The tests cover
the start on 144.200 in zero-IF USB, the step, side keys and step key, bands, typed frequencies and
the 18-630 MHz check, modes (CW tuned 700 Hz under), the gain key, PTT (and the cable's short
bytes not counting as PTT), a level-6 image's plain text, the stack, and putting every register
back.

## The talk gate's settings

V/M in USB TRX opens the settings screen the operator picked from three mock-ups (2026-12-26,
`c/k6/mod/gateui.h`). It draws the last second of the last over: the voice over the room's noise, 1
dB a pixel and 8 ms a column, and a bar under it while the transmitter was on. Talk the gate drops
is dotted, and line 5 says how much, in ms. Changing a value runs the same words through the gate
again, so the cut shows at once.

| Key | |
| --- | --- |
| UP / DOWN | change the value on line 1 |
| # | the next value: mute, easy reopening, reopen level |
| * | setting 1, 2, 3 and 1 again; 1 from CUSTOM. Let go within a second: held for 3 s it locks the keypad |
| PTT | an over with the values on the screen, then its words |
| MENU | save and leave |
| EXIT | the old values back, and leave |

The settings `*` steps through are [take 10's rungs](#ladder-take-10-on-the-two-stage-gate-2026-12-26).
Setting 2 is the home one, the operator's pick after that take:

| Setting | Mute | Easy reopening | Reopen level |
| --- | --- | --- | --- |
| 1 | 70 ms | until 200 ms | +6 dB |
| 2 (home) | 80 ms | until 250 ms | +5 dB |
| 3 | 110 ms | none | (+8 dB) |

Setting 0 (70 ms, 200 ms, +5 dB) keeps its name on the screen, but `*` skips it.

- **Mute:** 40 to 150 ms after a word, in 5 ms steps (home 80).
- **Easy reopening:** until 25 to 400 ms after the word, in 25 ms steps, or none (home 250).
- **Reopen level:** +5 to +8 dB over the room's noise inside that window (home +5); +8 after it.
- **Not live:** a screen redraw takes 20-40 ms and the voice needs its next slots every 4 ms. The
  levels are noted during the over and drawn after it. The pairs sent are the same with and without
  it (`tests/test_k6_gateui.py`).
- **Saved** in the last 416 bytes of the FuSotto outbox (0x19FE60), as 8-byte records. A save only
  programs the next blank one, so losing power during it leaves the save before it. The calibration
  record isn't touched. FUSOTX sending a recording over 74 s erases them, and so does a save after 52
  others; the first puts the gate back to its home values.
- **Room:** the module is 12,366 bytes and wants 4,152 bytes of scratch, so about 140 bytes of level
  21's 16,688-byte block are left.
- **On the radio:** loaded from the library on 2026-12-26 (k6-usbtrx-gate-install-c, 1,740 bytes of
  stack never used). The operator passed it the same morning ("Sounds good enough"). The keys, the
  saving and the lock are tested one by one only in the emulator (`tests/test_k6_gateui.py`).

## Transmit

Jeff's choice on 2026-12-25: the USB transmitter may key on 144-148, 222-225 and 430-450 MHz at
the radio's low power. Automated bench tests stay on 145.750 and 70 cm. 6 m stays receive only
(Jeff, later the same day): the K6's VHF low-pass filter is built for 2 m, so on 6 m the 2nd and
3rd harmonics (about 100 and 150 MHz) pass through it, and Tyler says 6 m needs a low-pass filter.
Once Jeff fits an outboard one, a short low-power 50.2 MHz carrier into a dummy load, measured on
the Pluto, decides whether 6 m opens.

The base before level 21 couldn't do it, for three reasons:

- A module can't write REG_36, the PA's level. SSB from this chip is polar: the frequency
  follows the speech's analytic signal (the FSK modulator held on its "one" side, with REG_70's
  gain setting the offset), and the envelope goes on the PA's level. The Mini sends it this way
  (`radios/uv5rmini/mod/fmssb.c`, `ssblive_core.h`) and so does Tyler's K6 (flux_radio PR 46).
- The level-20 mic gate lets the mic on the air only on 430-450 MHz and the 145.750 / 223.440 test
  channels.
- The module transmitter's band lock is 144-148 and 420-450 MHz, so 222-225 MHz is refused.

API level 21 (on the K6 since 2026-12-25) lifts all three, with the gate written in C
(`c/common/mic.c`):

- `mic_air_ok` takes 144-148, 222-225 and 430-450 MHz, each 10 kHz in from the band edge. 50-54
  MHz joins only in a build with `MIC_AIR_6M`, once a filter is fitted and the harmonic check
  passes.
- A module may write REG_36 while keyed inside that gate, and only at or below the radio's
  calibrated low power word, field by field (`mic_pa_ok`: APC target, driver gain, PA gain, and
  the reserved bit 6 only where the low word has it). REG_37 stays refused.
- `tx_hz(hz)` sets where the next `tx_on` keys, so the VFO transmits on its own dial instead of
  the pager's frequency. hz must be inside the module band lock, which now adds 222-225 MHz (not
  6 m). The gate follows the frequency keyed.

`tests/test_k6_mic_base.py` checks these from a level-21 module in the emulator: keying on 144.200,
223.440 and 432.100 with the pager on 440.850, the envelope taking 0x40D7 and 0xAAD7 but not a
higher APC or PA gain, REG_37 and unkeyed REG_36 refused, 425 MHz (inside the band lock, under the gate) keying with
the envelope still shut, and 50.200 refused.

### The SSB player

Two register writes a sample at 8 kHz don't fit through the API: `c/k6/mod/busprobe.c` (receive
only, run k6-busprobe-a, 2026-12-25) timed the image's `fd_write` at 102 us and `fd_read` at 99 us
on our K6. Its own bit-bang on the same pins (PB3 SCN, PB5 SCK, PB6 SDA) took 5.5 us a write with
no waits and 7.0 us with one spin, and all 256 words read back right at every wait.

So level 21 adds `ssb()`, a player in the base (`c/common/ssbtx.c`, `c/k6/ssbtx_k6.c`). The module
computes pairs of REG_70 (the FSK tone-2 gain: the frequency offset) and REG_36 (the envelope)
into a ring in its scratch; TIM15's 8 kHz mic interrupt writes one pair after each mic sample with
the fast bus (about 14 us a pair, 11 % of the CPU), so the voice in and the RF out keep step.
Every pair is checked on its way out: REG_70 must be tone 2 alone, and REG_36 must pass
`mic_pa_ok`. The first pair that fails stops the player, and nothing of it is written. The FD6818
driver (`fd6818.rs`) raises `fd6818_bus_busy` for each of its own transfers, and a tick that finds
it set waits for the next, so neither cuts the other's transfer in two. The player needs `tx_on`
inside the gate and the mic open; a mic close, `tx_off` and the module's return stop it.

Tests: `tests/test_k6_ssbtx.py` (the player's own bus decoded in the emulator: pairs in order,
nothing on an empty ring or a busy bus, a bad envelope stopping it), `tests/test_mic.py` (the
ring and its check on a PC), `tests/test_k6_mic_base.py` (the API from a level-21 module: one pair
every 125 us, refused unkeyed, with the mic closed and outside the gate).

### The frequency table

`c/k6/mod/fskhold.c` keys one low-power over on the pager's frequency and steps REG_70's tone-2
gain while the FSK modem holds one bit. Run k6-fskhold-b (2026-12-25, 440.850, the Pluto's carrier
trace) on our K6:

| gain | Hz over the plain carrier |
| --- | --- |
| 0 | 628 |
| 8 | 785 |
| 16 | 943 |
| 24 | 1096 |
| 32 | 1253 |
| 40 | 1565 |
| 48 | 1880 |
| 56 | 2193 |
| 64 | 2507 |
| 72 | 3132 |
| 80 | 3759 |
| 88 | 4387 |
| 96 | 5014 |

Each hold was steady to about 3 Hz peak to peak. The slope doubles every 32 gains (19.5, 39.2 and
78.3 Hz a step), the same shape as the Mini's BK4829 at 0.904 of its size. Above 96 the carrier left
the decoder's ±6 kHz window. The modem's output inverted at gain 64 put the carrier 2,511 Hz under
the plain one, the mirror of the 2,507 Hz over it.

The same table holds on 2 m and 1.25 m: `c/k6/mod/fskhold21.c` (level 21, `tx_hz`) on 145.750 and
223.440 (run k6-fskhold-2m-a) put every gain within 0.2 % of the 70 cm figures. Held one gain at a
time (`-D FH_STEP=1 FH_GMAX=47`, k6-fskstep1-a), every gain moves the carrier, about 20 Hz a step
to 31 and 40 above.

### The transmit half

`c/k6/mod/usbtrx.c` is `usbvfo.c` built with `usbtx.h` at level 21 (menu name USB TRX, about
12.3 KB with the talk gate's screen). On PTT, in USB only:

1. The pager's receiver settings back and a wide `tune`: the core keys in the bandwidth of the
   last tune (its `enter_tx` writes REG_43 from it), and narrow halves the transmitter's deviation,
   so every held-FSK offset (see "On the air" below).
2. `tx_hz(dial - 1200)`: the plain carrier sits 1200 Hz under the dial (Tyler's choice), so the
   voice goes out 300-2800 Hz over it, where the receive half hears it, and the phase can still
   be pushed back to 580 Hz under the dial when the voice needs it.
3. `tx_on`, REG_36 at its least for the modem's preamble, the FSK modem started at 1200 baud and
   its bit clock then slowed to 5 baud, so its 512 bits of ones outlast the over, then the mic.
4. Two mic samples a 250 µs slot through Tyler F. Carr's live SSB DSP (`c/k6/mod/ssb_live_dsp.h`,
   from flux_radio, MIT, unchanged) on his tables for the Orange K6, whose chip (FD6818, 0x4819)
   and low-power word (0xAAD7) are ours too, with this K6's held-FSK steps and our mic's levels
   (`c/k6/mod/usbtx_tables.h`, made by `tools/k6_usbtx_tables.py`). A complex band-pass makes the
   voice's analytic signal. Its phase is tracked slot by slot through the gain table, with each
   driver code's own phase shift taken off. Its level goes through a peak-riding gain control to
   his PA-loop planner: the APC target (REG_36's high byte, at most 88, where the 0x4819's power
   loop is steady) is smoothed with 2 ms of lookahead and the loop's lag undone, and the driver
   code is the one the modelled gate bias needs. REG_36 goes out 8 slots (2 ms) after the phase it
   belongs to, since REG_70 takes about 1.86 ms longer to reach the air. His DSP runs at 16 kHz,
   so each 8 kHz sample goes in twice; on a level-22 base the mic itself runs at 16 kHz. Each slot
   becomes two player pairs: the slot's gain in both, REG_36 changing in the second, half a slot after the gain (his module writes it 0.44 of a slot
   after). Every REG_36 word is cut to the radio's own low-power word read after `tx_on`, so no
   pair can fail the player's check.
5. On release, in a bench build only, AG7EW in CW (from the library the operator identifies by
   voice; a 700 Hz tone keyed by the envelope at the voice's loudest word,
   APC 88), the ring drained, everything closed and put back, and the receiver set up again.

Until 2026-12-25 the voice went through the Mini's live SSB core (`radios/uv5rmini/mod/ssblive_core.h`)
with an envelope table of this K6's own REG_36 words (APC target and driver code together, about
25 dB, k6-ladder-b and -d). Two tones a beat apart came out the same with that table and the
Mini's: the 0x4819's power loop low-passes REG_36 (about 4 ms in Tyler's model), so an envelope
has to be planned through a model of that loop, which is what Tyler's DSP does. His SSB works on
the Orange on 70 cm with its built-in mic. He has no 2 m curve for the 0x4819.

A bench build (`-D UV_TX_TEST=MS`) keys by itself MS ms after the start, sends AG7EW, then sends a
test tone (`UV_TX_TEST_HZ`, 1000 Hz) for MS ms in place of the mic, then AG7EW again. It needs no
hands or sound, and the cable can stay in.

`tests/test_k6_usbtrx.py` runs that build in the emulator. It keys 1200 Hz under 144.200, every
pair passes the gate at low power with no tick lost, AG7EW goes out first and last, and everything
is put back. The pairs, turned back into a carrier with the table, put the tone at 1000 Hz over the
dial, with the image more than 40 dB down. That model has no envelope and no radio, so the bench
decides the real figure.

If the base keys down in the middle of an over (its transmit timeout, docs/tx-timeout.md, or the
module's own ask running out), `tx_off` closes the mic and the player, and the player marks its ring
stopped (`bad = 2`), so the module stops waiting for room in it and says `TX: CUT (TIMEOUT)`.

### On the air

The level-21 base went on our K6 on 2026-12-25 (identify and battery gates, keyed CI bundle). All
runs at low power with AG7EW first and last, the Pluto recording.

1. 145.749 dial, 400 Hz test tone (k6-usbtrx-flash21-a): a clean upper sideband (image 58 dB down,
   carrier 52 dB down), but the tone and the CW ID landed at 0.48-0.49 of their offsets over the
   plain carrier.
2. Hunting that down: the table is the same on every band (above); rewriting REG_70 at 8 kHz
   through `fd_write`, alternating gains, the 1200-then-5 baud start and the open mic all land on
   the table (`c/k6/mod/fskrw.c`, `fskmic.c`, `fskhold.c -D FH_BAUD=1200 FH_THEN5=1`; runs
   k6-fskrw-a, k6-fskmic-a, k6-fsk1200-a). Through `usbtrx`, the player's held gains came out at
   0.486-0.499 of the table at every gain, and so did `fd_write`'s own gain with the player's
   ring dry (`-D UV_TX_HOLD`, runs k6-ssbhold-a to -d). The cause was the receiver's narrow
   `tune` before keying, above.
3. With the wide tune (k6-usbtrx-tx-e): the 400 Hz tone at 434 Hz over the dial, CW at 707, image
   54 dB down, carrier 69 dB down. Sidebands at ±125 Hz (the 64-sample block rate), 27 dB down,
   were also in the emulator for a tone between FFT bins and none for one on a bin: the band edges
   cut a leaking tone and the cut wraps around the block, which the window after the FFT alone
   didn't hide.
4. With `SL_SQRT_WIN` (k6-usbtrx-tx-f): the tone at 422 Hz over the dial, the ±125 Hz sidebands 38
   and 46 dB down, image 54 dB down, carrier 66 dB down.

5. The transmit timeout (k6-usbtrx-tot-a, base c55aa22 with main's timeout): an over asked for
   7 s through the player was cut at 7 s (6.84 s on the Pluto), and the module said `TX: CUT
   (TIMEOUT)` and put everything back.

### Tyler's planner on the air (2026-12-25)

All at low power with AG7EW first and last, the Pluto recording, read from the runner's
`iqslice` (8 kHz, int8, so about 45 dB of range).

1. 70 cm, 440.850 dial, his Orange tables as they are (k6-usbtrx-plan-a): the carrier pulsed, on
   about 2 ms then 24 dB down for 6 ms, about 128 Hz over. A single tone had sidebands at ±128 Hz
   only 3.6 dB down, and the CW ID (one fixed REG_36 word, APC 88) had them 8 dB down.
2. Fixed words, 400 ms each (`-D UV_TX_LADDER=4`, k6-usbtrx-steady-a): on 70 cm APC 88 and 65 pulse
   by about 24 dB whether the player or `fd_write` writes REG_36, and the low word's own APC (0xAA)
   is steady. On 2 m (145.749) all of them are steady.
3. 70 cm APC sweep at driver code 0xD6 (`-D UV_TX_LADDER=2`, k6-usbtrx-pamap-a): steady up to 60
   (about 21 dB under the low word's level) and from 110 (3.5 dB under), swinging from 70 to 100.
   Tyler's Orange is steady to 88, his 0x4829 to about 80 and from 150 (swinging at about 210
   Hz). So 70 cm stops at APC 60 here.
4. 2 m PA model (`-D UV_TX_LADDER=5`, his `ssb_pa_dyn.c` sequence, k6-usbtrx-pamap-a), fitted by
   `tools/k6_pa_fit.py` (`tools/k6_pa_models/2m.json`): the driver codes all within 3 dB of each
   other, APC 50 to 170 covering 45 dB. 2 m sends one code and the APC alone carries the voice, as
   on his 0x4829. The first fit took its timing from the best match to a smoothed APC, as his
   `pa_fit.py` does, which put the loop's lag into a fixed shift and gave a loop filter of 0.41 ms,
   about 8 times too fast. Timed from the marker's falling edge instead (PACTL off takes the
   carrier down at once, where the climb at its start is the loop's own) and offset by the best
   miss, it is 2.6 ms (his 0x4819: about 4 ms), 4.2 dB rms miss.
5. 2 m single tone (k6-usbtrx-tone2m-a, -fit2m-b): 1000 Hz 31 dB over everything else (his 2 m:
   29 dB), the other sideband 78-83 dB down, the envelope steady to 0.2 dB.
6. 2 m near two-tone, 1000 and 1100 Hz, tones over everything else in -3 to +4 kHz:

   | model | `SL_LATE` 10 | 8 | 6 | 4 | 2 | 0 |
   |---|---|---|---|---|---|---|
   | first fit, no clip (k6-usbtrx-sweep2m-b) | 1.1 dB | 2.7 | 4.2 | | | |
   | refit (k6-usbtrx-fit2m-b, -fsk-a) | 5.0 | 5.8 | 6.8, 7.0 | 8.1 | 9.1 | 9.5 |

   With the refit the planner drives the APC from 54 to 170 through each null, but on air the
   envelope still dips only 4.5 dB, and its null came 14 samples (1.75 ms) after the phase flip at
   6 slots, 18 at 8 and 24 at 10. So 2 m sends REG_36 with no delay (`SL_LATE_2M` 0); 70 cm keeps
   his 8. At 0 slots, without his 6 dB clip on the planner's top (`SL_CLIP_2M` 0), it is 16.4 dB,
   products 24 dB down (k6-usbtrx-late0-a, two runs at 9.6 with the clip), so 2 m has no clip. The K6's RF offset drifts 95-115 Hz from run to run (and the 8 kHz tick runs about 225
   ppm slow), so the scoring finds the offset from the tones first; an earlier script that
   assumed 103 Hz had LATE 8 looking best.
7. 2 m far two-tone, 700 and 1900 Hz: about 0 dB in every run, the upper tone 7.7 dB down. The
   emulator's commanded phase alone (no envelope, the power loop can't follow a 1200 Hz beat)
   gives 7 dB, the upper tone 6.4 dB down. On air the extra loss is the tones wandering by about
   ±12 Hz over tenths of a second (a single tone holds to ±0.3 Hz, the near two-tone ±4 Hz). The
   carrier's frequency doesn't move with the APC held (`-D UV_TX_LADDER=2`, k6-usbtrx-late0-a: APC
   0 to 170, all within 1 Hz).
8. REG_70 itself is exact and fast (`-D UV_TX_LADDER=6`, k6-usbtrx-fsk-a): square waves between
   two gains held 1 to 40 ticks, and one- or two-tick pulses, all come out at the mean frequency
   the held steps give, within 2 Hz, and a step settles within a sample.
9. Every frequency came out about 0.7 ppm high against the Pluto (310 Hz on 70 cm, about 100 Hz on
   2 m), the held steps exactly as measured. Which of the two is off is not known.

10. With REG_36 held (`-D UV_TX_FIXED_WORD`, k6-usbtrx-phase-a) the far two-tone is the same (0.1
    dB, the same wander) and the near one 6.2 dB, a phase-only two-tone's 6.3: the wander is in the
    phase path's own output on this pattern, not the power loop. Not found yet; the near two-tone
    and single tones don't show it.

### The voice take

`-D UV_ARM=S` builds USB TRX armed (`c/common/arm.h`, cable in): STARTING for `UV_ARM_AFTER_MS`,
then `USB VOICE / ARMED / PRESS HOLD * 3S, KEY` for up to S seconds. Any key is the go; line 5
then says `PULL CABLE,PTT TALK` until the first over. A job runs it with `mod.run` for 20 s, a
cable logger appending to `k6mod.log`, then `arm` until the go, and the Pluto records 120 s
decoded by `usbwav`, whose WAV stays on hamlet. `UV_ARM_DTMF=1` makes DTMF 1 a go too, for a
hands-free rehearsal (k6-usbtrx-voice-rehearse-a: armed, Pluto's DTMF go 5 s later, the over
recorded). An over is cut at 63 s (the base's transmit timeout).
**Why the armed take failed with an operator (2026-12-25).** The go travels over the cable, but
the mic works only with the cable out (project rule "Cables kill the mic"). The operator pulled
the cable first, so the runner never saw the go, and two takes recorded nothing. The Pluto (stub
on RX, gain 0) also heard nothing in one take, although the IC-7100 heard the K6 fine; at gain 30
it hears the K6 clearly. Takes since then record continuously on the IC-7100's receive audio
(runner step `ic7100.rec`, PR #620) from before the first over until after the last one. The
Pluto sends AG7EW in CW at the start, so the operator hears that recording is running, and
`wavstats` finds the overs by level afterwards. A triggered recorder (30 s ring, a level rise
over a rolling 5 s, the ident in the operator's first pause) is next: `tools/bench_voicetake.py`
and its tests, not wired into the runner yet.

### Hiss and the gain settings (2026-12-25)

The operator reported heavy hiss while PTT was held, an unintelligible voice, full output even
for quiet speech, and output that seemed to fall at the loudest speech.

**The mic's levels.** After each over the module says
`usbvfo mic n= p10= p50= p90= p99= top=`: the 4 ms blocks' mean |x - the block's mean|, in dB
under 32768 (1.5 dB steps), repeated every 10 s for 15 minutes so that a cable logger hears it
once the cable is back. The block mean must come off: the stream rests at +150..+315, and before
the fix every percentile read the rest (-42 dB). One 13.6 s over at the base's REG_7D:

| p10 | p50 | p90 | p99 | top |
| --- | --- | --- | --- | --- |
| -64 | -60 | -46 | -36 | -12 |

With the cable in (the mic dead), the floor reads p50 -64 and p99 -60. So the voice is quiet: it
stands only about 28 dB over the converter's floor and peaks about 33 dB under full scale. On
the DSP's level scale (a host model, `ssb_live_dsp.h` with our tables), a block of mean |x| m
reads about 170.8 + 20 log10(m / 32768) dB. That puts the hiss at about 107-111, most speech at
120-135, and the peaks up to 159. The old gate (`SL_QUIET` 134.1 dB) sat inside the speech and
chopped quieter syllables, while the gain control's floor (`SL_PEAK_MIN` 141) let it lift
everything over about 111 dB towards full output.

**The 2 m chain is monotonic.** `-D UV_TX_TEST_RAMP=1` steps the test tone down 6 dB every 2 s,
from 0 to -48 dB and round again. k6-usbtrx-ramp2m-a (Pluto at gain 30, `carrier` decoder):

| tone in | 0 to -30 dB | -36 | -42 | -48 |
| --- | --- | --- | --- | --- |
| out | 0 to -1 dB | -4.4 | -15.3 | -23.1 |

No step comes out weaker than a quieter one, so the "louder came out weaker" impression is not
the PA's map. The likeliest causes are the gain control releasing after a loud peak (10 dB/s) or
the gate. The gain control holds the output at full over 30 dB of input, and **the floor is only
23 dB down** (APC 0x36 on 2 m). Between words, the mic's hiss went out there the whole time PTT
was held.

**Fixes in this build:**
- **The PA hush (`-D UV_HUSH=Q8 dB`).** After 300 ms with the input's level (`near`) under it,
  REG_36 goes to 0x0040 (APC 0, the driver at its least, the ladder probe's off word) until the
  level rises. The ring puts the voice 32 ms behind, so the PA is back before the voice reaches
  the air. k6-usbtrx-ramp2m-hush-a (`UV_HUSH=30720`, 120 dB): at the -48 dB step the carrier
  dropped under the Pluto's floor (-78 dB) and came back at full on the next 0 dB step.
- **Mic sensitivity.** `UV_MIC_GAIN` (default 31) puts REG_7D [4:0] at 31 while keyed and puts
  the base's back after (docs/k6-mic-probe.md "micgain": 0 to 31 is about +15 dB). The module
  says the base's value at each over (`usbvfo 7d gain=`).
- **The settings ladder (`-D UV_LADDER=1`).** Each over takes the next rung, and the screen says
  `DONE, NEXT RUNG n`:

| Rung | `SL_QUIET` | `SL_PEAK_MIN` | REG_7D | hush |
| --- | --- | --- | --- | --- |
| 0 | 134.1 dB | 141 | the base's | off |
| 1 | 134.1 | 141 | 31 | off |
| 2 | 124 | 138 | 31 | 120 |
| 3 | 118 | 134 | 31 | 116 |
| 4 | 112 | 130 | 31 | 118 |

  The DSP's `SL_QUIET` and `SL_PEAK_MIN` read the over's knobs (`uv_knobs_t`, right after the
  `sl_t` in the module's scratch) through macros, so Tyler's file is unchanged.

**The operator's verdict (2026-12-25, IC-7100 recording).** Overs 3, 4
and 5 sounded best, which are rungs 2, 3 and 4 if the overs were counted from 1. But there was
"tremendous noise" while talking. The hush only covers the pauses, so the next questions are the
noise under the voice itself:
- the converter's own floor against a speaker at a normal distance;
- whether more REG_7D, or an MCU-side gain before the DSP, lifts the voice over that floor;
- whether the gain control's 30 dB of compression should shrink, for example `SL_COMP` and
  `SL_BOOST`, or a higher `SL_PEAK_MIN`.

### Forensic findings on `ladder7100.flac` & fixes (`fix/k6-usbtx-mic-hush`)

50 ms frame-by-frame analysis of `k6-usbtrx-ladder-flac-b/files/ladder7100.flac` and
`k6-usbtrx-ladder-jeff-c/files/k6mod.log` isolates **three compounding root causes** behind the
"lots of static at the end of the word" and background hiss (meanwhile, voiced speech itself
already measures **31–37 dB** harmonic-to-noise ratio inside vowels, e.g., Round 4 `"four"` at
`169.08–169.24 s`: `-39.0 dB/Hz` peak vs `-75.9 dB/Hz` median in `300–1500 Hz`):

1. **`REG_7D = 31` moved the GP0 mic stream by 0 dB — analog PGA `REG_18` was never set.**
   `k6mod.log` with `REG_7D = 31` read `p10=-64 p50=-60 p90=-46 p99=-40 top=-12`, identical to
   `voice-jeff-f` without `REG_7D = 31`. `REG_7D` is digital TX-DSP gain *downstream* of the 1-bit
   GP0 sigma-delta tap (`REG_34 = 12`). On this radio `REG_18` sits at `0x4525` (`k6-gp0diag-b`),
   leaving the analog mic PGA ahead of the 1-bit converter starved so speech sits only 14–20 dB
   over the `-60..-64 dBFS` converter floor.
2. **`UV_HUSH_HANG` (300 ms) + `-23 dB` 2 m PA floor + IC-7100 AGC = full-volume post-word static.**
   In Round 4 (`166–170.5 s`), every spoken digit (`"1"`–`"5"`) is followed immediately by a
   **300–350 ms blast of `-21.0..-21.6 dBFS` bandpass-shaped white static** (peaking at
   `1000–2000 Hz`, `-53.2 dB/Hz` — literally as loud as speech!) before `UV_HUSH` drops `REG_36`
   to `0x0040` and audio slams to `-80 dBFS` (followed by ~200 ms IC-7100 AGC release back to
   `-35.6 dBFS`). Because 2 m `sl_map_2m` floors at `APC = 58` (`-23.1 dB`), the close-range
   IC-7100 AGC immediately amplifies that `-23 dB` phase-modulated mic-noise floor by `+23 dB`
   for the entire 300 ms hang.
3. **Upward compression (`SL_BOOST = 3840`, +15 dB) pumps word endings right before the gate.**
   As `s->near` falls below `s->peak` at the end of a word, `((peak - near) * SL_COMP) >> 8` adds
   up to `+15 dB` of upward gain *before* `s->near` crosses `SL_QUIET`, actively boosting breath
   and converter hiss into the word tail.

**Patched directly in `c/k6/mod/usbtx.h` and `tools/k6_usbtx_tables.py`:**
- **`UV_MIC_PGA` (default `0xF807u`):** saves `REG_18` in `UV_TX_REGS`, ORs `UV_MIC_PGA` while
  keyed (matching Tyler Carr's 0x4819 setup in [k6-mic-probe.md](k6-mic-probe.md)), logs the
  base's `REG_18` at key-up (`usbvfo 7d gain=.. r18=..`) and repeats `usbvfo r18=XXXX->YYYY 7d=..`
  beside `usbvfo mic` every 10 s after an over (so cable-out takes still record it), and restores
  `REG_18` after `tx_off`.
- **`UV_TX_MUTE_AF` (default `0`, opt-in `-D UV_TX_MUTE_AF=1`):** saves/restores `REG_50` and
  optionally sets bit 15 (`0x8000`, TX audio mute) while keyed.
- **Fast PA hush + 16 ms APC ramp + out-of-band carrier park:** enables `UV_HUSH` by default
  (`29696`, 116 dB), cuts `UV_HUSH_HANG` from `1200` slots (`300 ms`) to `200` slots (`50 ms`),
  adds a `64`-slot (`16 ms`) linear APC ramp-down (`UV_HUSH_RAMP`) before `UV_HUSH_WORD`
  (`0x0040`), and parks `REG_70` at `UV_HUSH_GAIN = 0` (`+628 Hz` above plain carrier = `-572 Hz`
  below the `1200 Hz` USB dial, completely outside the USB receiver passband) during the ramp and
  hush so mic noise stops FM-modulating the decaying carrier tail.
- **Tunable `SL_COMP` / `SL_BOOST` / `SL_FADE`:** wrapped in `#ifndef` in `usbtx_tables.h`
  (defaults unchanged; `ssb_live_dsp.h` untouched) and wired `SL_BOOST` + `REG_18` into the new
  5-rung `-D UV_LADDER=1`:

| Rung | `SL_QUIET` | `SL_PEAK_MIN` | `REG_7D` | hush | `REG_18` OR | `SL_BOOST` | What it isolates |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 118 dB | 134 | 31 | 116 dB | `0` | 15 dB | Fast 50 ms hush + 16 ms ramp + `-572 Hz` carrier park alone (vs. 12-25 Rung 3) |
| 1 | 118 dB | 134 | 31 | 116 dB | `0xF807` | 15 dB | Adds `REG_18` analog mic PGA (measure `+dB` jump in `usbvfo mic`) |
| 2 | 126 dB | 144 | 31 | 124 dB | `0xF807` | 6 dB | Tuned for ~`+10 dB` hotter mic + gentler upward boost |
| 3 | 134 dB | 150 | 31 | 132 dB | `0xF807` | 6 dB | Tuned for ~`+18 dB` hotter mic |
| 4 | 126 dB | 144 | 31 | 124 dB | `0xF807` | 0 dB | Zero upward compression (natural dynamic range, zero tail pumping) |

### Recommendations for Claude's Next Bench Run

1. **Run the updated 5-rung ladder (`-D UV_LADDER=1`) on 145.750 MHz with both Pluto IQ and IC-7100 audio:**
   - Check `usbvfo mic` + `usbvfo r18=4525->fd27` after plugging the cable back in: confirm `p90`/`p99` jump
     significantly above `-46/-40 dBFS` relative to `p10`/`p50`.
   - Compare **Rung 0** against `ladder7100.flac` Round 4: the `300 ms` full-volume static tail
     after each word should collapse to `<= 50 ms` and vanish smoothly without a click.
   - Compare **Rungs 1–4** on both the **Pluto AGC-free `voice.wav`** and the **IC-7100 recording**
     to pick the winning `(SL_QUIET, SL_PEAK_MIN, UV_HUSH, SL_BOOST)` defaults for `REG_18 |= 0xF807`.
2. **Verify `REG_50` bit 15 (`-D UV_TX_MUTE_AF=1`):** run a quick `UV_TX_TEST=1500` tone check on
   Pluto to confirm `REG_50 |= 0x8000` leaves `REG_70` FSK-hold offsets intact while guaranteeing
   the FM voice modulator is muted when `REG_18` is hotter; if clean, flip `UV_TX_MUTE_AF` default
   to `1`.
3. **Probe 2 m PA floor below `APC = 58` (`-23 dB`):** inspect `UV_TX_LADDER=2` (`APC 0..60` in
   fine steps) and driver codes `< 0xD7` at `APC = 58` on 2 m. If monotonic steps exist between
   `-23 dB` and `-45 dB`, extending `sl_map_2m` downward removes the 55 dB cliff between
   `SL_REST_APC` and `0x0040`, cutting inter-syllable noise even further without hard gating.
4. **Optional 2 m frequency trim:** Jeff tuned `+60 Hz` (`145.750.06`, matching the `+0.7 ppm`
   offset noted in item 9 above); once voice quality is locked in, trim `UV_TX_DIAL_HZ` or apply
   the radio's crystal calibration offset so USB lands dead-on `145.750.00`.


### Ladder take 2 on `fix/k6-usbtx-mic-hush` (2026-12-26)

Job k6-usbtrx-ladder-gemini-c ran the five-rung ladder above (build 590cc73, 145.750 MHz,
the operator talking with the cable out). It recorded with the runner's new `voice.take` step
(PRs #627 and #629): a 30 s ring, the trigger on the operator's level rise (02:21:18Z; baseline
-35.9 dBFS, threshold -29.9), the Pluto's AG7EW ident in the first pause 6 s later, and DONE
after 90 s of quiet. The IC-7100's receive audio is `take7100.flac` (413 s) in the job's results
on the jobs branch.

**What the numbers say:**
- **REG_18's preamp works.** On the last over (a REG_18 rung, `r18=4525->fd27`) the mic read
  `p10=-61 p50=-51 p90=-36 p99=-31 top=-10`, against `-64/-60/-46/-40/-12` on take 1. Speech rose
  9 dB and the floor 3 dB, so the voice gained about 6 dB over the converter's floor.
- **The top of the voice is still buried.** On the IC-7100 (`wavstats`, talk vs pause, by
  1/3 octave), talk stands 19-21 dB over the pauses at 315-630 Hz but only 9 dB at 2 kHz and
  0.8 dB at 2.5 kHz (take 1: 11.3 and 5.4 dB). Most consonant energy lives in that band. The
  pause spectrum is the receiver's hiss under its AGC, rising with frequency up to the
  passband's edge (-13 dBFS at 2-2.5 kHz). So the talk spectrum falls off above 1 kHz while the
  noise rises. Take 2's talk is 2-5 dB lower than take 1's from 0.8 to 2.5 kHz.
- **The operator's verdict:** the best stretch was at 45 s in the recording, "but it all sounds
  pretty horrible." The overs map onto the recording like this. The first voice is the
  trigger at 29.5 s (over 1, rung 0). The stretch at 37.3 s is the Pluto's ident, a single tone
  at about 620 Hz carrying 84% of the energy. The next voice is 45.5-54.0 s (over 2), so the
  best one is most likely **rung 1**: Gemini's rung 0 settings (gate 118 dB, gain floor 134,
  hush 116 dB, `SL_BOOST` 15 dB) with the REG_18 preamp on. The rungs with the gentler boost
  (2-4) did not sound better. Intelligibility is still the problem, so the hiss and tail fixes
  are not enough.

**Questions for the next round:**
- Where does the 1-3 kHz loss come from: the mic and converter path, the DSP's 13107 window and
  tables, or the PA's AM-PM on 2 m? A test tone swept 300-3000 Hz through `UV_TX_TEST` (no mic),
  heard on the Pluto, separates the transmit chain from the mic.
- Pre-emphasis, for example +6 dB/octave from 1 kHz, before the DSP.
- A Pluto I/Q capture beside the IC-7100. The IC-7100's AGC shapes both the pauses and the
  word tails.

### Audit vs. `flux_radio` & wideband/settle/hush fixes (`fix/k6-usbtx-wideband-settle`)

Comparing `take7100.flac` and Blowfang's K6 USB TRX against Tyler F. Carr's `tcarwash/flux_radio`
(at `2f5ac7f`, MIT) isolated four concrete causes behind Take 2's muffled, noisy audio:

1. **300–2100 Hz brick-wall FIR (`SL_WINDOW = 13107`):** `tools/k6_usbtx_tables.py` copied
   `sl_ci`/`sl_cq`/`SL_WINDOW = 13107` verbatim from `flux_radio/c/k6/mod/ssb_usb_tables_4819.h`,
   which was accidentally built with `--hi 2100` (unlike `ssb_usb_tables.h`'s 300–2800 Hz filter,
   `SL_WINDOW = 7373`). That filter attenuated `2.1 / 2.2 / 2.4 / 2.6 kHz` by
   `-6.0 / -13.8 / -56.6 / -83.5 dB` (`-7.8 / -15.7 / -58.9 / -86.3 dB` with 8 kHz I&D + ZOH),
   directly causing PR #631's `0.8 dB` SNR cliff at `2.5 kHz`.
2. **0 ms mic bias settle:** `flux_radio/c/k6/mod/ssb_live.c` turns the mic converter on before the
   100 ms FSK setup and waits another 40 ms (`SL_SETTLE_US`, ~140 ms total). `usbtx.h` opened the
   mic after `uv_fsk_hold()` with 0 ms settle, ingesting the `-10 dBFS` (`161 dB`) turn-on step
   (`top=-10` vs `p99=-31` in `k6mod.log`), blasting 450–700 ms of full-volume key-up static
   (`45.50–46.20 s` in Over 2, `82.30–82.75 s` in Over 5) and latching `s->peak` +21 dB high for
   the first ~2 s of every over.
3. **Slow hush decay (`SL_FADE = 6`) + hot 2 m PA floor (`APC = 59`):** `t->sl.near` decays at
   `93.75 dB/s` (`256 ms` + `50 ms` hang = `306 ms` from `140 dB` to `116 dB`), so hush never
   fired once in Rung 1's 100–250 ms inter-word gaps; raising `hush` to `132 dB` (Rung 3) chopped
   consonants instead. Meanwhile, `2m.json` + `SPAN = 25` floored 2 m at `APC = 59` (`-23.1 dB`),
   which close-range IC-7100 AGC lifted back to full speech volume, even though `pa2m_slice.json`
   already measured `APC = 54` (`0x36`, `ssb_live_dsp.h`'s existing floor clamp) at **`-41.6 dB`**
   median.
4. **8 kHz mic sampling + ZOH repeat (deferred to base firmware):** `flux_radio` samples GP0 at
   16 kHz (`GT_STEP = 6000`) with a DC blocker so rising 4–8 kHz sigma-delta noise is rejected by
   the FIR; Blowfang's 8 kHz `mic_k6.c` aliases 5.2–7.7 kHz noise into 300–2800 Hz and adds
   `-3.1 dB` ZOH/I&D droop at `2.6 kHz`.

**Patched in `tools/k6_usbtx_tables.py`, `c/k6/mod/usbtx_tables.h`, and `c/k6/mod/usbtx.h`:**
- **Full 300–2800 Hz FIR (`SL_WINDOW = 7373`):** replaced `SL_CI`, `SL_CQ`, and `SL_WINDOW` with
  Tyler's 300–2800 Hz taps (`ssb_usb_tables.h`, `0.0 dB` at 2400 Hz, `-0.3 dB` at 2600 Hz).
- **2 m PA floor lowered to `APC = 54` (`-41.6 dB` median):** anchored `sl_map_2m` below `-25 dB`
  using `pa2m_slice.json` (`-30 dB -> 58`, `-40 dB -> 54`, `SPAN = 35`, `SL_REST_APC = 54`),
  keeping `>= -25 dB` and `ssb_live_dsp.h` unchanged.
- **150 ms mic bias settle (`UV_MIC_SETTLE_MS = 150`):** discards the first 1200 GP0 samples after
  `KM_MIC_OPEN` while the PA stays muted, and starts live-mic overs already hushed (`0x0040`) so
  key-up is silent until voice begins.
- **Fast relative + absolute hush (`UV_HUSH_REL = 26 dB`):** triggers the 50 ms hang + 16 ms ramp
  whenever *either* `s->near < k.hush` *or* the instantaneous band-limited slot level drops more
  than 26 dB below `s->peak` (~3 ms detection, reaching `0x0040` in ~69 ms instead of 306 ms).
- **Optional 1-pole pre-emphasis (`UV_PREEMPH`, `y[n] = x[n] - x[n-1]/2`):** default `0`; tested
  in `-D UV_LADDER=1` to offset 8 kHz ZOH droop and lift 1–2.8 kHz consonants.
- **FSK hold & register alignment:** `REG_58 = 0x00E1`, `REG_59 = 0x0808` (33 words, `REG_5D = 0x4100`,
  100 ms settle), `REG_72 = 0x0020`, `REG_7D = 0` (digital FM voice gain muted while `REG_18 |= 0xF807`
  runs hot), and `REG_50` left untouched (`REG_50` bit 15 also silences the FSK path per
  `flux_radio/c/k6/mod/ssb_live.c:331`).

**Take 3 bench ladder (`-D UV_LADDER=1`, all rungs with `REG_18 |= 0xF807`, `REG_7D = 0`,
300–2800 Hz FIR, 150 ms settle, `APC = 54` 2 m floor):**

| Rung | `SL_QUIET` | `SL_PEAK_MIN` | `hush` | `preemph` | `SL_BOOST` | What it isolates |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 118 dB | 134 | 116 dB | off | 15 dB | Direct upgrade of Take 2's best rung 1 (wideband + settle + fast hush + `APC=54`) |
| 1 | 116 dB | 134 | 114 dB | **on** | 15 dB | Adds `+6 dB/oct` 1-pole pre-emphasis (`x[n] - 0.5*x[n-1]`) |
| 2 | 116 dB | 136 | 114 dB | **on** | 6 dB | Pre-emphasis with gentler upward compression |
| 3 | 116 dB | 136 | 114 dB | off | 6 dB | Flat 300–2800 Hz with 6 dB boost (A/B vs. rung 2) |
| 4 | 116 dB | 136 | **off** | **on** | 6 dB | Tests `-41.6 dB` `APC=54` 2 m PA floor alone without hard hush |


### Ladder take 3 on `fix/k6-usbtx-wideband-settle` (2026-12-26)

Job `k6-usbtrx-ladder-wb-a` (module built from `c60ffc7`, `-D UV_LADDER=1`, 145.750 MHz USB),
recorded by the runner's `voice.take` on the IC-7100: trigger 04:14:00Z, Pluto ident 04:14:03Z
to 04:14:16Z (two copies of AG7EW, 34.1-40.9 s and 43.1-46.6 s in the recording), 270 s in all.
The recording is `results/k6-usbtrx-ladder-wb-a/files/take7100.flac` on the jobs branch.

- **Which over is which rung.** There are 17 voice stretches: the trigger at 29.5 s and 16 more
  from 51.5 s, one per key-up about every 8 s. The rung lines weren't logged (cable out), but
  pre-emphasis gives it away: the 2-2.8 kHz band minus the 0.3-0.8 kHz band is -7.5 to -9.5 dB
  on the flat rungs and -2.6 to -5.7 dB on the pre-emphasised ones, and that repeats every five
  overs starting with the trigger. So the trigger is rung 0 and over k is rung (k - 1) mod 5.
- **The 2.5 kHz cliff is gone.** Talk over pause, whole take, by band:

| Band (Hz) | Take 2 | Take 3 |
| --- | --- | --- |
| 250-400 | 19.6 dB | 14.7 dB |
| 400-630 | 19.2 dB | 17.3 dB |
| 630-1000 | 14.8 dB | 16.2 dB |
| 1000-1600 | 11.8-11.9 dB | 8.9-10.6 dB |
| 1600-2000 | 11.1 dB | 9.4 dB |
| 2000-2250 | 5.3 dB | 9.5 dB |
| 2250-2500 | 0.3 dB | 11.4 dB |
| 2500-2800 | -1.0 dB | 6.9 dB |
| 2800-3150 | 1.2 dB | 8.0 dB |

- **By rung** (2-2.8 kHz talk over the between-over floor, and the tilt above):

| Rung | Overs | 2-2.8 kHz over floor | 2-2.8 kHz minus 0.3-0.8 kHz | 0.3-0.8 kHz over floor |
| --- | --- | --- | --- | --- |
| 0 flat, boost 15 | 1, 6, 11, 16 | 6.1-8.4 dB | -7.5 to -9.5 dB | 17.0-17.3 dB |
| 1 pre-emph, boost 15 | 2, 7, 12, 17 | 8.7-10.6 dB | -2.6 to -5.7 dB | 14.5-15.8 dB |
| 2 pre-emph, boost 6 | 3, 8, 13 | 9.0-10.0 dB | -4.2 to -5.2 dB | 15.2-15.6 dB |
| 3 flat, boost 6 | 4, 9, 14 | 6.1-7.7 dB | -7.6 to -9.5 dB | 16.8-17.1 dB |
| 4 pre-emph, no hush | 5, 10, 15 | 8.6-10.8 dB | -3.1 to -6.7 dB | 14.7-16.7 dB |

- Pre-emphasis buys about 3 dB of signal over the floor at 2-2.8 kHz and costs about 2 dB at
  0.3-0.8 kHz. The boost (15 dB against 6 dB) changes little in these numbers.
- Without the hush (rung 4), the quietest tenth of each over sits at -38 to -43 dB FS, against
  -40 to -52 dB FS on the hushed rungs, so the `APC = 54` floor alone lets a little more hiss
  through between words.
- The mic, last over: p10 -60, p50 -46, p90 -33, p99 -25, top -18 dB FS (take 2: -61, -51, -31
  p99), with `REG_18` 0x4525 -> 0xFD27 and the base's `REG_7D` gain 18.

### Step 2: 16 kHz GP0 mic capture & SSB SPI dedup (API level 22, `feat/k6-mic-16k-ssbtx-dedup`)

Stacked on `fix/k6-usbtx-wideband-settle`, this adds the base-firmware half of the `flux_radio`
audit without breaking level-21 images or existing 8 kHz mic modules:

- **16 kHz GP0 capture with 1-pole DC blocker (`c/common/mic.{h,c}`, `c/k6/mic_k6.{h,c}`,
  `c/k6/k6_mod.h`, `radios/k6/fw/src/app/pager.rs`):** API level 22 adds `KM_MIC_OPEN_16K = 3`
  (`KM_MIC_HZ_16K = 16000`), firing TIM15 compare every 6,000 clocks (16 kHz) with a running
  1-pole DC blocker (`alpha = 1/512`, ~5 Hz corner, keeping the same `±24000` full scale).
  Sampling at 16 kHz moves the sigma-delta noise folding boundary from 4 kHz to 8 kHz (so the
  300–2800 Hz FIR rejects 4–8 kHz quantization noise instead of aliasing 5.2–7.7 kHz into the
  voice band) and removes the `-3.1 dB` 8 kHz ZOH/I&D treble droop. `KM_MIC_OPEN = 0` remains
  8 kHz with raw DC for backwards compatibility.
- **SSB player SPI write dedup & 16 kHz -> 8 kHz divider (`c/k6/ssbtx_k6.{h,c}`):**
  `k6_tim15_isr()` runs `mic_k6_isr()` every tick and divides by 2 in 16 kHz mode so `sk_tick()`
  keeps draining the SSB ring at 8 kHz. `sk_tick()` tracks `last70` and `last36` and skips
  redundant FD6818 SPI writes when a word repeats the previous tick — cutting SPI traffic in half
  on `usbtx.h`'s 4 kHz `REG_70` / half-slot `REG_36` cadence (and to zero during steady hush/CW).
- **Runtime level-22 auto-detect (`c/k6/mod/usbtx.h`):** keeps `K6_MODULE_LEVEL 21` so one module
  binary runs on both bases; on `api->level >= 22` it opens `KM_MIC_OPEN_16K` into a 512-sample
  (32 ms) ring, feeds four true 16 kHz samples directly per 250 us slot (`uv_slot4`, zero ZOH
  doubling), uses `alpha = 0.625` pre-emphasis (`+7.0 dB` across 300–2600 Hz), and appends `16k`
  to `usbvfo r18=... 7d=...`. On a level-21 base it falls back transparently to `KM_MIC_OPEN`
  (8 kHz ZOH, `alpha = 0.5`, `8k`).

### Ladder take 4 on the level-22 base (16 kHz mic, 2026-12-26)

The K6 was flashed with `516b87d` (main plus `feat/k6-mic-16k-ssbtx-dedup`, API level 22) by job
`k6-usbtrx-flash22-c`. Its battery read 8,560 mV. In a tone test the module said
`r18=4525->fd27 7d=18 16k`, with `dry=2 late=0`. Job `k6-usbtrx-ladder16k-a` then ran the same
five rungs as take 3, with `voice.take`. The trigger came at 05:25:37Z and the recording is 269 s
long: `results/k6-usbtrx-ladder16k-a/files/take7100.flac` on the jobs branch.

- Talk over pause from 47 s on (after the ident), against take 3 over the same span:

| Band (Hz) | Take 3 (8 kHz) | Take 4 (16 kHz) |
| --- | --- | --- |
| 250-400 | 15.1 dB | 14.4 dB |
| 400-630 | 17.8 dB | 16.3 dB |
| 630-1000 | 12.3 dB | 11.9 dB |
| 1000-1250 | 9.4 dB | 9.6 dB |
| 1250-1600 | 10.4 dB | 11.4 dB |
| 1600-2000 | 10.0 dB | 11.0 dB |
| 2000-2250 | 10.1 dB | 10.1 dB |
| 2250-2500 | 9.6 dB | 10.3 dB |
| 2500-2800 | 7.5 dB | 9.1 dB |
| 2800-3150 | 8.6 dB | 9.2 dB |

- So 16 kHz sampling gains about 1-1.6 dB from 1.25 to 2.8 kHz, and loses up to 1.5 dB under
  630 Hz.
- **The operator's verdict** (times in the recording; the operator numbers the tests from the
  first over after the ident, so test n is rung n mod 5, with the trigger over at 29.5 s as rung
  0):

| Test | Time | Rung | Operator's note |
| --- | --- | --- | --- |
| 1 | 50 s | 1 pre-emph, boost 15 | less background static than test 5 |
| 2 | 63 s | 2 pre-emph, boost 6 | less background static than test 5 |
| 3 | 77 s | 3 flat, boost 6 | lots of background noise |
| 4 | 90 s | 4 pre-emph, no hush | continuous noise in the background, lots of distortion |
| 5 | 101-111 s | 0 flat, boost 15 | background static more apparent than in tests 1 and 2 |
| 8 | 141-154 s | 3 flat, boost 6 | as poor as test 3 |

- The measurements agree with that mapping. Test 4 and test 9 (156 s), both rung 4, have the
  strongest high tilt, -0.8 and -0.9 dB (2-2.8 kHz minus 0.3-0.8 kHz), because with no hush the
  hiss fills the top of the band. The flat rungs sit at -4 to -7 dB.
- Taken together with take 3: the pre-emphasised, hushed rungs (1 and 2) are the best of the
  five. The flat rungs (0 and 3) let more background noise through, and so does rung 4 without
  the hush, which also distorts. Noise between and under the words is still what the operator
  hears most.
- Mic, last over: p10 -57, p50 -54, p90 -40, p99 -30, top -22 dB FS. At 16 kHz the base removes
  DC, so these figures don't compare exactly with take 3's.

### Take 3 & Take 4 listening fixes: clickless soft gate tuned to 16 kHz T1 (`fix/k6-usbtx-soft-gate`)

Listening to Take 3 (8 kHz, `k6-usbtrx-ladder-wb-a`) and Take 4 (16 kHz, `k6-usbtrx-ladder16k-a`,
both in PR #633) pinned down the exact winning voice path and remaining artifacts:
- **Take 4's best audio was Test 1 (`49–60 s`, Rung 1: 16 kHz + `5/8` pre-emphasis + `114 dB` hush
  + `15 dB` boost):** clean, articulate SSB with the quietest pause floor (`p05 = -57.1 dBFS`,
  `p15 = -44.3 dBFS`, `dry = 2, late = 0`). At 16 kHz (where 4–8 kHz sigma-delta noise is rejected
  by the FIR instead of aliasing into the voice band), `y[n] = x[n] - (5/8) * x[n-1]` attenuates
  300–600 Hz room rumble/hum by `-7.5..-8.4 dB` while preserving crisp highs — explaining why flat
  rungs (Tests 3 & 5) sounded 4.5 dB noisier (`p15 = -39.8 dBFS`).
- **No-hush Rung 4 (Take 3 CQ 9/14, Take 4 Test 4/9) confirmed PA hush is mandatory on 2 m:**
  leaving the PA at `APC = 54` (`-41.6 dB`) let close-in IC-7100 AGC pull idle noise up to
  `-34..-38 dBFS`.
- **Remaining gating/choppy artifacts even on T1 (`17 up>15 dB`, `20 dn<-15 dB`, 38 short drops):**
  `UV_HUSH_HANG = 50 ms` fired inside 50–100 ms stop-consonant closures; `REG_70` jumped to
  `-572 Hz` at the *start* of ramp-down while the PA was still active; wake-up had 0 ms attack and
  0 dB hysteresis; and `UV_HUSH_REL` read `s->want` with `SL_BOOST` still baked in.

**Fixed in `c/k6/mod/usbtx.h` (stacked on `feat/k6-mic-16k-ssbtx-dedup`, module-only):**
- **T1 winner promoted to default (`UV_PREEMPH = 2`, `UV_HUSH = SL_QUIET = 29184` / `114 dB`,
  `SL_PEAK_MIN = 134`):** default release build now runs `5/8` pre-emphasis at 16 kHz (`3/8` on
  8 kHz level-21 fallback) with `114 dB` threshold.
- **Unboosted relative detector + 3 dB Schmitt hysteresis:** undoes `sl_step()`'s `SL_COMP`/`SL_BOOST`
  before checking `UV_HUSH_REL = 28 dB`; closes at `114 dB` / `-28 dB` and opens at `117 dB` / `-25 dB`.
- **120 ms hold (`UV_HUSH_HANG = 480` slots):** rides cleanly over 50–100 ms stop consonants while
  muting real pauses in ~184 ms.
- **Clickless 64 ms release + 10.75 ms soft attack (`hush_env` 0..256):** glides APC smoothly
  between 2 m PA cutoff (`44`) and target APC while keeping `REG_70` locked on voice phase, parking
  `REG_70 = 0` strictly after `REG_36` reaches `0x0040` (zero carrier chirp or wake-up click).
- **Take 5 bench ladder (`-D UV_LADDER=1`, centered on T1 upgraded with the soft gate):**
  - Rung 0: T1 winner + soft gate (`5/8` tilt, `114/117 dB` gate — matches default build)
  - Rung 1 / 2: gate threshold bracket (`116/119 dB` tighter vs. `112/115 dB` looser) at `5/8` tilt
  - Rung 3 / 4: rumble-cut / tilt bracket (`6/8` steeper vs. `3/8` warmer) at `114/117 dB` gate

### Ladder take 5 on the soft gate (2026-12-26)

Job `k6-usbtrx-ladder-soft-a` ran the `fix/k6-usbtx-soft-gate` module, built from `3194213`, as
a module on the level-22 base, recorded with `voice.take`. The trigger came at 07:57:54Z, the
recording is 312 s long, and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-a/files/take7100.flac` on the jobs branch.

- Talk over pause from 48 s on, against take 4 over the same span:

| Band (Hz) | Take 4 | Take 5 |
| --- | --- | --- |
| 250-400 | 14.4 dB | 16.3 dB |
| 400-630 | 16.3 dB | 18.3 dB |
| 630-1000 | 11.5 dB | 13.9 dB |
| 1000-1250 | 9.6 dB | 11.6 dB |
| 1250-1600 | 11.4 dB | 13.7 dB |
| 1600-2000 | 11.0 dB | 13.6 dB |
| 2000-2250 | 10.1 dB | 13.3 dB |
| 2250-2500 | 10.1 dB | 13.6 dB |
| 2500-2800 | 9.1 dB | 12.3 dB |
| 2800-3150 | 9.2 dB | 11.5 dB |

- The pause floor is lower: the 15th percentile of 10 ms levels went from -36.9 to -39.3 dB FS,
  and the median from -35.2 to -37.6 dB FS.
- Abrupt level jumps (more than 15 dB in 10 ms) fell from 0.60 up and 0.77 down per second
  (take 4) to 0.40 and 0.58 (take 3: 1.03 and 0.90).
- The overs came at irregular lengths again, so the rungs aren't mapped here.

### Take 5 tail root cause & Rayleigh-immune soft gate (`fix/k6-usbtx-soft-gate`)

Take 5 (`k6-usbtrx-ladder-soft-a`, PR #633) lifted talk-over-pause by `+2.0..+3.5 dB` across the
entire 250–2800 Hz band and cut >15 dB level jumps by 60% vs. Take 3, delivering the cleanest
speech yet — with one remaining issue: **320–440 ms of `-22 dBFS` white-noise tail extending past
the end of words** (e.g. `62.46–62.76 s` and `63.24–63.66 s` in `take7100.flac`, flatness `0.45–0.60`).

Two mechanisms caused that long tail:
1. **Single-slot Rayleigh noise spikes resetting `hush_n = 0`:** `raw_rel` was an unsmoothed 250 µs
   instantaneous level. In a `-30 dB` white-noise floor, random Rayleigh peaks cross `-28 dB` every
   20–50 ms, wiping the entire 120 ms hold counter back to zero and stretching closure to 320–440 ms.
2. **64 ms `APC = 54 -> 44` release with `PACTL` still on:** at bench range, both `APC = 54`
   (`-41.6 dB`) and `APC = 44` (`-50 dB`) keep the IC-7100 AGC pinned at `-22 dBFS`, so the 64 ms
   release glide added 64 ms of full-volume static before `0x0040` (`PACTL` off) silenced it cleanly.

**Fixed in `c/k6/mod/usbtx.h`:**
- **2 ms / 4 ms smoothed level (`hush_lv`) + leaky quiet counter (`hush_n -= 4`):** averages out
  single-slot Rayleigh noise spikes so pauses close deterministically, while sustained speech still
  wakes in `< 1 ms` and drains `hush_n` at 4x speed to ride over 40–70 ms stop consonants.
- **Tighter deterministic tail (`UV_HUSH_HANG = 75 ms`, `UV_HUSH_REL_STEP = 8` / `8 ms` release,
  `UV_HUSH_REL = 25 dB`):** closes to `0x0040` in `~90 ms` deterministically (before the receiver's
  AGC finishes cranking up the `-41.6 dB` floor), keeping the `10.75 ms` soft attack and zero-chirp
  `REG_70` parking.
- **Take 6 bench ladder (`-D UV_LADDER=1`, sweeping tail tightness directly):**
  - Rung 0 (default): `75 ms` hang, `25/22 dB` rel, `114/117 dB` hush, `5/8` tilt (`~90 ms` tail)
  - Rung 1: `55 ms` hang, `24/21 dB` rel, `116/119 dB` hush, `5/8` tilt (`~70 ms` tail)
  - Rung 2: `40 ms` hang, `22/19 dB` rel, `118/121 dB` hush, `5/8` tilt (`~55 ms` tail)
  - Rung 3: `95 ms` hang, `25/22 dB` rel, `114/117 dB` hush, `5/8` tilt (`~110 ms` tail)
  - Rung 4: `75 ms` hang, `25/22 dB` rel, `114/117 dB` hush, steeper `6/8` tilt (`~90 ms` tail)

### Ladder take 6 on the smoothed gate (2026-12-26)

Job `k6-usbtrx-ladder-soft-b` ran the module from `6ab6e25`, merged as `ffa01c7`, on the
level-22 base, with `voice.take`. The trigger came at 08:39:30Z, the recording is 289 s long,
and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-b/files/take7100.flac` on the jobs branch.

- Against take 5, from 48 s on:

| Band (Hz) | Take 5 | Take 6 |
| --- | --- | --- |
| 250-400 | 16.3 dB | 12.8 dB |
| 400-630 | 18.3 dB | 16.7 dB |
| 630-1000 | 13.9 dB | 12.7 dB |
| 1000-1250 | 11.6 dB | 9.7 dB |
| 1250-1600 | 13.7 dB | 10.7 dB |
| 1600-2000 | 13.6 dB | 11.7 dB |
| 2000-2250 | 13.3 dB | 11.3 dB |
| 2250-2500 | 13.6 dB | 11.1 dB |
| 2500-2800 | 12.3 dB | 8.9 dB |
| 2800-3150 | 11.5 dB | 10.9 dB |

- Take 6 sounds choppier. The recorder found 75 voice stretches against take 5's 44 in about
  the same length. From about 146 s to 178 s most of them are 0.15-0.65 s fragments, which
  looks like a tight rung cutting words apart.
- Drops of more than 15 dB in 10 ms went from 0.58 to 1.47 per second. The deepest 5% of 10 ms
  levels went from -42.6 to -61.4 dB FS: with the 8 ms release the carrier goes to full silence
  between fragments.
- The 15th percentile and median of the 10 ms levels went up from -39.3 and -37.6 to -37.5 and
  -35.5 dB FS. Over the same span the operator talked for 40 s, against 105 s in take 5.
- The overs varied in length again, so the rungs aren't mapped here.

### Take 6 clipping root cause & adaptive-floor symmetric soft gate (`fix/k6-usbtx-soft-gate`)

Take 6 (`k6-usbtrx-ladder-soft-b`) eliminated the 320–440 ms post-speech tail on Rung 3 (Test 4,
`0:33–0:38` in `part1.wav`), but aggressively clipped word starts and chopped off soft word ends
on the tighter rungs (75 short fragments vs. Take 5's 44, drops/s up from 0.58 to 1.47).

Two bugs caused the clipping:
1. **`SL_QUIET` 3:1 expander hole in `hush_lv`:** Take 6 fed `s->want` into `hush_lv` *without*
   undoing `ssb_live_dsp.h:187`'s `-2*(SL_QUIET - s->near)` penalty. During silence `s->want`
   clamped to `-60 dB`, pulling `hush_lv` down into an `80 dB` hole (40 dB below the `117–121 dB`
   open threshold) so `hush_lv` latched closed and ate syllable starts.
2. **Fixed high thresholds (`116–121 dB` / `-22..-25 dB`) on quieter `-24 dBFS` speech:** Take 6's
   `k6mod.log` (`p90 = -43, p99 = -33, top = -24 dBFS`) was 6 dB quieter than Take 5 (`top = -18`).
   Soft trailing syllables (`-20..-27 dB` below vowel peaks) fell under `-22..-25 dB` and `116–118 dB`
   and were chopped in `40–55 ms`.

**Fixed in `c/k6/mod/usbtx.h` (Take 7):**
- **Bit-exact un-expanded level recovery + `96 dB` floor clamp:** undoes both `SL_COMP`/`SL_BOOST`
  and `2*(SL_QUIET - s->near)` whenever `w_out > -60 dB`, clamping at `96 dB` (no `80 dB` hole),
  with `SL_QUIET = 108 dB` (`27648`) so `ssb_live_dsp.h` never chokes soft word ends.
- **Symmetric 4 ms smoothing (`>> 4`) + adaptive room noise floor (`hush_floor`, `100..118 dB`):**
  symmetric smoothing tracks the true mean noise floor without Rayleigh upward peak bias;
  `hush_floor` adapts down in ~32 ms on quiet and drifts up slowly (~4 dB/s) only within 6 dB of
  floor (frozen during speech), so the gate tracks mic distance and room noise automatically.
- **Word-end-preserving defaults (`+5 dB` margin / `+8 dB` open, `29 dB` rel / `26 dB` open,
  `90 ms` hang, `16 ms` release, `8 ms` soft attack):** preserves soft `-27 dB` trailing syllables
  and 65 ms stop consonants while closing noisy pauses deterministically in `~110 ms` (3x–4x
  shorter than Take 5).
- **Take 7 bench ladder (`UV_RUNGS`, all conservative — zero aggressive 40–55 ms rungs):**
  - Rung 0 (default): `+5 dB` margin, `29 dB` rel, `90 ms` hang, `5/8` tilt (`~110 ms` tail)
  - Rung 1: `+4 dB` margin, `32 dB` rel, `110 ms` hang, `5/8` tilt (`~130 ms`, ultra-gentle word ends)
  - Rung 2: `+6 dB` margin, `28 dB` rel, `80 ms` hang, `5/8` tilt (`~100 ms`, crisper pauses)
  - Rung 3: `+5 dB` margin, `29 dB` rel, `120 ms` hang, `5/8` tilt (`~140 ms`, Take 5 hold without 400 ms tail)
  - Rung 4: `+5 dB` margin, `29 dB` rel, `90 ms` hang, `6/8` tilt (`~110 ms`, steeper rumble cut)

### Ladder take 7 on the adaptive-floor gate (2026-12-26)

Job `k6-usbtrx-ladder-soft-c` ran the module from `b9520b1`, merged as `75555ea`, on the
level-22 base, with `voice.take`. The trigger came at 15:56:07Z, the recording is 329 s long,
and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-c/files/take7100.flac` on the jobs branch.

- Talk over pause from 48 s on:

| Band (Hz) | Take 5 | Take 6 | Take 7 |
| --- | --- | --- | --- |
| 250-400 | 16.3 dB | 12.8 dB | 12.3 dB |
| 400-630 | 18.3 dB | 16.7 dB | 15.2 dB |
| 630-1000 | 13.9 dB | 12.7 dB | 10.9 dB |
| 1000-1250 | 11.6 dB | 9.7 dB | 10.3 dB |
| 1250-1600 | 13.7 dB | 10.7 dB | 12.0 dB |
| 1600-2000 | 13.6 dB | 11.7 dB | 12.3 dB |
| 2000-2250 | 13.3 dB | 11.3 dB | 10.5 dB |
| 2250-2500 | 13.6 dB | 11.1 dB | 11.0 dB |
| 2500-2800 | 12.3 dB | 8.9 dB | 10.1 dB |
| 2800-3150 | 11.5 dB | 10.9 dB | 10.4 dB |

- 10 ms levels, and how often they jump or fall by more than 15 dB in 10 ms:

| | Take 5 | Take 6 | Take 7 |
| --- | --- | --- | --- |
| 5th percentile | -42.6 dB FS | -61.4 dB FS | -49.6 dB FS |
| 15th percentile | -39.3 dB FS | -37.5 dB FS | -37.2 dB FS |
| Median | -37.6 dB FS | -35.5 dB FS | -35.2 dB FS |
| Jumps up, per second | 0.40 | 0.64 | 0.41 |
| Falls, per second | 0.58 | 1.47 | 1.10 |
| Voice stretches (wavstats) | 44 | 75 | 99 |
| Fragments under 0.7 s after 48 s (`voice.take`) | 0 | 19 | 10 |

- Take 7 fragments less than take 6, but it is still behind take 5 on every measure here.
- The mic ran quieter on the last over (top -27 dB FS against take 5's -18), so part of the gap
  may be how loudly the operator spoke. The rungs aren't mapped here.

### Ladder take 8 on the tapered gate (2026-12-26)

Job `k6-usbtrx-ladder-soft-d` ran the module from `2351af5` on the
level-22 base, with `voice.take`. The trigger came at 16:41:46Z, the
recording is 283 s long, and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-d/files/take7100.flac` on the jobs branch.

The operator listened to all twelve overs and called some of these among the most promising
results so far: five overs were satisfactory or good, and seven had clipped speech.

**The operator's notes, over by over.** The rung column is inferred: the module starts at rung 0
and moves up one with each over, and the recording holds twelve overs, so test *n* is rung *n* mod
5. The K6's log can't confirm it, because its cable was out. Only an over keyed before the
recording triggered would shift the column. "Cuts" are gate closures inside speech, 15-200 ms
long, measured in that over; many are ordinary gaps at stop consonants or between words.

| Test | At | Rung (inferred) | Operator's note | Cuts | Longest | Cuts of 100 ms or more |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 0:30 | 0 | clipped a word | 10 | 90 ms | 0 |
| 1 | 1:00 | 1 | satisfactory | 10 | 130 ms | 2 |
| 2 | 1:10 | 2 | clipped the beginning of words | 9 | 105 ms | 2 |
| 3 | 1:20 | 3 | satisfactory | 9 | 65 ms | 0 |
| 4 | 1:35 | 4 | clipped away "is" in "this is station" | 16 | 105 ms | 1 |
| 5 | 1:47 | 0 | good | 11 | 70 ms | 0 |
| 6 | 1:59 | 1 | clipped "is" again, and the tail end of "seven" | 11 | 135 ms | 2 |
| 7 | 2:12 | 2 | clipped the word "number" | 12 | 105 ms | 1 |
| 8 | 2:25 | 3 | satisfactory | 12 | 75 ms | 0 |
| 9 | 2:40 | 4 | clipped "echo" in the callsign | 15 | 120 ms | 2 |
| 10 | 2:48 | 0 | satisfactory | 15 | 100 ms | 1 |
| 11 | 3:02 | 1 | multiple words clipped | 19 | 105 ms | 1 |

By rung, if the order holds:

| Rung | Margin, rel, hang, release | Overs without clipping |
| --- | --- | --- |
| 0 | +6 dB, 29 dB, 60 ms, 8 ms | 2 of 3 |
| 1 | +6 dB, 28 dB, 40 ms, 6.4 ms | 1 of 3 |
| 2 | +7 dB, 28 dB, 50 ms, 8 ms | 0 of 2 |
| 3 | +6 dB, 29 dB, 70 ms, 8 ms | 2 of 2 |
| 4 | +6 dB, 29 dB, 60 ms, 8 ms, 2x count on deep nulls | 0 of 2 |

- Rung 3, the longest hang, is the only one with no clipping in any over. Rung 0 differs from it
  only in its hang (60 against 70 ms) and clipped once in three. Two or three overs a rung is a
  small sample, so this is a lead and not a result.
- Rung 4 is rung 0 plus the fast close on deep nulls, and both its overs clipped.
- The number of cuts doesn't separate the good overs from the clipped ones, but the long ones
  mostly do: 6 of the 7 clipped overs have a cut of 100 ms or more, against 2 of the 5 good ones.
  Rung 3 had none. The 100 ms line was picked after seeing the notes, and test 0 (clipped, longest
  90 ms) and test 1 (satisfactory, longest 130 ms) go against it.
- The clipped words weren't matched to single cuts: that needs a transcript with word times.

**Against takes 5 to 7**, talk over pause from 48 s on:

| Band (Hz) | Take 5 | Take 6 | Take 7 | Take 8 |
| --- | --- | --- | --- | --- |
| 250-400 | 16.3 dB | 12.8 dB | 12.3 dB | 12.9 dB |
| 400-630 | 18.3 dB | 16.7 dB | 15.2 dB | 16.4 dB |
| 630-1000 | 13.9 dB | 12.7 dB | 10.9 dB | 15.1 dB |
| 1000-1250 | 11.6 dB | 9.7 dB | 10.3 dB | 8.9 dB |
| 1250-1600 | 13.7 dB | 10.7 dB | 12.0 dB | 11.9 dB |
| 1600-2000 | 13.6 dB | 11.7 dB | 12.3 dB | 12.2 dB |
| 2000-2250 | 13.3 dB | 11.3 dB | 10.5 dB | 10.1 dB |
| 2250-2500 | 13.6 dB | 11.1 dB | 11.0 dB | 11.7 dB |
| 2500-2800 | 12.3 dB | 8.9 dB | 10.1 dB | 6.3 dB |
| 2800-3150 | 11.5 dB | 10.9 dB | 10.4 dB | 9.8 dB |

Levels, jumps and fragments as in take 7's table, then two new measures, from 58 s on for all four:

| | Take 5 | Take 6 | Take 7 | Take 8 |
| --- | --- | --- | --- | --- |
| 5th percentile | -42.6 dB FS | -61.4 dB FS | -49.6 dB FS | -58.7 dB FS |
| 15th percentile | -39.3 dB FS | -37.5 dB FS | -37.2 dB FS | -37.3 dB FS |
| Median | -37.6 dB FS | -35.5 dB FS | -35.2 dB FS | -35.1 dB FS |
| Jumps up, per second | 0.40 | 0.64 | 0.41 | 0.75 |
| Falls, per second | 0.58 | 1.47 | 1.10 | 1.34 |
| Voice stretches (wavstats) | 44 | 75 | 99 | 90 |
| Fragments under 0.7 s after 48 s (`voice.take`) | 0 | 19 | 10 | 19 |
| Hiss after a word, median (new) | 125 ms | 10 ms | 70 ms | 5 ms |
| Cuts per second of connected speech (new) | 0.44 | 1.90 | 1.22 | 3.08 |

- The hiss tail is gone: about 5 ms after a word, against take 5's 125 ms.
- By these measures take 5 still has the fuller speech: take 8 is behind it in 9 of the 10 bands
  and has about seven times the cuts. That is over all five rungs together, so the clipping rungs
  weigh on it.
- The operator left longer gaps between words than in take 5, with short single words about a
  second apart. That raises the fragments, jumps and falls whatever the gate does, so those rows
  don't compare cleanly.
- The two new measures: a cut is a stretch under -50 dB FS (5 ms blocks) with speech over
  -27 dB FS straight after it. Connected speech is 1.5 s or more with no gap over 300 ms. The hiss
  is the flat-spectrum stretch right before the gate closes at a word's end.

**For the next build:** rung 3's 70 ms hang is the best starting point here, with rungs around and
above it (take 7's shortest was 80 ms), and the fast close on deep nulls left off. More overs per
rung, with the same sentence each time, would tell the rungs apart.

### Ladder take 9 on the longer hold (2026-12-26)

Job `k6-usbtrx-ladder-soft-e` ran the module from `7a6a7d6` on the
level-22 base, with `voice.take`. The trigger came at 17:34:00Z, the
recording is 335 s long, and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-e/files/take7100.flac` on the jobs branch. The ladder has four rungs:

| Rung | Margin, rel, hang, grace |
| --- | --- |
| 0 | +5 dB, 30 dB, 90 ms, 25 ms |
| 1 | +6 dB, 29 dB, 70 ms, 25 ms |
| 2 | +5 dB, 30 dB, 110 ms, 25 ms |
| 3 | +5 dB, 30 dB, 135 ms, 30 ms |

**The operator's notes, over by over.** Overs are numbered from 0, as the operator did, so over *n*
is rung *n* mod 4. Cuts and hiss are measured as in take 8; "last" is the hiss after the over's
last measured word.

| Over | At | Rung | Operator's note | Cuts | Longest | All cuts | Hiss, median | Hiss, longest | Hiss, last |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 0 | 0:29 | 0 | good | 8 | 50 ms | 240 ms | 25 ms | 45 ms | 5 ms |
| 1 | 0:56 | 1 | bad | 9 | 80 ms | 325 ms | 0 ms | 60 ms | 0 ms |
| 2 | 1:09 | 2 | a bit of trailing noise | 2 | 65 ms | 85 ms | 45 ms | 55 ms | 50 ms |
| 3 | 1:23 | 3 | good | 3 | 25 ms | 65 ms | 15 ms | 55 ms | 30 ms |
| 4 | 1:37 | 0 | harsh and clipped | 3 | 55 ms | 120 ms | 5 ms | 85 ms | 85 ms |
| 5 | 1:51 | 1 | harsh and clipped | 7 | 65 ms | 280 ms | 5 ms | 10 ms | 5 ms |
| 6 | 2:04 | 2 | very good | 2 | 30 ms | 60 ms | 38 ms | 90 ms | 0 ms |
| 7 | 2:18 | 3 | good, a bit noisy on the tail | 3 | 25 ms | 70 ms | 75 ms | 145 ms | 130 ms |
| 8 | 2:32 | 0 | multiple clips | 7 | 80 ms | 245 ms | 22 ms | 80 ms | 40 ms |
| 9 | 2:45 | 1 | multiple clips | 8 | 50 ms | 265 ms | 0 ms | 15 ms | 15 ms |
| 10 | 2:59 | 2 | good; "okay again" | 3 | 35 ms | 80 ms | 50 ms | 110 ms | 110 ms |
| 11 | 3:13 | 3 | good; "okay again" | 1 | 55 ms | 55 ms | 55 ms | 65 ms | 60 ms |
| 12 | 3:28 | 0 | good; "very good" | 3 | 55 ms | 110 ms | 25 ms | 35 ms | 5 ms |
| 13 | 3:42 | 1 | clipped | 7 | 70 ms | 285 ms | 15 ms | 65 ms | 0 ms |
| 14 | 3:55 | 2 | unclear: listed with the good overs, then "mildly unpleasant" | 5 | 75 ms | 265 ms | 5 ms | 45 ms | 45 ms |
| 15 | 4:10 | 3 | unclear: listed with the good overs, then "clipped on end" | 1 | 30 ms | 30 ms | 35 ms | 85 ms | 35 ms |
| 16 | 4:23 | 0 | none | 3 | 50 ms | 100 ms | 15 ms | 70 ms | 70 ms |
| 17 | 4:38 | 1 | none | 14 | 60 ms | 440 ms | 0 ms | 45 ms | 20 ms |
| 18 | 4:54 | 2 | none | 5 | 35 ms | 145 ms | 60 ms | 115 ms | 115 ms |

Overs 14 and 15 appear twice in the notes, once good and once not, so they are left unclear. Over 0
stops for 2.4 s and goes on at 0:37 under the Pluto's ident.

**The pattern by rung:**

| Rung | Hang | Overs with a note | By ear | Cuts per second | Hiss, median |
| --- | --- | --- | --- | --- | --- |
| 0 | 90 ms | 0, 4, 8, 12 | 2 good, 2 clipped | 1.09 | 15 ms |
| 1 | 70 ms | 1, 5, 9, 13 | 0 good, 4 bad (3 of them called clipped) | 2.04 | 5 ms |
| 2 | 110 ms | 2, 6, 10, 14 | 2 good, 1 with trailing noise, 1 unclear | 0.49 | 35 ms |
| 3 | 135 ms | 3, 7, 11, 15 | 3 good (1 with a noisy tail), 1 unclear | 0.40 | 35 ms |

- The rung order is still inferred from the module's code, but the recording now backs it. After a
  word the receiver's hiss takes longer to come back on every fourth over from over 1 than on the
  overs beside it, which fits the shortest hang. The same check fits the order assumed for take 8.
- **Clipping, measures and ear mostly agree.** Of the six overs with 7 or more cuts and a note, five
  were bad by ear (1, 5, 8, 9, 13) and one was good (0). Of the eight with 5 or fewer and a clear
  note, one was clipped (4) and seven weren't. Overs 0 and 4, both rung 0, are the misses.
- **Tail noise, partly.** Over 7, "noisy on the tail", has the longest hiss of all (75 ms median,
  145 ms at most). Over 2, "trailing noise", doesn't stand out: 45 ms, less than overs 10 and 11,
  which had no such note. Both noted tails are on the two longest hangs.
- **Over 15's clipped end isn't in the measures.** It has one 30 ms cut. A last word cut short with
  nothing after it isn't counted as a cut, and the recording can't tell the gate closing from the
  PTT being let go.
- **Take 8's 100 ms lead didn't hold.** No cut in take 9 reached 100 ms, and overs were still
  clipped. Here the number of cuts goes with the ear better than the longest one does.
- **Take 8's rung 3 lead didn't hold either.** Rung 1 here has the same hang, margin and rel (70 ms,
  +6 dB, 29 dB), with a longer grace and the new counter. That setting was satisfactory in 2 of 2
  overs in take 8, and bad in 4 of 4 here.

**Against takes 5 to 8**, talk over pause from 48 s on:

| Band (Hz) | Take 5 | Take 8 | Take 9 |
| --- | --- | --- | --- |
| 250-400 | 16.3 dB | 12.9 dB | 11.9 dB |
| 400-630 | 18.3 dB | 16.4 dB | 15.8 dB |
| 630-1000 | 13.9 dB | 15.1 dB | 12.6 dB |
| 1000-1250 | 11.6 dB | 8.9 dB | 9.8 dB |
| 1250-1600 | 13.7 dB | 11.9 dB | 12.6 dB |
| 1600-2000 | 13.6 dB | 12.2 dB | 12.8 dB |
| 2000-2250 | 13.3 dB | 10.1 dB | 10.6 dB |
| 2250-2500 | 13.6 dB | 11.7 dB | 12.7 dB |
| 2500-2800 | 12.3 dB | 6.3 dB | 9.4 dB |
| 2800-3150 | 11.5 dB | 9.8 dB | 11.9 dB |

| | Take 5 | Take 6 | Take 7 | Take 8 | Take 9 |
| --- | --- | --- | --- | --- | --- |
| Hiss after a word, median | 125 ms | 10 ms | 70 ms | 5 ms | 15 ms |
| Cuts per second of connected speech | 0.44 | 1.90 | 1.22 | 3.08 | 0.82 |

- Rungs 2 and 3 cut into speech about as rarely as take 5, with about 35 ms of hiss after a word
  against its 125 ms.
- Take 5 still has more talk over pause in 9 of the 10 bands, by up to 4.4 dB.

**What this supports for the next build:**

- Dropping the 70 ms hang, and holding for 110 ms or more. None of the six clearly noted overs on
  rungs 2 and 3 was called clipped.
- It doesn't choose between 110 and 135 ms. Each has one unclear over and one note about noise.
- It doesn't show that the hang alone made the difference between rung 1 and the rest, because its
  margin and rel differ too. Rungs 0, 2 and 3 share theirs, and among those the cuts fall as the
  hang grows.
- It doesn't show why the longer hangs leave more hiss, or that 35 ms is the least they can reach.

### Ladder take 10 on the two-stage gate (2026-12-26)

Job `k6-usbtrx-ladder-soft-f` ran the module from `9f6a166` on the
level-22 base, with `voice.take`. The trigger came at 18:31:01Z, the
recording is 295 s long, and the K6 confirmed `16k`. The recording is
`results/k6-usbtrx-ladder-soft-f/files/take7100.flac` on the jobs branch. The gate now has two
stages: the transmitter mutes first, and only later does it take 3 dB more to open again. The
twenty overs are rung *n* mod 4, five a rung:

| Rung | Mute, warm window, warm reopen | Cuts per second | Cuts per over | Hiss, median |
| --- | --- | --- | --- | --- |
| 0 | 70 ms, 200 ms, +5 dB | 1.11 | 6.6 | 10 ms |
| 1 | 70 ms, 200 ms, +6 dB | 1.40 | 8.0 | 15 ms |
| 2 | 80 ms, 250 ms, +5 dB | 0.70 | 4.2 | 10 ms |
| 3 (take 9's rung 2) | 110 ms, no warm window | 0.39 | 2.2 | 40 ms |

**The operator's notes.** Given for the take as a whole, not over by over: rung 2 sounds good, all
of the rungs do at different times, and they couldn't tell which one cut speech more. They picked
rung 2 as the default, and it is since `7fda71c`; the [settings screen](#the-talk-gates-settings)
puts rungs 1 to 3 on one key.

- Rung 3 repeats take 9's rung 2 and came out about the same (0.39 against 0.49 cuts per second,
  40 against 35 ms of hiss), so the two measures hold from one take to the next.
- Of the new rungs, 2 cuts least. All three leave less hiss (10-15 ms against the control's 40), and
  all three cut more often than it does.
- The ear doesn't back a ranking by cuts here. The new gate goes silent sooner in short gaps by
  design, so a cut in this table may not sound like a clipped word.
- The rung order is inferred from the module's code. Rung 3's overs have the fewest cuts of each
  round of four, or tie for it, which fits.

**Against takes 5 and 9**, talk over pause from 48 s on:

| Band (Hz) | Take 5 | Take 9 | Take 10 |
| --- | --- | --- | --- |
| 250-400 | 16.3 dB | 11.9 dB | 11.7 dB |
| 400-630 | 18.3 dB | 15.8 dB | 16.1 dB |
| 630-1000 | 13.9 dB | 12.6 dB | 13.3 dB |
| 1000-1250 | 11.6 dB | 9.8 dB | 8.5 dB |
| 1250-1600 | 13.7 dB | 12.6 dB | 11.0 dB |
| 1600-2000 | 13.6 dB | 12.8 dB | 11.6 dB |
| 2000-2250 | 13.3 dB | 10.6 dB | 10.8 dB |
| 2250-2500 | 13.6 dB | 12.7 dB | 14.8 dB |
| 2500-2800 | 12.3 dB | 9.4 dB | 10.3 dB |
| 2800-3150 | 11.5 dB | 11.9 dB | 12.7 dB |

Whole take: 0.87 cuts per second of connected speech and 15 ms of hiss after a word, against take
5's 0.44 and 125 ms.
