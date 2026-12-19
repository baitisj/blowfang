# 4. The strength: an amplifier that only knows "on"

An FM transmitter never needs to change its strength while it talks. FM's sound is all in the
frequency, so the Mini's power amplifier is built to switch on at one level and stay there. SSB
needs the opposite: the strength has to follow the voice's envelope (chapter 2), loud on a vowel,
soft on a breath, nearly off between words. This chapter is about teaching the amplifier to do
that.

## Decibels, quickly

Radio people measure strength ratios in **decibels** (dB). Every 10 dB is a factor of 10 in
power: −10 dB is a tenth of the power, −20 dB a hundredth, −30 dB a thousandth. Every 3 dB is
about a factor of 2, and every 6 dB is a factor of 2 in the wave's height (its amplitude).
Speech has a big range: the gap between a loud vowel and a soft "f" sound can be 30 dB or more.

## Opening the gate

The amplifier is set by the chip's register REG_36. It has two halves: a **bias**, which sets how
hard the amplifier's transistor is turned on, and a **driver gain**, which sets how strongly the
stage before it pushes. For safety, blowfang's firmware refused to let a module touch REG_36 while
the transmitter was on: a bad number there could make the radio transmit at full power, or worse.

So this step needed a new version of the radio's firmware, flashed onto the Mini: **image 11**,
then **image 12**. They let a module write REG_36 while transmitting, but only within limits: the
bias never above the level the radio keyed up with, and the driver gain never above its stock low
power setting. The Mini's firmware has to fit into a fixed space behind its update core, and these
images fit with 48 and then 32 bytes to spare.

## First try: the bias

Image 11 let modules change the bias. Measured with the Pluto, the bias gave about **35 dB** of
range: from full strength down to the chip's own leak, where the amplifier is really off (the left
panel of the figure).

![The amplifier's bias, and the driver-gain ladder](figures/envelope.png)

Two problems showed up:

- **It's slow.** Flip the bias between two levels: at 20 flips a second the level follows fully,
  at 100 it loses some, at 300 it doesn't move at all. The bias follows changes up to about
  **80 Hz**. That's fast enough for the syllables of speech (a few a second), but not for anything
  inside a syllable.
- **It's lumpy.** Between bias 76 and 92 the level climbs 23 dB, and voice recordings later showed
  a **7 dB jump** between 84 and 85: levels in the jump can't be reached at all. And after the
  bias was turned all the way down to mute a pause, it took too long to come back at the start of
  the next word.

Still, it helped a lot. The same voice with the bias following its envelope went from STOI 0.47
and 0.49 to **0.59 and 0.61** (chapter 5 explains the score), and it sounded less like a buzzing
tube.

## Second try: the driver gains

Image 12 let modules change the driver gain while transmitting. At the radio's normal bias,
nothing happened: the amplifier was already pushed as hard as it goes (**compressed**), so a
weaker push still came out the same. But with the bias held lower, at 120, the driver-gain codes
turned out to make a fine **ladder** (the right panel): rungs about 1 to 2 dB apart from the top
down to −13 dB, then bigger steps to −18, −26 and −36 dB.

And the driver gain is **fast**. Flipped between two codes, it still made most of its swing at
1000 flips a second, about 5 dB short of the full swing, against the bias's 80 Hz. So the plan
became: hold the bias still at 120, and carry the whole envelope on the driver-gain ladder.

Each moment of the voice gets the rung nearest its envelope, measured in dB from the voice's
loudest moments. The quietest moments go to the bottom rung. The Pluto measured the levels on the
air within 1.8 dB of the ladder's table, and the voice scored **0.65 and 0.69** (with chapter 5's phase
tracking, which came in between, already in use). For the first
time the air scored what the computer model of the whole chain predicted.

## How fast is too fast?

The model said a faster envelope would be even better: a new rung every millisecond, following
the voice's envelope up to 300 Hz. On the air it was *worse*. Measured carefully, the level heard
was 4.3 dB away from where its code should put it, against 1.0 to 1.5 dB with a slower envelope.
The codes take a little time to settle, and changed every millisecond they never quite get there.
A rung every 2 milliseconds, with the envelope smoothed to 100 Hz, was the best balance, and is
part of the best clip in the introduction.

This is a lesson engineers meet everywhere: the computer model is only as good as what you told
it. Nobody had measured how a code settles when it's changed every millisecond, so the model
assumed it was instant. The bench found out.

## Try it

1. A loud vowel and a soft "f" are 30 dB apart. How many times more power does the vowel have?
2. Why couldn't a RAM module, on its own, add the envelope? What had to change first?
3. The bias follows changes up to about 80 Hz, the driver gains up to about 1000 Hz. Which parts
   of a voice's envelope can each one carry?
4. Why did the driver gains do nothing at the radio's normal bias?

<details>
<summary>Answers</summary>

1. 30 dB is 10 × 10 × 10 = 1000 times the power.
2. The firmware refused writes to the amplifier's register while transmitting, for safety. A new
   firmware image (11, then 12) had to be flashed that allows those writes within safe limits.
3. The bias can follow syllables and words (a few changes a second, up to about 80). The driver
   gains can also follow faster changes inside a syllable, like the start of a "t" or "p" sound and
   the beats between a voice's harmonics at low pitch.
4. At the normal bias the amplifier is already giving all it can (compressed). Pushing it a little
   less hard still drives it to its limit, so the output stays the same. At a lower bias it isn't
   at its limit, so its output follows the push.

</details>

Previous: [Steering a carrier that won't steer](03-steering-the-carrier.md) · Next: [Chasing the phase](05-chasing-the-phase.md)
