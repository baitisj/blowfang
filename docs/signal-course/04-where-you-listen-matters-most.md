# 4. Where you listen matters most

A **tap point** is the place in the receiver chain where your decoder takes its copy of the signal. Choosing it is the biggest decision in building a decoder. In this project, moving the tap point gained about 43 dB. Our cleverest decoder tricks gained a few dB at most.

## The tap that was nearly deaf

The first K6 decoders (for APRS, AIS ship signals and DMR) all used the IF tap from Lesson 2. On paper it looked ideal: the MCU sees the raw signal millions of times a second and can do any kind of demodulating in software.

In practice the tap is a 1-bit copy: each sample says only "above zero" or "below zero". Squashing a signal to one bit adds its own noise, spread evenly over everything the tap passes, and that noise is far louder than the receiver's thermal floor. It is like recording a concert by holding a phone up to a speaker during a bad call: the music is there, but the line's own crackle is louder than the quiet passages.

The numbers from the bench:

- The IF tap needs a signal of about **-79 dBm** to decode. Ham operators would call that a strong signal.
- <!-- SITE-SPECIFIC --> On the air at 144.390 MHz with a big antenna, the IF-tap APRS decoder found 11 packet openings in 15 minutes and decoded none. Real APRS at our site was 7 to 12 dB under its threshold.
- The chip's own FM path detects DMR down to about **-122 dBm**.

## Clever decoders, small gains

Before moving the tap point we tried rescuing damaged packets in software. Every packet carries a check value (a CRC, Lesson 5), so a decoder can try flipping its least certain bits until the check passes.

- APRS bit-flip rescue: **1 more packet out of 20**.
- AIS check-value rescue: **about 2.5 dB** better.

Compare those with 43 dB. That is the core lesson of this course: **tap point beats decoder tricks.**

## Moving APRS to a better tap

APRS moved in two steps:

1. To the chip's **tone receiver**. It read clean test packets but failed on real-world ones: any with **pre-emphasis** (most radios boost the high tone, so 2200 Hz arrives louder than 1200 Hz) or with noise only 12 dB under the signal.
2. To the chip's **plain FSK receiver used as a sampler**. Here the chip only answers its yes-or-no question 4,800 times a second (four answers per APRS bit), and our own software decides what the bits are. That read **137 of 140** bench packets cleanly, including the pre-emphasised ones.

The second step is a pattern worth remembering: let the chip do the part it is good at (a quiet, sensitive front end and fast sampling) and do the judging yourself, in software you can change.

## Why this sinks ACARS

<!-- SITE-SPECIFIC --> For ACARS the tap point we needed was the output of the chip's AM detector. That signal exists inside the chip, cleanly demodulated. But it goes only to the speaker, and the MCU can't reach it. The two taps the MCU *can* reach are the deaf IF tap (-79 dBm) and the FSK receivers, which only see the FM discriminator. ACARS carriers at our site were around -105 dBm. So:

- the IF tap is about 25 dB too deaf for them, and
- the sensitive taps are looking at the wrong property of the wave.

There was no good tap point for AM. Everything in Lesson 6 is an attempt to find a way around that, and each attempt hits the same wall from a different side.

## Try it

1. Why does a 1-bit copy of a signal add noise? (Hint: what information is thrown away when you keep only "above zero" or "below zero"?)
2. A rescue trick gains 2.5 dB. A new tap point gains 43 dB. How many times more power does each one buy?
3. You are designing a receiver for a new signal. Before writing any decoder code, what two questions should you ask about the tap point?

<details>
<summary>Answers</summary>

1. Keeping only the sign throws away how big the signal is at each moment. That rounding error behaves like added noise, spread over everything the tap passes, far beyond our narrow channel.
2. 2.5 dB is about 1.8 times; 43 dB is about 20,000 times.
3. Does the tap point carry the property the message is in? How does its noise floor compare with real signals at my site?

</details>

Previous: [Noise and the noise floor](03-noise-and-the-noise-floor.md) · Next: [Finding the start, and keeping time](05-finding-the-start-and-keeping-time.md)
