# 2. Analog TV, one line at a time

In analog television, there are no numbers on the air at all. The picture's brightness becomes
the *strength* of the radio wave directly: a bright pixel makes the wave one strength, a dark
pixel another, and the receiver turns strength back into brightness. This chapter is about how a
line, and then a whole picture, is drawn this way, and how the receiver keeps its place.

## The receiver's problem: where am I?

Chapter 1 turned a picture into 120 graphs, one per row, sent one after another. But a receiver
that tunes in halfway through has no idea where a row begins, or which row it's looking at. If it
guesses wrong by a few millionths of a second, the picture slides sideways; if it loses count of
the rows, the picture rolls up the screen.

So analog TV adds markers to the signal: **sync pulses**. Each line starts with a short pulse
that says "a new line starts *now*", and each picture starts with a longer pattern that says "back
to the top". These markers are as old as television itself, and the Mini's receiver still uses
them.

## One line

Here are two lines of the grey test card, as the Pluto sends them. The height of the graph is the
**carrier strength**, how strong the radio wave is at that moment, with 1.00 the strongest it
ever gets.

![Two lines of the grey card as carrier strength](figures/line.png)

Each line lasts 63.5 µs and has three parts:

1. **Sync, 4.7 µs** (orange). The carrier goes to full strength, 1.00. This is the "new line now"
   marker.
2. **Back porch, 4.7 µs** (green). The carrier sits at the **blanking** level, 0.75: nothing to
   show yet. The receiver uses this quiet moment to measure the signal (more on that in
   chapter 6).
3. **The picture, 52.6 µs.** The 128 pixels, left to right. In the top graph you can see the
   eight grey bars as eight steps. In the bottom one, the letters AG7EW go by as up-and-down
   pulses, and the thin stripes at the right as fast wiggles.

After the picture there's a short gap of 1.5 µs (the **front porch**) before the next sync.

### White is weak

Look at the levels again: black is 0.70 and white is 0.15. A *bright* pixel makes a *weak*
carrier. This is called **negative modulation**, and it's on purpose:

- The sync pulses are the strongest part of the whole signal, so they're the last thing to get
  lost in noise. The receiver can keep its place even when the picture is hard to see.
- Every sync pulse reaches exactly 1.00, so the receiver always has a known level to measure
  against, however strong or weak the station arrives. It can work out "black" and "white" from
  that.

## Lines into a picture

Lines are stacked into a **field**: 262 lines, one after another, which takes 262 × 63.5 µs =
16.6 ms. That's about 60 fields a second.

![A whole field as carrier strength](figures/field.png)

This picture shows a whole field, one line per row, with strong carrier as bright. A few things
to notice:

- The white strip down the left side is the **horizontal sync** pulse at the start of every line.
- The first nine lines look different: that's the **vertical sync**, a pattern of short pulses
  and three lines of long ones (27 µs each, half a line). A receiver measuring pulse widths can't
  mistake a 27 µs pulse for a 4.7 µs one, so it knows: the next field starts here.
- Lines 20 to 259 carry the picture, which looks like a photographic negative because of the
  negative modulation.

That's 240 picture lines, but the picture only has 120 rows. Each row is sent **twice**, on two
lines in a row. The Mini adds the two together, which halves the noise's effect (chapter 6).

### How this compares with broadcast TV

Old North American broadcast TV (called NTSC) used the same line timing, 63.5 µs, but 525 lines
in two interlaced fields: odd lines first, then even lines, so a full frame took two fields. Our
signal sends the same 262 lines every time and never interlaces. Old video game consoles did the
same thing, and an ordinary analog TV's sync circuits locked onto it happily. Keeping close to
NTSC timing means standard test equipment can lock onto our signal too.

## How a receiver keeps its place

A receiver finds sync pulses by looking for the strongest parts of the signal that are the right
width. Once it has found a few, it knows the next one is due exactly 63.5 µs later, so from then
on it only looks for it in a small window around that time. This is called a **flywheel**, after
the heavy wheel in an engine that keeps turning smoothly between pushes. A flywheel lets the
receiver ride through a noisy or missing pulse without the picture tearing. The idea comes back
in chapter 6, where the Mini uses the same trick for digital TV.

## Try it

1. How many lines does the Pluto send in one second?
2. The 128 pixels of a line take 52.6 µs. How long does one pixel last?
3. A pixel arrives at carrier strength 0.40. Using black = 0.70 and white = 0.15, about what grey
   (0 to 255) is it?
4. Why does it help the receiver that the sync pulses, not the white parts of the picture, are the
   strongest parts of the signal?

<details>
<summary>Answers</summary>

1. 1 ÷ 63.5 µs ≈ 15,748 lines a second.
2. 52.6 ÷ 128 ≈ 0.41 µs, about 400 billionths of a second.
3. It's (0.70 − 0.40) ÷ (0.70 − 0.15) = 0.30 ÷ 0.55 ≈ 0.55 of the way from black to white, so
   about 0.55 × 255 ≈ 139, a middle grey.
4. When the signal gets weak, noise covers the small differences first. The sync pulses stand
   farthest above everything else, so they survive longest, and they give the receiver a fixed
   level (1.00) to measure everything else against. With positive modulation, a white picture
   would be stronger than the sync and could be mistaken for it.

</details>

Previous: [Pictures as numbers](01-pictures-as-numbers.md) · Next: [Analog TV on the air](03-analog-on-the-air.md)
