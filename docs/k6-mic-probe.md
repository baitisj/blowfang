# Can mic audio reach the K6's MCU?

Jeff asked on 2026-11-19 for a slim sotto 1200 encoder on the K6 (sotto's `docs/slim-encoder.md`)
and, once it fitted, chose "mic probe first": find out whether the microphone's audio can reach
the MCU with no hardware change, before anything is built on it. `docs/k6-fd6818-audio.md` had
the standing answer, "no": the mic goes to the FD6818's MICIN pin, and the chip hands the MCU
meters and decoder results, never samples.

This page is the probe: what was tried, what the radio said, and the one rule it needed. It
also holds a claim that was made and withdrawn the same evening ("the chip can put the mic on
that pin"), with the runs that took it down, because the way it went wrong is worth keeping.

## Short answer

**Read this first (2026-11-20 22:59 UTC, Jeff): every mic test below ran with the programming
cable in the K6's jack.** The cable sits on the mic line (as on the UV-380, whose USB cable
switches its internal mic out), so the negatives below say nothing about the mic: "no path to
the MCU" is untested. What stands: PA11 reads the chip's AF output, REG_64 is a 20 ms level
meter, select 4 with the TX DSP on is the receiver's raw baseband, and the "mic" sounds of
micp4/micp5 were the Pluto's carrier leaking in (their 120/240/360 Hz hum rides on the Pluto's
signal: it fell 2 dB per dB of Pluto power in micp5g). The retests are micout and micaf, below: the mic reaches PA11 keyed with the PA off.


- **The MCU has an audio input after all: the beep pin.** PA11, the voice prompts' PWM pin,
  shares a node with the FD6818's audio output. Run as a one-pin delta-sigma converter
  (`c/k6/mod/pa11adc.h`) it digitises whatever the chip puts on its AF pin, with no part added:
  the receiver's hiss reads 50 dB above the converter's own noise in 300-3000 Hz, and a 1 kHz
  tone sent to the K6 comes back at 39 to 41 dB SINAD.
- **The VOX pin is a dead end.** PA0 sits near 0 V in receive and shows neither a waveform nor
  a loudness.
