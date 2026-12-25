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
the radio's low power. Automated bench tests stay on 145.750 and 70 cm. 50-54 MHz opens only after
a harmonic check: one short low-power 50.2 MHz carrier into a dummy load, measured on the Pluto.
The K6's VHF low-pass filter is built for 2 m, so the 2nd and 3rd harmonics, at 100.4 and 150.6
MHz, pass through it.

Today's base can't do it, for three reasons:

- A module can't write REG_36, the PA's level. SSB from this chip is polar: the frequency
  follows the speech's analytic signal (the FSK modulator held on its "one" side, with REG_70's
  gain setting the offset), and the envelope goes on the PA's level. The Mini sends it this way
  (`radios/uv5rmini/mod/fmssb.c`, `ssblive_core.h`) and so does Tyler's K6 (flux_radio PR 46).
- The level-20 mic gate lets the mic on the air only on 430-450 MHz and the 145.750 / 223.440 test
  channels.
- The module transmitter's band lock is 144-148 and 420-450 MHz, so 222-225 and 50-54 MHz are
  refused.

API level 21 (this PR, not yet on the radio) lifts all three, with the gate written in C
(`c/common/mic.c`):

- `mic_air_ok` takes 144-148, 222-225 and 430-450 MHz, each 10 kHz in from the band edge. 50-54
  MHz joins only in a build with `MIC_AIR_6M`, once the harmonic check passes.
- A module may write REG_36 while keyed inside that gate, and only at or below the radio's
  calibrated low power word, field by field (`mic_pa_ok`: APC target, driver gain, PA gain, and
  the reserved bit 6 only where the low word has it). REG_37 stays refused.
- `tx_hz(hz)` sets where the next `tx_on` keys, so the VFO transmits on its own dial instead of
  the pager's frequency. hz must be inside the module band lock, which now adds 222-225 MHz and
  50.190-50.210 MHz (the harmonic check's one carrier). The gate follows the frequency keyed.

`tests/test_k6_mic_base.py` checks these from a level-21 module in the emulator: keying on 144.200,
223.440 and 432.100 with the pager on 440.850, the envelope taking 0x40D7 and 0xAAD7 but not a
higher APC or PA gain, REG_37 and unkeyed REG_36 refused, and 50.200 keying with the envelope
still shut.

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

Still to come: the module's transmit half (mic, Hilbert transform, polar pairs, AG7EW CW ID),
then a keyed probe of the FD6818's held-FSK frequency against REG_70's gain on 145.750 at low
power, the Pluto listening.
