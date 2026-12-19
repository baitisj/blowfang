# 3. Steering a carrier that won't steer

Chapter 2 said the Mini needs two controls: one for its carrier's frequency, one for its
strength. This chapter is about the first. An FM radio moves its carrier all the time, so this
sounds easy. It wasn't, and the way it was solved is a nice piece of detective work.

## A radio chip is a box of numbers

The Mini's radio chip, the BK4829, is controlled through **registers**: about a hundred small
memory slots, each 16 bits, numbered in hexadecimal (REG_30, REG_51, REG_70 and so on). One
register holds the frequency to tune to, another the power level, another how wide FM's swing
should be. The radio's processor writes numbers into them over a little three-wire connection, a
**bus**, one register at a time. Each write takes about **270 microseconds** (millionths of a
second) at the processor's normal speed: so at most a few thousand writes a second.

Nobody publishes a full description of these registers. What's known comes from data sheets of
older relatives (the BK4819), from other open-source projects' notes, and from measuring.

On the Mini, blowfang's own firmware runs the radio, and small programs called **RAM modules** can
be sent over the cable and run without changing the firmware. For safety the firmware decides
which registers a module may touch while the transmitter is on. The power amplifier's registers,
for instance, were off limits at first. That's why the first controls tried were the ones the
firmware already allowed.

## Normal FM won't do

When the Mini talks FM, its microphone's voltage pushes the carrier's frequency up and down, and
the chip filters that voice signal on the way: it cuts everything under about 300 Hz and over
about 3000 Hz. Steering a carrier for SSB means holding it at a chosen spot for a moment, then
another, then another. That needs a control that can sit still (0 Hz, which the voice filter
removes) and also jump quickly. Voice FM can't do the first.

## Control 1: the squelch code

FM radios can send a **digital squelch code** (CDCSS, or DCS) under the voice: a slow string of
bits, 134 a second, that tells a receiver "open up, this one's for you". Those bits move the
carrier slightly up for a 1 and down for a 0, and they're kept below the voice's 300 Hz so you
don't hear them.

Here's the trick. If every bit of the code is a 1, the carrier moves up and *stays* there. The
chip's register REG_51 sets how far the code moves it, and the firmware allowed modules to change
REG_51 while transmitting. Writing different numbers into REG_51 while the code sat on "all ones"
moved the carrier to different steady spots, from 190 Hz to 1680 Hz above the normal carrier,
and with one bit of the register changed, the same distances below it.

![How far each control moves the carrier, and how fast](figures/steering.png)

The orange lines in the figure are that control, measured with the Pluto. But the right panel
shows its weakness. Flip the carrier back and forth between two spots, faster and faster: at 150
flips a second it still makes the full jump; at 250 it only goes halfway; at 300 it doesn't move
at all. The squelch code's own filter, there to keep its bits out of the voice, smooths away
anything faster than about 250 Hz. Voice needs the carrier to move thousands of times a second.
This control is far too slow for it.

## Too slow for voice, fast enough for FT8

**FT8** is a digital mode hams use to make contacts with very weak signals. It sends 79 tones,
one after another, each held for 0.16 seconds, chosen from 8 tones 6.25 Hz apart. Slow, steady
tones: exactly what the squelch code can do.

A program on the bench computer turned an FT8 message, `CQ AG7EW CN87`, into a list of REG_51
numbers using the measured curve. The squelch control moves in steps of about 5 Hz, not 6.25 Hz,
so the list switches between two neighbouring numbers every 2 ms in the right proportion (called
**dithering**); the filter smooths that into the exact frequency in between. The Mini's firmware
won't transmit for more than 10 seconds at a time, and an FT8 message takes 12.6 seconds, so the
module lets go of the transmit key at 9.4 seconds and presses it again straight away.

The Pluto recorded it, and the bench's FT8 decoder, the same code the blowfang K6 uses, read it off
the air on 2026-12-16: `CQ AG7EW CN87`, 4 dB under the noise in its 2500 Hz window. A $15 FM
radio, sending FT8, with no change to its hardware.

## Control 2: a data modem holding its breath

The BK4829 also has a **data modem** for sending bits by FSK: frequency-shift keying, a 1 sent as
the carrier sitting a little high, a 0 a little low. FSK has no voice filter. Its register REG_70
sets how far a 1 moves the carrier.

Set the modem to its slowest speed, 50 bits a second, and give it nothing but 1s to send: the
carrier sits on its "1" side and stays there. Now write REG_70 while it holds: the carrier jumps
to the new spot. The blue lines in the figure: from 689 Hz above the normal carrier at the lowest
setting to 5549 Hz at setting 96. And the right panel: flipped between two settings as fast as
the bus can go, about 1700 times a second, it still makes the full jump every time. No filter at
all. This is the control the voice uses.

Two details matter later:

- The settings don't step evenly. From 0 to 32 each step is 21.7 Hz, from 32 to 64 it's 43.4 Hz,
  and above 64 it's 86.8 Hz: the register holds a small number and a multiplier, like a tiny
  scientific notation. The program must know the exact frequency of every setting, so each one was
  measured (the table [`fskhold_cal.json`](../../radios/uv5rmini/tools/data/fskhold_cal.json)).
- The carrier can only move up from the normal carrier, never below 689 Hz. So the SSB signal's
  dial is placed 600 Hz above the normal carrier, and setting 0, at 89 Hz above the dial, is a
  parking spot below the 300 Hz the receiver's filter lets through.

## The first voice

Using control 2 and only frequency, the Mini sent its first SSB voice on 2026-12-16, at 2000
writes a second. The Pluto's measurement of the carrier followed the planned frequencies almost
perfectly (a 0.994 correlation). Demodulated as USB, it was understandable but rough, like
someone talking through a buzzing tube: the "half an arrow" of chapter 2, with the strength stuck
on full. That's the first clip in the [introduction](README.md). The next step was the strength.

## Try it

1. A bus write takes 270 µs. How many writes a second is that at most?
2. FT8 tones are 6.25 Hz apart and the squelch control's steps are 5 Hz apart. To make a tone 2.5 Hz
   above one step, what fraction of the time should the list spend on the higher step?
3. Why can the squelch-code control send FT8 but not voice?
4. Setting 0 of the held modem sits 689 Hz above the normal carrier, and the dial is 600 Hz above
   the normal carrier. What audio tone would the receiver hear if the carrier parked there, and
   why doesn't the listener hear it?

<details>
<summary>Answers</summary>

1. 1 / 0.000270 ≈ 3,700 writes a second.
2. Half the time: switching evenly between 0 and 5 Hz averages 2.5 Hz.
3. Its filter removes anything that changes faster than about 250 times a second. FT8 changes tone
   about 6 times a second, which passes. A voice's frequency changes hundreds to thousands of
   times a second, which doesn't.
4. 689 − 600 = 89 Hz. The receiver's SSB filter only passes 300 to about 2800 Hz, so an 89 Hz tone
   is cut off before the speaker.

</details>

Previous: [Any signal is a spinning arrow](02-a-spinning-arrow.md) · Next: [The strength: an amplifier that only knows "on"](04-the-envelope.md)
