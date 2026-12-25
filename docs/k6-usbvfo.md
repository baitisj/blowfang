# USB VFO on the K6

A simple, traditional VFO for upper sideband, as a RAM module (`c/k6/mod/usbvfo.c`, menu name
USB VFO). Asked for on 2026-12-25: "a K6 USB TRX module ... a simple traditional VFO which comes
up at 144.2 by default". This first part receives. Transmit needs a new K6 base (see
[Transmit](#transmit)).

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
| PTT | "TX: NEEDS NEW BASE" (PA10 low for 50 ms) |
| EXIT | leave |

Everything it changes (REG_47, 3D, 73, 43, 13, 7E, the squelch words, the speaker amp) is put
back when it leaves.

## Tests

`tests/test_k6_usbvfo.py` runs it on the emulated M0 with the real keypad matrix. The tests cover
the start on 144.200 in zero-IF USB, the step, side keys and step key, bands, typed frequencies and
the 18-630 MHz check, modes (CW tuned 700 Hz under), the gain key, PTT (and the cable's short
bytes not counting as PTT), a level-6 image's plain text, the stack, and putting every register
back.

## Transmit

Jeff's choice on 2026-12-25: the USB transmitter may key on 144-148, 222-225 and 430-450 MHz at
the radio's low power. Automated bench tests stay on 145.750 and 70 cm. 6 m stays receive only
(Jeff, later the same day): the K6's VHF low-pass filter is built for 2 m, so on 6 m the 2nd and
3rd harmonics (about 100 and 150 MHz) pass through it, and Tyler says 6 m needs a low-pass filter.
Once Jeff fits an outboard one, a short low-power 50.2 MHz carrier into a dummy load, measured on
the Pluto, decides whether 6 m opens.

Today's base can't do it, for three reasons:

- A module can't write REG_36, the PA's level. SSB from this chip is polar: the frequency
  follows the speech's analytic signal (the FSK modulator held on its "one" side, with REG_70's
  gain setting the offset), and the envelope goes on the PA's level. The Mini sends it this way
  (`radios/uv5rmini/mod/fmssb.c`, `ssblive_core.h`) and so does Tyler's K6 (flux_radio PR 46).
- The level-20 mic gate lets the mic on the air only on 430-450 MHz and the 145.750 / 223.440 test
  channels.
- The module transmitter's band lock is 144-148 and 420-450 MHz, so 222-225 MHz is refused.

API level 21 (this PR, not yet on the radio) lifts all three, with the gate written in C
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

### The transmit half

`c/k6/mod/usbtrx.c` is `usbvfo.c` built with `usbtx.h` at level 21 (menu name USB TRX, about
7.2 KB). On PTT, in USB only:

1. `tx_hz(dial - 600)`: the plain carrier sits 600 Hz under the dial, so the voice goes out 300-2700
   Hz over it, where the receive half hears it.
2. `tx_on`, the mic opened, REG_36 at its least for the modem's preamble, the FSK modem started at
   1200 baud and its bit clock then slowed to 5 baud, so its 512 bits of ones outlast the over.
3. 64 mic samples at a time through `radios/uv5rmini/mod/ssblive_core.h`'s `sl_block`, with this
   K6's table above. The Mini's live SSB core does the FFT band-pass and Hilbert transform, tracks
   the phase write by write through the table, and puts the envelope through the driver-gain
   ladder once every 8 writes, 1.75 ms ahead of the phase. The 64 writes become 64 pairs for the
   player. REG_36's APC byte is the radio's own low-power word's, read after `tx_on`, and each
   ladder code is cut to that word's fields, so no pair can fail the player's check.
4. On release, AG7EW in CW (a 700 Hz tone keyed by the envelope), the ring drained, everything closed
   and put back, and the receiver set up again.

Two things are still borrowed from the Mini. The ladder's levels are the Mini's: the K6's own need
a REG_36 sweep on a level-21 base. The envelope smoothing (about 250 Hz) is the Mini's too, which
suits a PA loop as slow as the 0x4819's (about 4 ms in Tyler's model).

A bench build (`-D UV_TX_TEST=MS`) keys by itself MS ms after the start, sends AG7EW, then sends a
test tone (`UV_TX_TEST_HZ`, 1000 Hz) for MS ms in place of the mic, then AG7EW again. It needs no
hands or sound, and the cable can stay in.

`tests/test_k6_usbtrx.py` runs that build in the emulator. It keys 600 Hz under 144.200, every
pair passes the gate at low power with no tick lost, AG7EW goes out first and last, and everything
is put back. The pairs, turned back into a carrier with the table, put the tone at 1000 Hz over the
dial, with the image more than 40 dB down. That model has no envelope and no radio, so the bench
decides the real figure.

### On the air (next)

This needs the level-21 base on the radio, flashed from this branch's CI bundle with the identify
and battery gates. The first transmit run goes on 145.750 at low power: the dial on 145.749, a 400
Hz test tone, AG7EW first and last, with the Pluto recording. The carrier trace shows where the tone
sits and whether the slowed modem holds, and an IQ slice shows the image and anything left at the
plain carrier.