- **The mic does not reach the MCU in receive.** With the mic ADC and the TX DSP switched on
  while the K6 receives (REG_30 bits 2 and 1; the PA off, nothing keyed), no AF output select,
  no GP0 select and no register carries the mic. For an hour select 4 looked like it did: a
  tone and a voice "played at the mic" came back on it. They had come by radio. That select is
  the receiver's raw baseband, and the Pluto that fed the room's speaker was leaking into it
  ("The correction", below; Jeff's ear caught it: "sounds like mic audio is mixed with fm
  audio").
- **Nor keyed, nor by the guide's "DISC baseband" mode.** Keyed with the PA off, every AF
  select is silent with the mic ADC on. REG_44 bit 0, where the FD6818 guide switches the mic
  pin into the receive audio chain, changes nothing on this chip. So the standing answer holds:
  **the K6's mic cannot reach the MCU without a hardware change.** The last runs were made
  again with Jeff at the radio hearing the tone (micr2a, "The repeat with a listener", below).
- **No flash was needed.** The probe sets the two bits over the chip's bus pins, under the rule
  API level 14 will give `fd_write` (below).

## The board

| MCU pin | Net | What it offers |
| --- | --- | --- |
| PA0 (ADC channel 0) | VOX_DET | Aura sets it up as "VOX mic level sense" and never reads it |
| PA11 (TIM1_CH4) | BEEP | PWM out through 4.7k / 3.9 nF / 4.7k / 22 nF / 22k / 1 uF to VOICE_IN, the speaker amplifier's input; the chip's AF output feeds VOICE_IN through 2.2k |
| PB1 | GP0 (CTCSS) | the chip's GP0 output: one digital line, its source picked by REG_34 (`docs/k6-i2s-probe.md`) |
| PB2 | amplifier enable | off = nothing sounds |

The mic itself reaches only the chip (MICIN, with the chip's own bias).

## Probe 1: no flash

Two modules on the image already on the radio (keyed main 305eb04, API level 13), uploaded
over the air by the Pluto on 440.850 MHz, read back from the serial log by
`tools/k6_micprobe.py`. The K6 keys nothing in either.

### voxcap: PA0 at 16 kHz while the speaker plays tones

`c/k6/mod/voxcap.c` samples PA0 with the ADC at 16 kHz (TIM17 as its clock) while TIM1 plays
square waves of 296 to 2000 Hz through the speaker amplifier: if the pin were a rectified,
lightly smoothed mic signal it would show the tone, or twice it.

Run micp1a, 2026-11-20 02:15 UTC:

| Capture | Mean (of 4,095) | Tone at f / 2f | |
| --- | --- | --- | --- |
| Q, no tone | 8.0 | | climbs from 0 to 15 |
| S, 1 kHz on for 64 ms | 22.6 | | one straight climb from 4 to 39, the same before, during and after the tone |
| a..f, steady tones | 29 to 39 | under 0.15 | level off at 39 |

The readings follow the sampling, not the sound: the node creeps up 30 mV as the ADC's sample
capacitor pumps it, and falls back when the sampling stops. It is a high-impedance node at
0 V. Nothing drives it in receive, so it carries no waveform and not even a loudness. (The
volume knob's position was not known for this run; the pin's rest level and its drift settle
the question without it.)

### afpin: PA11 as a converter on the AF output

The chip's AF pin reaches no ADC pin, but PA11 hangs on the same node behind 9.4k and two
small capacitors. Audio on the AF pin moves the 3.9 nF capacitor at PA11 by tens of
millivolts, far too little to cross a logic threshold by itself. `pa11adc.h` closes a loop
around the pin's input threshold instead, about 1.6 million times a second:

1. push the capacitor up a fixed step (the pin an output, high, for 6 CPU cycles),
2. let go and read the pin as an input,
3. if it read high, pull the capacitor down (an output, low, for 6 + 5 x hold cycles).

The share of "high" answers in each ninety turns follows the current the audio pushes into
the capacitor: a first-order delta-sigma converter whose comparator is the pin's Schmitt
input and whose integrator is a capacitor already on the board. The answers go through a
triangle-weighted count (a second-order CIC decimator), which gives a sample of 0 to 8,100 at
17.8 kHz with hold 3.

Step 1 is what makes it work. A plain loop (read, drive the opposite way) was tried too: it
reads exactly 0.500 with no noise at all, because driving the pin flips its Schmitt input and
the capacitor never leaves the dead band between the two thresholds. The fixed push leaves
the Schmitt input high every time, so every read is against the lower threshold.

Run micp1a, 2026-11-20 02:15 UTC (sample rate from the radio's own 100 us ticks):

| Capture | Mean | 300-3000 Hz rms (of full scale) | |
| --- | --- | --- | --- |
| m: AF output muted | 0.682 | 0.00017 | the converter's own noise |
| h: received audio, no signal | 0.683 | 0.0511 | +49.5 dB: the receiver's hiss, with the chip's 300 Hz-3 kHz shape |
| the plain loop, muted or not | 0.500 | 0.00000 | dead |

Run micp1b, 2026-11-20 02:27 UTC: the Pluto sends a 1 kHz tone at 2.65 kHz deviation on
440.850 MHz (-68 dBm at the K6), and the module captures it at four drive times:

| Drive time (hold) | Rest level | Sample rate | Tone, of full scale | SINAD, 250-3400 Hz |
| --- | --- | --- | --- | --- |
| 2 | 0.868 | 19.4 kHz | 0.092 | 40.7 dB |
| 3 | 0.682 | 17.8 kHz | 0.078 | 39.4 dB |
| 5 | 0.479 | 15.3 kHz | 0.062 | 32.0, 32.3 dB |
| 5, 180 turns a sample | 0.478 | 7.7 kHz | 0.059 | 32.9 dB |
| 8 | 0.332 | 12.6 kHz | 0.052 | 35.9 dB |

The SINAD takes in the whole chain (the Pluto's modulator, the chip's discriminator and
filters, the converter), so the converter is at least this good. Drive time 5 rests near one
half, where a first-order converter makes its strongest tones of its own, and it shows; 2 and
3 are the ones to use.

Two things the runs taught about the bench, not the radio:

- A module starts while the upload that carried it is still on the air: the Pluto's
  transmission runs on for about 8 s (repeats, then its Morse ID at 800 Hz, -68 dBm). The first
  run's "hiss" capture was partly that. A probe waits for the channel to go quiet first.
- The uploader waits for the K6's report, which comes only when the module returns. A tone
  sent while a module runs therefore follows a one-round upload that gives up, and the module
  waits for a carrier that stays (afpin: 20 s).

## API level 14: a module may switch the mic ADC

Probe 2 has to turn the chip's mic ADC on while it receives, which is REG_30 bit 2, and
`fd_write` refused REG_30 whole (it holds the RX/TX state). Level 14 (the Aura patch,
`mod_fd_write`) adds one exception, and no new call:

- a REG_30 write that changes only bits 0x0206 (bit 9 the AF DAC, bit 2 the mic ADC, bit 1 the
  TX DSP) is taken; any other change is still refused;
- the mic bit is refused while the PA is on (REG_36 bit 7), and `tx_pa(1)` clears it first:
  **a module can never put the mic on the air**;
- `tx_on`, `tx_off` and every retune write REG_30 whole, and the core's return to receive after
  the module does too, so nothing a module sets there outlives it.

The level outlives its first purpose. The mic is on none of these bits' selects, and Jeff kept
the level for the baseband tap (2026-11-19: "Keep baseband tap"): bit 1, the TX DSP, in
receive, with REG_47 select 4 ("The correction", below).

## Probe 2: the mic ADC on, with no flash

(Read this section with "The correction" after it: the measurements stand, the reading of
select 4 as the mic does not. Every "sound" pass here had the Pluto on the air on 445.850 MHz.)

Jeff chose (2026-11-19) not to flash for the probe: where `fd_write` refuses REG_30, the
module writes that one register over the chip's bus pins itself (PB3 SCN, PB5 SCK, PB6 SDA,
as Aura's driver does), under level 14's rule and no other: only bits 2 and 1 change, never
unless the chip is in receive with the PA off, and the register is read back
(`c/k6/mod/micadc.h`). On a level 14 image the same module goes through `fd_write`.

`c/k6/mod/micprobe.c` looks at everything the MCU can see in three states (0 as found, 1 the
mic ADC on, 2 the mic ADC and the TX DSP on), once with the room quiet and once with a 1 kHz
tone at the K6's mic. The tone comes from another radio in the room on 445.850 MHz, playing
what the Pluto sends there; the module tunes to 445.850 to wait for that carrier, then back to
its own quiet channel to measure. Per state and pass:

- PA11's converter on the AF pin at each of REG_47's sixteen output selects,
- GP0's line (PB1) at each of REG_34's sixteen output selects,
- every register 0x00-0x7F, the least and most of six reads,
- REG_64 and REG_6F read as fast as they come, and PA0.

Run micp2a, 2026-11-20 02:38 UTC (the K6 on 440.850 MHz, keying nothing):

**The AF pin in receive (state 0), no signal.** In-band rms of full scale, quiet pass / sound pass:

| Select | | Select | |
| --- | --- | --- | --- |
| 0 (mute) | 0.0002 / 0.0002 | 8 | 0.178 / 0.179 |
| 1 (received audio) | 0.076 / 0.065 | 9 | 0.091 / 0.073 |
| 2 | 0.0002 / 0.0002 | 10 | 0.0002 / 0.0002 |
| 3 | 0.079 / 0.088 | 11 | 0.079 / 0.079 |
| 4 | 0.026 / 0.026 | 12 | 0.079 / 0.070 |
| 5 | 0.026 / 0.027 | 13 | 0.102 / 0.099 |
| 6 | 0.078 / 0.045 | 14 | 0.081 / 0.075 |
| 7 | 0.040 / 0.026 | 15 | 0.0007 / 0.0008 |

Twelve selects carry the receiver's noise in one form or another, and none of them cares
about the sound in the room. State 1 (the mic ADC on) reads the same.

**State 2 (the mic ADC and the TX DSP on) silences the AF pin**: all sixteen selects sit at
the converter's floor (0.0002) in the quiet pass. In the sound pass fifteen still do, and
**select 4 reads 0.0026, with its energy at 1 kHz and 3 kHz**. This was read as the mic's audio
by way of the transmit side's audio chain. It was the Pluto's signal (below).

Nothing else followed the sound, or the Pluto:

- GP0: selects 9 and 11 wander by themselves in every state, 12 to 15 are bit streams whose
  density does not move at 1 kHz, the rest are constant.
- Registers: the meters at 0x61-0x6F differ between the passes in state 0 as much as in the
  others (the retune between the passes moves them), REG_64 (the VOX level) reads 8 and then
  4 in every state, and nothing reads fast enough to matter.
- PA0 stays at 0 to 2 counts.

### micpin: the hit, looked at more closely (and still misread)

`c/k6/mod/micpin.c` holds state 2 and select 4 and takes whole captures. Run micp3a,
2026-11-20 02:47 UTC, the same tone from the same radio:

| Capture | 300-3000 Hz rms | 1 kHz | 3 kHz | |
| --- | --- | --- | --- | --- |
| Q: the room quiet, the Pluto off | 0.00054 | | | three times the converter's floor |
| a: select 4, gains as found | 0.0023 | 0.0019 | 0.0018 | also 2, 4 and 5 kHz, and 120, 240, 360 Hz |
| b: REG_48's AF gain 2 at its most | 0.0030 | 0.0027 | 0.0020 | +2 dB |
| c: and REG_7D's mic sensitivity at its most | 0.0026 | 0.0022 | 0.0018 | no more |
| d: as c, drive time 2 | 0.0029 | 0.0023 | 0.0019 | |
| e: as c, select 5 | 0.00017 | | | the floor: select 4 only |
| f: as c, the TX DSP off again | 0.035 | | | the receiver's noise is back and covers it |
| L: as c, 0.72 s at 9 kHz | 0.0034 | 0.0025 | 0.0014 | the first one listened to |

Four separate captures carry the tone at 1,000 Hz with harmonics and a 120 Hz series; the quiet
capture and select 5 carry neither. At the time this read as a recipe for the mic (state 2,
select 4), with the 120 Hz series as hum from the monitoring radio's speaker and the harmonics
as that speaker's distortion. What the table does show:

- with the mic ADC alone, select 4 carries the receiver's noise; with the TX DSP on as well the
  receive audio stops and select 4 goes quiet until a strong signal is on the air;
- neither the AF gain register nor the mic sensitivity register moves the level by much, which
  was a hint: a mic signal would have followed REG_7D.

### micrec: three seconds of "speech"

`c/k6/mod/micrec.c` records as long as the scratch allows: the converter at 200 turns a
sample (8 kHz), each sample less its running mean, times 8, as 4-bit IMA ADPCM (25,584
samples, 3.2 s, in 12.8 KB), then dumped. `tools/k6_micprobe.py --out DIR` decodes it and
writes two WAVs: as recorded, and with the pre-emphasis undone.

Run micp4a, 2026-11-20 02:56 UTC: the Pluto sends a 12 s voice clip (a LibriSpeech reader) on
445.850 MHz, and the monitoring radio's speaker is a foot from the K6. 25,584 samples at
7,954 Hz, none clipped. The recording's loudness follows the clip's from 1.55 s in, which is
where the recording began (envelope correlation 0.62), with the speech only a few dB over a
steady floor. Jeff listened: "sounds like mic audio is mixed with fm audio".

Run micp4b, 03:03 UTC, the speaker moved to an inch from the mic: no louder. Above 600 Hz the
two recordings are the same size within 1 dB, the 120 Hz line doubled, and the match to the
clip fell to 0.26. A voice twelve times closer should have come up about 20 dB.

## The correction: it came by radio

`c/k6/mod/miclvl.c` holds the same state and select and takes one 84 ms capture a second for
48 s, in rotation: the route as above, the mic ADC off (the TX DSP alone), and REG_19's bit 15
flipped (the chip's mic AGC, on in 0x1041). Four runs, 2026-11-20 03:17 to 03:34 UTC:

**micp5d: a 1 kHz tone at the mic in steps of loudness** (the Pluto on 445.850 MHz at 3,000,
1,500, 750, 375 Hz deviation, then carrier only; the monitoring radio an inch from the mic).
Of full scale:

| Step | 1 kHz | 2 kHz | 3 kHz | 119 Hz |
| --- | --- | --- | --- | --- |
| full | 0.0020 | 0.0002 | 0.0018 | 0.0057 |
| half | 0.0003 | 0.0027 | 0.0004 | 0.0055 |
| quarter | 0.0037 | 0.0006 | 0.0002 | 0.0060 |
| eighth | 0.0014 | 0.0002 | 0.0001 | 0.0057 |
| carrier only | 0.0003 | 0.0003 | 0.0002 | 0.0058 |

The level does not follow the loudness: at half the fundamental is gone and the second
harmonic stands alone. No speaker does that. An FM signal's envelope does (Bessel terms of the
deviation, odd or even by the phase the modulation happens to stop at). The mic ADC bit and
the AGC bit change nothing in any step, and the 119 Hz series is there whenever the Pluto's
carrier is, tone or no tone.

**micp5e: Jeff's test, a 700 Hz tone on the K6's own channel** (the Pluto on 440.850 MHz, -71
dBm, nothing playing in the room). The carrier alone puts a line at 1,214 Hz on select 4,
0.010 of full scale: the carrier itself, shifted down by the difference between the Pluto's
frequency and the chip's. With the tone on, the line grows sidebands 700 Hz apart (524, 1,917,
2,619 Hz). **Select 4 with the TX DSP on is the receiver's baseband before any demodulator**,
which is what the BK4819's register notes call selects 4 and 5 ("baseband", for SSB).

**micp5f: the control, the stepped tone on 446.850 MHz**, a channel no radio in the room
listens to, so nothing plays. The K6 records the same table as micp5d, step for step (1 kHz
0.0021, 0.0004, 0.0036, 0.0015; the same 119 Hz series). The sound was never needed.

**micp5g: the Pluto's power stepped** (the quarter-level tone on 445.850 MHz at gain -30, -38,
-46 dB; the room's tone the same each time, since an FM receiver's volume does not follow the
signal's strength). The 119 Hz line falls from 0.0053 to 0.0008 for 8 dB less power, 16 dB,
and is gone at 16 dB less: a second-order leak, 2 dB for each dB. The tone goes with it. With
the leak gone and the speaker still an inch from the mic, no steady tone is left above 0.0004
of full scale (receive audio on the same pin: 0.06 to 0.09).

So the "mic route" was this: the Pluto's transmission is not pure FM (its carrier leak beats
with the FM signal, and it carries a 119 Hz ripple), a signal 5 or 6 MHz off the K6's channel
at -61 dBm reaches the chip's mixer, the mixer's second-order term turns that signal's envelope
into baseband, and select 4 hands the baseband to PA11. Every "sound" test had the Pluto on
the air, and none had the Pluto on the air without the sound until micp5f.

Three things to keep:

- **A sound source fed by a transmitter needs its control**: the transmitter on with no sound
  (another channel), or the sound with no transmitter. At gain -46 the Pluto still drives the
  room's radio and leaks nothing the converter can see: that is the clean way to play a sound
  at the K6.
- **The converter has a 1 kHz line of its own**, 0.0005 to 0.0012 of full scale with a second
  harmonic, there with no signal at all (most likely the firmware's 1 ms interrupt stretching
  one turn in every thousand or so). Test tones should sit elsewhere, and a firmware version of
  the converter on its own timer would not have it.
- **A wake carrier before the upload**: the K6 leaves its upload screen after 60 s and its
  EXPLORE screen can be deaf to the bench channel for a minute at a time (it was, for the first
  try at micp5d). The jobs since send 65 s of Morse ID on 440.850 MHz first.

## Two more tries, with a clean sound

Both use the Pluto at gain -46 dB to play a 1,300 Hz tone through the room's radio (no leak,
and clear of the converter's own 1 kHz line), and take the same captures with the room quiet.

**Nobody heard the tone in these two runs**, so they were repeated with a listener (below). The K6 read the Pluto's carrier on 445.850 MHz at -76 dBm both times, far above a
squelch, so the room's radio very likely played it. But whether it did, how loud, and where its
speaker sat at 03:44 and 03:48 UTC is not known (Jeff, asked afterwards: "I don't know if it
did. We should check again later"). The same holds for the receive sweep of probe 2, whose
only sounding passes had the leaking Pluto as their source. A negative here is only as good as
the sound at the mic.

**micdisc: the guide's DISC baseband mode** (run micp6a, 03:41 UTC). The FD6818 guide has a
mode for sets whose receiver is another chip: that receiver's discriminator goes into MICIN and
the chip runs it through its receive audio chain to AFOUT, switched on by REG_44 bit 0 with the
mic ADC beside the RX DSP. If this chip had it, the mic would come out of the AF pin like
received audio. `c/k6/mod/micdisc.c` flips the bit (0x8ED8 to 0x8ED9) and reads all sixteen
selects with the mic ADC on, and three with the TX DSP on too. The table is the receive table
of probe 2 again: the receiver's hiss on select 1 (0.062 of full scale) whether the bit is set
or not, the same twelve noisy selects, no 1,300 Hz anywhere. The bit does something else here,
or nothing (the guide describes chip ID 0x6818; this one reads 0x4819).

**mickey: keyed** (run micp7a, 03:45 UTC; Jeff chose "one keyed probe, then stop").
`c/k6/mod/mickey.c` keys up on 440.850 MHz (`tx_on`, the core's guards), sends AG7EW in CW with
the PA, then with the PA off and the chip still in its transmit state (REG_30 = 0xC1FA) sets
the AF DAC and mic ADC bits (0xC3FE, over the bus pins; never with the PA on, so the mic is
never on the air) and reads the sixteen selects, then four with the mic ADC off. Twenty
captures quiet and twenty with the tone: all forty sit at the converter's floor, 0.00014 to
0.00024 of full scale, with nothing at 1,300 Hz above 0.00007. Keyed, the chip puts nothing on
its AF pin at all.

The module was then given the rule every keying module has, to read the channel before each
key-up and refuse a busy one (-4), and run again unattended (micp8a, 04:24 UTC): both key-ups
went ahead on the quiet channel and the forty captures read the same floor (0.00014 to
0.00023).

## The repeat with a listener

Run micr2a, 2026-11-20 05:41 to 06:17 UTC. Jeff at the bench, his radio on 445.850 MHz with
its speaker at the K6's mic hole. The job armed first and waited: `c/k6/mod/keygo.c` showed
ARMED on the K6 and the job sent nothing until Jeff pressed a key (06:04:07 UTC). Then the
Pluto played the 1,300 Hz tone at gain -46 for three minutes ("Tone is indeed being sent"),
and the three runs followed, each with the same tone: micprobe (the receive sweep, states 0 to
2, all sixteen selects), micdisc and mickey. All loaded and ran (returns 6, 44, 40).

No capture of the 180 has a 1,300 Hz line. Each capture's fit at 1,300 Hz was set against the
median fit at thirty frequencies around it: the median ratio is 1.1 and the largest 3.3, in a
quiet capture as much as a sounding one, which is what 180 captures of noise give. The silent
selects stay at the converter's floor (0.00014 to 0.00024 of full scale) and the hissy ones at
the receiver's hiss, tone or no tone. Keyed, all forty captures sit at the floor again.

So the answer is measured: **the K6's mic does not reach the MCU in receive, keyed, or with the
DISC bit, with a tone that a listener heard at the mic.**

## mictx: the mic registers and the receive chain, keyed (2026-11-20)

Jeff, 2026-11-20 8:04 AM PT: "what if we pacified all the hardware that goes from the mic to
modulate FM and instead modulated AM, deactivated finals, and sampled BUZZER at the end of the
*transmit* chain?" mickey had done the keyed, PA-off half and found the AF pin dead, because a
keyed chip runs its transmit chain and not its receive chain (REG_30 0xC1FA against receive's
0xBFF1: the RX link bits 13-10 and the RX DSP, bit 0, are off). The chip has no AM transmitter
(its TX DSP frequency-modulates the synthesizer), so `c/k6/mod/mictx.c` tries what is left
without hardware, keyed on 440.850 with the PA off after its CW ID, as mickey:

- the mic level registers while the TX DSP runs: REG_64 (the voice amplitude that VOX and other
  firmwares' mic bar read), REG_6F (AF TX/RX amplitude), REG_63 and REG_65, back to back (an
  fd_read takes about 117 us, so 8.5 kHz) and every 2 ms (an envelope), with the mic ADC on and,
  as a control, off;
- the receive chain switched on beside the transmitter (REG_30 0xFFFF: RX link, AF DAC, RX DSP,
  mic ADC, TX DSP all on), so whatever the transmit chain makes can reach a demodulator: the AF
  pin through PA11 at selects 1 (FM), 4 (raw baseband), 5 (USB), 7 (AM), 8 (FSK) and 9, two of
  them again with the TX DSP off, and the registers again in that state.

Sound with no transmitter near the K6's channel: the bench runner's `ic7100.af` step turns up
the IC-7100's speaker (Jeff: "L AF 0.2 ... cacophony right at the bench where the K6 is
sitting"), tuned to 445.850 where the Pluto sends a 1,300 Hz tone gated 250 ms on and off. The
control run puts the same Pluto signal on 446.850 with the IC-7100 still on 445.850: the same
radio signal in the room, and no sound. A register that follows the mic shows the 2 Hz gate in
its 2 ms captures, or the 1,300 Hz tone in its fast ones, in the sounding run only.

**Run mtx1a** (19:13-19:17 UTC, unattended, IC-7100 AF 0.004 -> 0.200 -> 0.004, Pluto -46 dB,
the K6 read the sound's carrier at -74 dBm). Both builds ran whole (returns 40, 40):

- **REG_64 is a level meter, not audio.** It holds each value for about 20 ms (ten 2 ms reads
  alike, 260 back-to-back reads over 30 ms all one value), so at best it is a 50 Hz loudness
  envelope. It reads 0x7Cxx-0x7Exx for the first 20 ms after the mic ADC comes on, then 14-18
  with the mic ADC on and 0 with it off. With the tone: 15.6 against 15.3 quiet in the sounding
  run, 15.9 against 16.0 in the control. It did not follow the sound. Either the IC-7100's
  speaker was too quiet at the K6's mic (no one listened this time) or the meter needs a voice
  close up. Either way, 50 values a second cannot carry speech.
- **REG_6F** sits at 34-37 (6 with the mic ADC off), REG_63 at 0x2B00-0x2C00 and REG_65 at 127:
  none moves with the tone.
- **The receive chain forced on while keyed (REG_30 0xFFFF) gives nothing.** The AF pin stays at
  the converter's floor at every select (sd 0.0004-0.001 of full scale, nothing at 1,300 Hz).
  With the TX DSP off as well (0xFFFD), select 1 carries the receiver's hiss again (sd 0.05), so
  the receiver runs, but it hears no mic. REG_64 reads a fixed 32,150-32,305 in that state.

So moving the mic toward the buzzer doesn't work either: keyed, nothing faster than a 50 Hz level
meter carries the mic, and nothing at all reaches the AF pin.

## mic64: does REG_64 hear the IC-7100 at all? (2026-11-20)

Jeff: "Prove to yourself that the IC-7100 is actually producing tone by measuring a change in
REG_64. Try modulating AF from 0 to 0.3." mtx1a's REG_64 captures were only 0.55 s long.
`c/k6/mod/mic64.c` waits for the job's first tone on 445.850, keys up on 440.850, sends its CW
ID, then with the PA off and the mic ADC on reads REG_64 every 20 ms for 105 s (5,252 samples),
while the job sends the tone again and again and steps the IC-7100's AF between them (0.3, 0,
0.15, 0, 0.3, 0). The serial log's time stamps line the samples up with the runner's steps
(sample 0 is 0.5 s after the `mic64 go` line). `tools/k6_micprobe.py` prints a line a second.

**Run m64a** (20:09:09-20:10:54 UTC, unattended; the Pluto's 10 s tone on 445.850 at -46 dB,
the K6 reading its carrier at -74 dBm; IC-7100 AF 0.30, 0, 0.15, 0, 0.30, 0 between sends).
REG_64 sat at 138-140 (one-second means; single reads 132-149) the whole 105 s: the same with
AF 0.30 and the tone playing as with AF 0, and the same between sends with no carrier at all. It
did not move with the IC-7100's level, so it can't prove the IC-7100 made a sound. (In mtx1a it
read 14-18; there REG_47 was at select 1 for those captures, here at its receive value 0x6040,
which suggests REG_64 measures something on the AF side rather than the mic.) With micr2a's
result (Jeff heard the tone at the mic, and no register followed it in receive), REG_64 has not
followed a sound at the K6's mic in any state tried.

## micout: mic64 with the cable pulled (2026-11-20)

`c/k6/mod/micout.c` is mic64 built with `MIC64_OUT`. Nothing the K6 says with the cable out
reaches the logger, so the screen runs the bench: PULL CABLE / THEN ANY KEY; then QUIET PLEASE
while it waits for the sound's carrier on 445.850 MHz and records REG_64 keyed with the PA off
(105 s, every 20 ms); TALK NOW for the last 1,000 samples (20 s), when the person at the bench
talks into the mic; then key-down and PLUG CABLE IN / THEN ANY KEY. Only after that key does it
send its lines, mic64's own plus `mic64 out talk=N` (the first TALK NOW sample). The sound is the
Pluto at gain -46 playing a 1,300 Hz tone keyed by micscan's 31-chip m-sequence (100 ms chips,
nine periods) through the IC-7100 on 445.850 MHz: once at AF 0.3, once at AF 0 as the control.
A level meter that hears the room correlates with the pattern whatever the alignment, and the
talk window needs no pattern at all.

**Run mout1a** (2026-11-21 01:25-01:29 UTC, Jeff at the K6, cable out). REG_64 follows the
IC-7100's speaker: in the AF 0.3 pass every 3.1 s period of the m-sequence correlates at about
0.70 (the best of shuffled data: 0.08), at the same lag (28 samples) every period, the tone's
on-chips 7 counts above its off-chips; the Pluto's closing Morse ident, still at AF 0.3, lifts
REG_64 from 141 to 167-192. The AF 0 pass and the last 20 s read 0.09-0.15: noise. With the
cable in (m64a) REG_64 sat at 138-140 whatever the AF. The cable was the whole of it.

## micaf: the AF selects with the cable out, scored on the radio (2026-11-21)

`c/k6/mod/micaf.c` takes each capture (PA11 at hold 3, ~17.8 kHz, 1,024 samples after 2,400 to
settle) and keeps only its variance and Goertzel powers at 1,300 Hz (the tone) and 1,150, 1,450
and 1,700 Hz (`cableout.h` runs the screen as micout does). 36 configurations a pass: receive
with the mic ADC and TX DSP on, selects 0-15; keyed with the PA off, selects 0-15 with the mic
ADC and 1, 3, 4, 9 without. Three passes: quiet, the Pluto's steady 1,300 Hz tone (gain -46,
445.850 MHz) through the IC-7100 at AF 0.3, and the same at AF 0.

**Run maf1a** (01:41-01:54 UTC, Jeff at the K6, cable out). Tone over the mean of the three neighbours, and rms in
counts of 8,100 (the converter's floor: 2.9):

| Keyed, PA off, mic ADC on: select | 1 | 3 | 4 | 5 | 9 | 11 | 12 | 13 | 14 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| AF 0.3: tone / neighbours | +28.2 | +31.6 | **+33.6** | +27.9 | +32.8 | +30.2 | +33.2 | +28.2 | +31.7 |
| AF 0.3: rms | 10.5 | 13.2 | 12.3 | 14.1 | 13.3 | 13.9 | 12.7 | 15.9 | 13.3 |
| AF 0 (control): rms | 3.0 | 3.7 | 3.9 | 3.5 | 3.2 | 4.0 | 3.5 | 3.5 | 3.6 |

The other keyed selects, and every keyed select with the mic ADC off, sit at the floor in all
three passes. In receive, selects 1, 3-5, 9, 11-14 carry the receiver's hiss (rms 14-50) in
both sounding passes alike, with no tone. The quiet pass, run straight after the pull, was loud
on the keyed mic selects (rms 42-76) with no tone: handling noise at the mic.

**So the K6's mic reaches the MCU with no hardware change**: keyed, with the PA off, the mic ADC
on (REG_30 bit 2) and the AF DAC on, the chip puts the mic on its AF output at nine selects, and
PA11's converter reads it. Not in receive. `c/k6/mod/mickrec.c` records 3.2 s of select 4 that
way, cable out, for an ear.

## micgain: the mic AGC bit and REG_7D (2026-11-21)

`c/k6/mod/micgain.c` keys as micaf does (PA off, mic ADC and AF DAC on) at select 4 and scores
ten settings a pass the same way, plus each capture's lowest and highest sample: REG_19 bit 15
clear (the mic AGC on) or set (off), each with REG_7D's mic sensitivity [4:0] at 0, 8, 18, 24
and 31. Each setting gets 300 ms to settle. Four passes, with the IC-7100 at AF 0.1, 0.2, 0.3,
and 0 as the control, playing the Pluto's 1,300 Hz tone (gain -46, 445.850 MHz).

**Run mgn1b** (03:29-03:31 UTC, Jeff at the K6, cable out). Tone amplitude in counts of 8,100:

| Setting | AF 0.1 | AF 0.2 | AF 0.3 | AF 0 (control) |
| --- | --- | --- | --- | --- |
| AGC on, 7D 0 | 0.2 | 0.6 | 1.7 | 0.1 |
| AGC on, 7D 8 | 0.2 | 1.1 | 2.3 | 0.3 |
| AGC on, 7D 18 | 0.1 | 1.6 | 4.4 | 0.2 |
| AGC on, 7D 24 | 0.4 | 1.9 | 7.1 | 0.1 |
| AGC on, 7D 31 | 0.9 | 3.1 | **12.0** | 0.2 |
| AGC off, 7D 0 | 0.1 | 0.7 | 2.0 | 0.1 |
| AGC off, 7D 8 | 0.3 | 0.7 | 3.1 | 0.1 |
| AGC off, 7D 18 | 0.2 | 1.6 | 5.7 | 0.2 |
| AGC off, 7D 24 | 0.5 | 2.1 | 7.6 | 0.2 |
| AGC off, 7D 31 | 0.9 | 3.1 | 11.6 | 0.3 |

- **REG_7D works:** 0 to 31 is about +17 dB at AF 0.3 (and +14 dB at 0.2), rising all the way. Use 31.
- **REG_19 bit 15 does nothing here:** on and off agree within 1 dB at every level, and the
  loud pass shows no compression. On this keyed path the mic AGC is out of the loop.
- **Lots of headroom:** the loudest tone is 0.15 % of full scale, and the widest capture spans
  56 counts of 16,200. A recorder can multiply on the MCU long before it clips.

The first try (mgn1a, 03:12 UTC) scored nothing: its job played the tones before Jeff's key
press. mgn1b started them from the line the K6 says on that key press, cable still in. The
K6's CW ID at the start of each pass keyed on top of the tone (Jeff heard it), but before the
captures. With the cable out the job can't read the log, so micgain now cues each pass over
the air instead (Jeff's suggestion). The K6 sends its CW ID as a "ready" call and keys down.
The job's `pluto_bench.py cue` hears the call and only then sends the tone. The K6 captures
while the tone plays, and the next call waits until the tone has gone.

**Run mgn1d** (04:21-04:24 UTC, cable out, cued): 4 of 4 calls heard; it repeats mgn1b within
2 dB (REG_7D 0 to 31 is +15 dB, flat above 24 with the AGC off; the AGC bit does nothing).

**Plan 2** (`MG_PLAN 2`, staged as mgn2a for a daytime run, Jeff 2026-11-21: "prioritize the
analog gain settings before we apply digital gain"): REG_48 already reads 0x82df (AF DAC gain 15
of 15, and micsotto sets AF gain 2 to 63), so plan 2 scores, all at REG_7D 31, the chip's TX
compressor (REG_29 2:1, 4:1, 2:1 with a 0 dB point of 64; REG_31 bit 3), TX pre-emphasis off
and the TX 300 Hz high-pass off (REG_2B), REG_40's deviation at its most, and PA11's converter
at hold 2.

## mickrec: a voice at REG_7D 31, cued (2026-11-21)

`c/k6/mod/mickrec.c` records a cable-out ADPCM take keyed with the PA off at REG_7D 31, cued
like micgain, with a digital gain on top of its x8. GAIN 8 clipped 14 % (mkr2a, voice251 from
the IC-7100), GAIN 3 with a 9 dB louder clip 34 % (mkr2b); GAIN 1 recorded Jeff's own voice
cleanly (mkr2d, 05:29 UTC, 0.13 % clipped). Jeff's takes ran as local jobs on hamlet and never
went to the public jobs branch. `tools/k6_mic2sotto.py` turns a take into sotto 1200 on the PC.

## micsotto: the mic coded live as sotto 1200 (2026-11-21)

`c/k6/mod/micsotto.c` runs PA11's converter from TIM17's update interrupt (W_IRQ turns every
125 us, 8 kHz) through the SRAM vector copy, as fmsotto takes its DMA interrupt, and codes the
samples live with the slim sotto 1200 encoder in the foreground (fmsotto's SPI glue: the
codebook and the cell deck in library slot 14). The superframes stay in RAM (about 3.4 s), go
out as hex after the replug, and go to the core's message store, so the K6 plays them.

| Run (UTC) | W_IRQ | Interrupt CPU | SPI reads | Blocks lost | Superframes |
| --- | --- | --- | --- | --- | --- |
| msot1a 05:4x, Jeff's voice | 96 | 54 % | 11 % | 97 of ~480 (20 %) | 95 (3.8 s) |
| msot1b 06:07, Jeff's voice | 48 | 28 % | 11 % | 0 | 86 (3.4 s) |

- **The first radio run worked**, and Jeff heard his coded voice on the K6's speaker (key 5 on
  RAM ARENA replays the stored message).
- **msot1a played into the cable:** the core plays a message only once the module returns, and
  the cable in the jack mutes the speaker. micsotto now asks for the cable out again after the
  dump, and only then returns.
- **Uploading another module wipes the stored take.** Let the listener hear it first.
- **The cue is fragile:** it fires on any 1.5-15 s burst. msot1b's first tries lost it to a
  2.1 s burst right after the upload and a weak 5.2 s one (ADC peak 12; the K6's call reads
  63-66). `pluto_bench.py cue` now takes `--min-s`, `--max-s` and `--min-peak`.

**micspi** (`c/k6/mod/micspi.c`, level 15): micsotto writing its superframes into the SPI
outbox (outbox.h) four at a time as they come, so a take runs up to 60 s; no cue (the screen
says TALK NOW after the CW call) and any key ends the take. The outbox is erased before the
first keying; level 15's fl_prog takes an outbox page while keyed with the PA off (the mic is
live only then). The header goes last, so fusotx.c can send the take as FuSotto. The hex comes
back from the outbox after the replug, and the first 20 s play.

## GP0 mic stream: micgp0, the converter read before the audio path (2026-12-23, desk only)

Tyler Carr's flux_radio PR 46 (MIT) found a cleaner way in than the beep pin: REG_34 code 12
puts the mic converter's own 1-bit sigma-delta stream (about 6.5 Mbit/s) on GP0, which is PB1
on the K6. COMP1 watches PB1 (input 4, against its DAC at 112 of 127) and gates TIM3, which
counts CPU clocks while the stream is high; TIM15 runs free beside it. Reading both counters
together every 12,000 clocks gives an 8 kHz integrate-and-dump sample, 2 x high - elapsed. He
measured 45.5 dB SNR this way against 26.7 dB for sampling the pin by DMA. Our base uses
TIM1, TIM6 and TIM14 and modules use TIM17, so TIM3, TIM15 and the comparator are free, and the
chip settings (REG_18, REG_34, REG_50, REG_7D, REG_33 bit 8, REG_30's mic bit keyed with the PA
off) are all writes the base already lets a level-13 module make. No flash is needed.

- `c/k6/mod/gp0gate.h`: the reader. It refuses (-10) if TIM3 or TIM15 is already clocked,
  saves and puts back the comparator, PB1's mode and pull, and the clock enables, and resets
  both timers on the way out.
- `c/k6/mod/micgp0.c`: mickrec's run (cable out, cue, keyed with the PA off, the same REG_36
  check every 512 samples), recording GP0 first and then (MG_AB 1) the PA11 route for as long
  again, in the same keyed state and the same sound. Raw 16-bit (MG_RAW 1) or IMA ADPCM.
