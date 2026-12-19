# 2. Any signal is a spinning arrow

Chapter 1 described SSB by its tones: a copy of the voice moved up next to the dial. This chapter
looks at the same signal a different way, moment by moment, and finds that it can be made from
just two things that change: **how strong** the carrier is and **what frequency** it's at. That's
the idea the whole Mini project rests on.

## A wave as an arrow

Picture an arrow spinning around a point, like the hand of a clock but very fast. Shine a light
from the side and watch its shadow on a wall: the shadow slides up and down, smoothly, exactly
like a wave. One full turn of the arrow is one wiggle of the wave.

- The arrow's **length** is how strong the wave is: its **amplitude**.
- The arrow's **angle** at any moment is the wave's **phase**.
- **How fast it turns**, in turns a second, is its **frequency**.

Engineers describe the arrow by two numbers, how far it points across and how far it points up,
called **I** and **Q** (in-phase and quadrature). Every software radio, from the Pluto on our
bench to a Wi-Fi chip, works with I and Q. A plain carrier is an arrow of fixed length turning
at a steady rate.

## SSB as an arrow

Now draw an SSB signal on the same picture, but measured from the dial: an arrow that would
stand still if there were no sound. Send a single 1000 Hz tone as USB and the arrow turns at
exactly 1000 turns a second, steady length. That's just a carrier 1000 Hz above the dial.

Two tones together are more interesting. The figure shows 1000 Hz and 1500 Hz sent at the same
time:

![Two tones sent as SSB: the wave, its strength, its frequency, and its I/Q path](figures/polar.png)

- **Top:** the wave beats. Where the two tones line up, they add up and the wave is strong. Where
  they're opposite, they nearly cancel. The red line, the wave's strength, is called the
  **envelope**.
- **Bottom right:** the same signal as an arrow. Its tip traces loops: long when the tones agree,
  and a small curl near the middle when they cancel.
- **Bottom left:** how fast the arrow turns, moment by moment: its **instantaneous frequency**.
  Most of the time it sits between the two tones. But at each dip in strength, where the arrow
  passes close to the middle, its angle whips around and the frequency swings far off the chart.

## Any signal: a length and an angle

This works for any signal at all, not just two tones. At every moment an SSB voice signal is an
arrow with some length and some angle. So a transmitter that can set:

1. its carrier's **strength** (the envelope), and
2. its carrier's **frequency**, and through that its phase,

can in principle make any SSB signal, with no filter and no phasing. This is called **polar
transmission**: the arrow described by length and angle (polar coordinates) instead of across and
up. It was first used for big AM and SSB broadcast transmitters, by Leonard Kahn in 1952, under
the name **envelope elimination and restoration** (EER). Later the same idea went into some mobile
phones' transmitters, because amplifiers that only have to be "on, at some strength" waste less battery.

The Mini's FM chip can already move its carrier's frequency: that's what FM is. It also has a
power amplifier whose strength can be set. So in principle the Mini has everything it needs. The
catch is in the word *moment*. Look again at the bottom-left panel: the frequency jumps in a
fraction of a millisecond at every dip, and the strength has to dive at exactly the same time.
How fast and how finely can a radio chip that was designed for FM do those two things? That
question takes up chapters 3 to 5.

## Making the arrow from a recording

To send a voice this way, the Mini needs a list of lengths and angles, moment by moment. A
computer can make that list from a recording. The recording is just one number per moment, the
shadow on the wall. The other half of the arrow, the shadow from a light on the other side, is
found by a calculation called the **Hilbert transform**, which shifts every tone in the recording
by a quarter wiggle. Put the two shadows together and you have I and Q, so you have the length and
angle at every moment. Programs that do this are a few lines long. Ours is
[`radios/uv5rmini/tools/mini_fmssb.py`](../../radios/uv5rmini/tools/mini_fmssb.py).

## Half an arrow: frequency only

What if you can only move the frequency and never the strength? The receiver then hears the voice
with its envelope flattened: every sound, loud or soft, at the same level, and the quiet moments
filled with whatever frequency the arrow happens to be turning at. Engineers call this
"infinitely clipped" speech. It's surprisingly understandable, but rough and buzzy. That's where
the Mini started (chapter 3), and the first clip in the [course's introduction](README.md) sounds
like it.

## Try it

1. A plain carrier is an arrow of fixed length. Measured from the dial, how fast does it turn if
   it sits 1500 Hz above the dial?
2. In the figure, the envelope dips every 2 ms. Why every 2 ms? (Hint: how far apart are the two
   tones?)
3. Why does the frequency swing so far at the dips, and not when the signal is strong?
4. A phone's polar transmitter needs both its strength and its frequency to change at exactly the
   same moment. What do you think happens to the signal if the strength lags 1 ms behind?

<details>
<summary>Answers</summary>

1. 1500 turns a second: a steady 1500 Hz tone on the receiver.
2. The tones are 500 Hz apart, so they drift in and out of step 500 times a second: once every
   1/500 s = 2 ms.
3. Near a dip the arrow passes close to the middle. A small sideways move of its tip there swings
   its angle a long way, the way a small step near the centre of a merry-go-round takes you a
   long way around it. Turning a long way in a short time is a high frequency. When the arrow is
   long, the same move hardly changes its angle.
4. The strength is wrong at every moment the voice changes: the dips come late, so the receiver
   hears the wrong mix of tones, extra tones that weren't in the voice, and some of the signal
   spills over to the other side of the dial (the sideband that should have been deleted).

</details>

Previous: [What SSB is](01-what-ssb-is.md) · Next: [Steering a carrier that won't steer](03-steering-the-carrier.md)
