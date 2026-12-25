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

The next K6 base flash after level 20 carries a gate written in C (`c/common`, like `mic.c`):
REG_36 writes while keyed, capped at the radio's calibrated low power, and the band lock above.