- `tools/k6_micprobe.py`: reads the micgp0 lines, keeps a WAV per half, and prints each half's
  rest level, level, tone and SINAD, late reads, and a closing "GP0 +X dB SINAD over PA11" line.
- `tests/test_k6_micgp0.py`: runs the module in the K6 emulator against a modelled stream (a
  first-order modulator, so its own floor is about 34 dB; the test asks the module to lose
  less than 4 dB to it), checks every register and peripheral is put back, that the mic bit is
  set only after the PA is off, and the refusals (timer busy, PA on, no key, small scratch).

Not run on a radio yet: the bench radios were away. The bench step is one micgp0 take beside
mickrec's, cable out, on the bench channel. Live use (mic sotto, or the mic while the PA is on)
is a base change (a shared mic API and the transmit gate in each base) and waits on Jeff.

### The first take, and gp0diag (2026-12-24)

The take ran on 2026-12-24 (cable out, a phone near the mic playing 200, 300, 450, 700 and
1000 Hz together). The PA11 half heard the tones (200 Hz 11 dB and 300 Hz 4 dB under 1 kHz). The
GP0 half was flat: its level at rest was -1.0002 of full scale, so TIM3 never counted, and the
comparator never once saw PB1 high. So the route doesn't work on our 0x4819 K6 as gp0gate.h
sets it up, and `c/k6/mic_k6.c` (the base backend) must not be flashed until it does.

