# 6. How good is it, and what's next

The Mini now sends SSB voice that people can understand, and FT8 that a computer decodes. This
chapter measures it like an engineer would, with test tones instead of speech, finds out what's
still wrong, and covers the rules for sending any of this.

## A grid of test tones

Speech is a hard test to learn from: everything changes at once. So the bench sent tones, one at a
time, in a grid: 8 frequencies from 400 to 2400 Hz, each at 4 strengths (full, −6, −12 and
−18 dB), with the receiver listening as USB. For each tone it measured three things:

- **Frequency:** every tone came out within 4 Hz of where it should be.
- **Level:** the strengths came out at about −6, −12 and −17 dB. Close.
- **Purity:** how much of what the receiver heard was the tone, and how much was something else.
  That one was poor: the tone was only 12 to 15 dB stronger than everything else together.

Most of the "something else" turned out to be pairs of extra tones, 120, 240 and 360 Hz either
side of every test tone. Those numbers point at the mains: wall power alternates 60 times a
second, and a charger that turns it into direct current leaves a ripple at twice that, 120 Hz, and
its multiples. The Mini had its charger plugged in, and the ripple was shaking the carrier's
frequency by about 30 Hz. The same lines sat on a plain, unmodulated carrier, so it wasn't the SSB
method's fault. Two days later, after the bench's power set-up had changed, the same grid's purity
was 26 to 29 dB.

Interesting detail: the hum hurt the test tones but not the voice. The best voice run scored the
same with the hum and without it (STOI 0.71 and 0.76, then 0.71 and 0.75). A voice's own
roughness hid it.

## Two tones at once

Then the bench sent **pairs** of tones together, the classic test for an SSB transmitter. Here the
Mini fails. Remember chapter 2's figure: two tones together make an envelope that beats at their
difference frequency, 200 to 1200 Hz for these pairs. That's faster than the envelope can follow
(chapter 4), so the beats come out wrong: the second tone too weak, and new tones that weren't sent
(**intermodulation products**) only 10 to 19 dB down. A ham SSB transmitter usually keeps those 25
to 35 dB down.

A voice is many tones at once too, so this is the same limit the voice runs into, seen clearly.

## What's left

The bench and the computer model agree on what limits the Mini now:

- **The envelope's speed.** The amplifier's driver codes don't settle when changed faster than
  every couple of milliseconds, so the envelope can't follow the beats between a voice's
  harmonics. The model says this also leaves the other sideband, the one SSB should delete, only
  about 25 dB down.
- **The write rate.** About 5,000 writes a second is all the bus allows. The model says the phase
  keeps getting better up to about 8,000. A faster way to write the chip's registers, built into
  the next firmware image, is the next step.

## Rules of the road

Transmitting is regulated. In the United States you need an amateur radio licence, and SSB voice
and FT8 are both allowed on the 70 cm band (420 to 450 MHz, with tighter local limits in some areas). All the tests here went out on
440.850 MHz, at a power below the Mini's own "low" setting, to a receiver a few feet away.

Every transmission must say who's sending it. The tests identified with the station's call sign,
**AG7EW**, in Morse code before and after. At first the Mini sent its Morse as an 800 Hz FM tone,
the way it normally does. On an SSB receiver that came out as three tones at once (1.0, 1.8 and
2.6 kHz): an FM tone isn't a single tone in SSB. So the module now sends the Morse *inside* the
SSB: the carrier parks at a spot that makes a 697 Hz note on the dial, and the amplifier keys it on
and off. One clean note, 98% of the power within 50 Hz of it.

## Why bother?

An SSB radio for 70 cm costs many times what the Mini does. The point wasn't to save money. It was
to find out what a cheap, closed, single-purpose chip can really do when you treat its settings as
raw materials. The same tricks (measuring every control, building tables, steering with a
computer-made list, closing the loop on the phase) work on other radios too, and the bench's
measurements are all public, so anyone can pick up where this stopped.

## Try it

1. Mains power in Europe alternates at 50 Hz. What hum lines would a European charger put on the
   carrier?
2. Two test tones at 1000 and 1300 Hz. At what rate does their envelope beat, and could the Mini's
   envelope follow it?
3. Why would an 800 Hz FM tone come out of an SSB receiver as several tones?
4. Name one thing you'd try next to make the Mini's SSB cleaner, and what you'd measure to know if
   it worked.

<details>
<summary>Answers</summary>

1. The ripple is at twice the mains frequency and its multiples: 100, 200, 300 Hz either side of
   each tone.
2. 300 times a second. The envelope's codes can change every couple of milliseconds (up to about
   100 Hz smoothly), so no: the beat comes out wrong.
3. FM at 800 Hz makes the carrier swing up and down 800 times a second. Swinging a carrier makes
   sidebands at 800 Hz, 1600 Hz and further from it. An SSB receiver hears each of those as its own
   tone, shifted by the dial offset: several tones, not one.
4. For example: a faster bus write in the firmware, measured by the tone grid's purity and the
   pairs' intermodulation, and by STOI on the same 11-second clip. Or a better envelope (one
   that settles faster), measured by the level error on fast changes. Any answer that names a
   change and a number to compare before and after is a good one.

</details>

Previous: [Chasing the phase](05-chasing-the-phase.md) · Next: [Glossary](glossary.md)
