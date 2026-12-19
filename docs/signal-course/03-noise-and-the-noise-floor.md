# 3. Noise and the noise floor

Every receiver hears a hiss even when no one is transmitting. That hiss is **noise**, and the level of it is the receiver's **noise floor**. A signal weaker than the floor is buried, the way a whisper is buried in a crowded cafeteria. No decoder, however clever, can dig out a signal that is far under the floor.

Noise comes from three places:

- **Heat.** Electrons in every wire and transistor jiggle at random because they are warm. This **thermal noise** is set by physics and can't be designed away.
- **The receiver's own parts.** Each amplifier adds a little noise of its own.
- **The neighbourhood.** Computers, phone chargers, LED lights and power lines all leak radio hiss. Engineers call this **site noise**.

## Measuring with decibels

Radio signals range from strong enough to warm your hand to a hundred-million-billionth of a watt, so engineers use a scale of ratios, the **decibel** (dB):

- +10 dB means 10 times the power; +20 dB is 100 times; +30 dB is 1,000 times.
- +3 dB is about double; -3 dB is about half.

**dBm** means "decibels compared with one milliwatt". 0 dBm is 1 milliwatt. -30 dBm is a thousandth of that. Weak radio signals live around -100 dBm, which is 0.0000000001 milliwatt. More negative means weaker.

The gap between a signal and the floor is the **signal-to-noise ratio** (SNR), also in dB. A signal 10 dB over the floor has ten times the power of the noise.

## How low can a floor go?

Physics sets a limit, called **kTB**. At room temperature thermal noise is -174 dBm in every 1 Hz of bandwidth. A narrow radio channel is about 12,500 Hz wide, which is 41 dB more (10 × log10 of 12,500). So the best possible floor in that channel is about -174 + 41 = **-133 dBm**.

The K6 on 70 cm measured a floor of **-132 dBm**. Its radio chip, in other words, is about as quiet as physics allows. That matters for the next lesson: when a receiver built on this chip is deaf, the chip is not to blame.

## The levels that matter in this course

The chart below puts every level from our bench runs on one scale. The radio's own meter isn't calibrated, so treat each number as good to a few dB. Two things stand out:

![Real aircraft arrived 10 dB under the only path that let AM in. Signal levels in dBm at the K6 from the bench runs of 7 to 11 November 2026](figures/levels.png)

- The IF tap needs signals around **-79 dBm**. The chip's own FM path detects DMR down to about **-122 dBm**. That is a 43 dB gap: the chip's path hears signals about 20,000 times weaker.
- <!-- SITE-SPECIFIC --> Real ACARS carriers at our bench site arrived at **-103 to -106 dBm**. The only path that ever let AM data into the chip (the "zero IF" of Lesson 6) had a floor of **-93 dBm**. The aircraft were 10 dB *under* it.

## Measure the floor before you blame the decoder

One early mistake in this project: a decoder on the IF tap heard almost no APRS on 144.390 MHz, and we wrote down "144.390 is quiet here". It wasn't quiet. A handheld radio in the house was hearing a busy channel at the same moment. The receiver was deaf, and we blamed the air. The rule since then: **every listening run logs the noise floor** (the radio's RSSI, received signal strength) so a "nothing heard" can be told apart from "nothing could have been heard".

## Try it

1. How many dB is the gap between -79 dBm and -122 dBm? Roughly how many times more power is that?
2. A decoder needs its signal 10 dB over the floor. The floor is -132 dBm. What is the weakest signal it can read?
3. The ACARS carriers were at -105 dBm and the zero-IF floor was -93 dBm. What was their SNR? Could any decoder have read them there?

<details>
<summary>Answers</summary>

1. 43 dB, about 20,000 times the power (10^4.3).
2. -122 dBm.
3. -105 - (-93) = -12 dB: the signal was 12 dB *under* the noise, about one sixteenth of its power. No decoder on that path could read it.

</details>

Previous: [Inside a radio receiver](02-inside-a-radio-receiver.md) · Next: [Where you listen matters most](04-where-you-listen-matters-most.md)