`c/k6/mod/gp0diag.c` finds out which part fails. It runs receive only, cable in, with no sound
and no hands:

- `gd pin if/mic0/mic`: PB1 read as a plain input, with GP0 on the IF stream (code 13, the one the
  K6's IF receivers read), on code 12 as receive leaves REG_30, and on code 12 with REG_30's MICIN
  bit set. Edges there mean the stream reaches the pin.
- `gd pin 30= hi= lo=`: PB1 with GP0 held high and low.
- `gd comp`: the comparator's registers read back after gp0gate.h's writes. All zeros means no
  comparator there, or its clock is off. Then TIM3's share of TIM15's time, first ungated
  (`free`, 1000 if TIM3 counts at all), then per thousand with GP0 low, high, on the IF stream and
  on the mic stream (`l h i m`, about 0, 1000, 500 and 500 on a working route), and COMP1OUT low
  and high (`o`).
- `gd sel 0-7` and `gd dac=32/64/96/112`: the same for every comparator input and four
  thresholds, in case PB1 is another input on this part.
- `gd back`: REG_30, REG_33, REG_34, the comparator, the timers' clocks and PB1, read back.
- `gd key` (keyed, PA off, on 440.850 only, after the CW ID): the mic stream on code 12 under
  five sets of chip registers. Tyler Carr's sotto voice works with the K6's own mic on his 0x4819
  "Orange" (flux_radio daa8f70d, 2026-12-23), with the same comparator setup as gp0gate.h. On that
  chip his route sets only REG_30's MICIN bit. It leaves REG_47/48 and REG_50 alone, ORs 0xF807
  into REG_18, sets REG_7D's low bits to 31, then clears REG_33 bit 8, sets REG_34 to 12 and waits
  800 ms. micgp0's take differed in three ways: it also set REG_30's AF DAC bit, REG_50's TX mute
  and AF select 4 (REG_47/48), all for the PA11 half. The variants are Tyler's set (`t`), then
  `+dac`, `+mute` and `+sel` added one at a time, and `-mic` (Tyler's set without MICIN) as the
  control. Each line gives the comparator's share (`m`, about 500 when the stream runs) and PB1's
  edges.

**The bench run (job k6-gp0diag-b, 2026-12-24, cable in, no sound):** every part works.

- PB1 carries the IF stream and the mic stream: about 12,000 edges in 20,000 reads, about half ones.
  The mic stream runs in receive even without MICIN.
- The comparator is there and switches. Its registers read back as written. TIM3 counts ungated.
  With GP0 held low and high it gives 0 and 1000 per thousand, on either stream about 505, and
  COMP1OUT follows.
- PB1 is COMP1 input 4, as Tyler found. Input 1 reads high whatever GP0 does. Thresholds 64 to 112
  all work; 32 reads all ones.
- Keyed with the PA off, the mic stream runs under all four sets, Tyler's 0x4819 one and micgp0's
  full one alike (m = 505 or 506). Without MICIN it sticks high (m = 1000), not low.

So micgp0's set-up was right, yet its take saw TIM3 count nothing: its rest was all zeros (-1.0),
which no setting here produces. What differs is that the take was the first gg_start after a boot,
and gp0diag ran after the take's gg_stop had reset TIM3. A timer's registers outlive its clock. The
boot left COMP's CSR at 0x00080012, so something before our firmware sets that block up, and it may
have left TIM3 with a prescaler or a mode that gg_start didn't overwrite. gp0gate.h now resets both
timers before setting them up. gp0diag prints TIM3 as it finds it (`gd t3`), so a run straight
after a boot will show what was there.

**That theory failed its test (jobs k6-gp0reset-a and -b, 2026-12-24).** Each job rebooted the K6
by the watchdog (doghang), then ran gp0diag as the first use after the boot. TIM3 and TIM15 sat at
their reset values (PSC 0, ARR 0xFFFF, CR1 0), and the comparator read normally with and without
the reset (h=1000, i about 505, m about 507). The reset stays in gp0gate.h as hygiene
(`GG_RESET=0` builds the old set-up), but the flat take is still unexplained. Next is micgp0's own
take with no key and no sound carrier (`MG_NOWAIT=1`, cable in), straight after a reboot.

**Found (2026-12-24).** The hands-free take read flat too (jobs k6-micgp0-nowait-c, -d and -e).
-d printed the gate just before the GP0 half: the comparator, TIM3 and PB1 were all set up right,
and TIM3 counted nothing in 1 ms. -e set the gate up before keying and was just as flat. The cause
was micgp0's REG_33 write. It read REG_33 before `tx_on` and wrote that value back with bit 8
cleared after keying. Keying lights the red TX LED (REG_33 bit 5, `fd6818.rs` `set_tx_led`), and
the core refuses a module's REG_33 write that changes any bit but 8 and 0. So the write was
refused, GP0 never drove PB1, and the comparator saw a floating pin. gp0diag escaped only because
its receive part had already left GP0 driven before it keyed. micgp0 and gp0diag now clear bit 8
on REG_33 as it reads after keying, and micgp0 checks that it took (-11 if not). The emulator's
`tx_on` now lights the LED in REG_33, which makes the old micgp0 fail its test. The base's mic path
(`pager.rs`) reads REG_33 fresh, so it never had this bug.

The fixed take (k6-micgp0-nowait-f, cable in, a quiet room): TIM3 high for 0.506 of the time, the
GP0 half's rest +0.013 of full scale, room noise rms 0.0014. The route works on our K6.

**The tone take (2026-12-24 evening, job k6-micgp0-tones-f, K6 on main 3643af3).** The operator
played `tools`' five-tone chord (200, 300, 450, 700, 1000 Hz) from a phone at the mic, cable out.
Each tone's level under its own route's 1000 Hz, GP0 minus PA11: 200 Hz -0.7 dB, 300 Hz -1.7 dB,
450 Hz -2.3 dB, 700 Hz -1.3 dB. So the two routes have nearly the same low end; GP0 carries no
extra high-pass worth fixing. (An earlier take the same evening, k6-micgp0-tones-e on the image
before 3643af3, had the phone speaker's highs cut by its crossover, so its 1000 Hz was too weak to
serve as the reference.)

`tests/test_k6_gp0diag.py` runs it in the emulator against a working route, a comparator that
holds its registers but never switches, one that isn't there, PB1 on another input, and a chip
whose stream stops under the TX mute, and a TIM3 left with a prescaler (gp0gate.h's reset clears it). It also checks the transmit rules: 440.850 only, AG7EW,
keyed once, and the mic bit only with the PA off.

## Where this leaves the K6

(Written before the cable was noticed. Superseded by micaf above: the mic does reach the MCU, keyed with the PA off.)


- **The mic:** no path to the MCU. In receive, keyed, with the mic ADC and the TX DSP on or
  off, and with the guide's DISC bit: no AF select, GP0 select or register carries it. What is
  left is hardware (a wire from the mic to an ADC pin), which Jeff has ruled out. The repeat
  with a listener (micr2a) confirmed it. The probe stops here.
- **Received audio is within the MCU's reach** by the beep pin: the slim sotto 1200 encoder
  (27 % of the CPU, sotto's `docs/slim-encoder.md`) can be fed from a voice the K6 hears on FM.
  For that the converter belongs on a timer interrupt in the firmware: as a module it takes the
  whole CPU while it runs (constant-time bit-banging), so a recording is as long as the RAM
  that holds it. About 75 CPU cycles a turn at 200 kHz is 16 % of the CPU and, by the
  first-order rule, still some 40 dB in a 3 kHz band.
- **The baseband select is a find of its own**: with the TX DSP bit on, select 4 gives the MCU
  the channel before the FM demodulator, as audio (a carrier 1.2 kHz off tune is a 1.2 kHz
  tone). That is a second way to a receiver in software, beside GP0's 1-bit stream
  (`docs/k6-i2s-probe.md`), and it needs API level 14 or the bus-pin write. Jeff kept level 14
  for it.
