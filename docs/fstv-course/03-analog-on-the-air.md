# 3. Analog TV on the air

Chapter 2 drew the picture as a graph of carrier strength. This chapter puts that graph onto a
real radio wave at 2410 MHz, looks at how much of the radio dial it takes up, and shows how colour
is added without taking up any more.

## AM: the picture as the wave's strength

A radio transmitter makes a **carrier**: a steady wave that swings back and forth at one exact
frequency. The Pluto's carrier for TV swings 2,410 million times a second (2410 MHz). On its own
a steady carrier carries no information; you have to change something about it. Changing its
strength is **amplitude modulation**, or **AM**, the oldest way there is. Analog FSTV on the Mini
is AM: the carrier's strength follows the line graph of chapter 2, 15,748 lines a second.

## Sidebands and bandwidth

When you change a carrier, it stops being one pure frequency. The changes spread out into
**sidebands** on both sides of the carrier, and the faster the changes, the farther out the
sidebands reach. The picture's finest detail changes 1.25 million times a second, so the
sidebands reach 1.25 MHz above and below the carrier, and the whole signal is **2.5 MHz wide**:
from 2408.75 to 2411.25 MHz.

A graph that shows where a signal's power sits on the dial is a **spectrum**. Here are the
spectra of the three signals in this course, all from a transmitter with the same peak strength:

![Spectra of analog grey, analog colour and DATV](figures/spectrum.png)

The analog signals (blue and orange) have a tall spike in the middle, **the carrier**, with the
sidebands sloping away on each side. The spike is not just tall: it holds about **80% of all the
power**. Only the other 20% is in the sidebands, and the sidebands are where the picture is. That
is AM's big weakness: most of the transmitter's effort goes into a carrier that carries no
picture at all. The carrier isn't wasted on the Mini, though. Chapter 6 shows how the Mini uses
it to lock onto the signal's exact timing.

Before sending, the Pluto passes the picture through a **low-pass filter** that removes anything
changing faster than 1.25 MHz, so the signal can't spill wider than it needs to. The green DATV
signal is the subject of chapter 5; for now, notice that its power is spread evenly across its
width instead of piled up in a spike.

### Why not FM?

Most amateur television on 13 cm and 23 cm today uses **FM** (frequency modulation): the picture
moves the carrier's frequency up and down instead of changing its strength. FM gives a cleaner
picture from a strong signal, but the usual kind swings the frequency by 4 MHz or more and needs
12-18 MHz of room. The Mini can only hear 6 MHz at a time (chapter 6), so that kind can't fit.

We tried a narrow FM version, swinging only ±1.25 MHz. FM has a catch: below a certain signal
strength, its **threshold**, the picture doesn't just get noisy, it falls apart. At the levels we
had on the bench, narrow FM was below its threshold and AM gave the better picture. So AM it is.

## The 13 cm band

US amateurs may use 2390-2450 MHz. The upper part of that is shared with Wi-Fi, Bluetooth, cordless
gadgets and microwave ovens (which heat food with 2450 MHz waves), so it isn't quiet. The bench
uses **2410 MHz**: inside the amateur band and clear of the three channels Bluetooth uses to
announce itself (2402, 2426 and 2480 MHz).

## Colour without a wider signal

Broadcast colour TV (NTSC) added colour on an extra wave 3.58 MHz above the carrier. That would
make our signal much wider than the Mini can hear. blowfang uses a different trick, made for this
project.

### Two signals on one carrier: I and Q

A carrier has a strength, but it also has a *timing*: exactly where in its swing it is at each
moment, called its **phase**. Take two carriers of the same frequency, one a quarter of a swing
behind the other. They're called **I** (in-phase) and **Q** (quadrature). You can change the
strength of each one separately and add them together, and a receiver that knows the carrier's
exact timing can pull them apart again without either one leaking into the other. It's like two
people pushing a swing, one from the front and one from the side: you can tell their pushes apart
because they're at right angles.

So the analog colour signal sends:

- **On I:** brightness and sync, exactly as before. A receiver that only knows black and white
  still sees a perfect grey picture.
- **On Q:** colour. Zero during the sync pulse and the back porch, and colour only while the
  picture is being drawn.

### Colour as two "differences"

You might expect red, green and blue to need three more signals. But brightness already tells
you most of it. Colour TV sends brightness (called **Y**) plus two differences: **Cb**, how much
bluer than its brightness a pixel is, and **Cr**, how much redder. From Y, Cb and Cr the receiver
can work out red, green and blue.

![The colour card split into Y, Cb and Cr](figures/color.png)

In the Cb picture, blue areas show blue and yellow areas (the opposite of blue) show red. In the
Cr picture, red areas are red and cyan areas are blue. Grey areas have no colour difference at
all.

Since each picture row is sent on two lines (chapter 2), Q carries **Cb on the first line of each
pair and Cr on the second**. The receiver gets both for every row. Sending one colour difference
at a time is called **line-sequential** colour.

![Two lines of the colour card: I and Q](figures/color-lines.png)

The blue line (I) is the familiar line graph: sync, back porch, then the bars' brightness. The
orange line (Q) is flat during sync and back porch, then steps through each bar's Cb (top) or Cr
(bottom).

The colour is also sent with half the detail of the brightness: 64 colour samples across instead
of 128. Your eyes notice fine detail in brightness much more than in colour, so you hardly see
the difference, and it keeps Q inside 600 kHz. The colour signal has the same peak strength and the
same width as the grey one, so colour costs nothing extra on the air.

## Try it

1. The carrier is at 2410 MHz and the picture's finest detail is 1.25 MHz. Between which two
   frequencies does the AM signal sit?
2. About 80% of the AM signal's power is in the carrier. If the Pluto sent 10 mW on average, about
   how much would go into the sidebands, which carry the picture?
3. Why is it fine to send colour with half the detail of the brightness?
4. Why must Q be exactly zero during the sync pulse and the back porch?

<details>
<summary>Answers</summary>

1. From 2410 − 1.25 = 2408.75 MHz to 2410 + 1.25 = 2411.25 MHz: 2.5 MHz wide.
2. About 20% of 10 mW, which is 2 mW. The other 8 mW go into the carrier.
3. Our eyes see fine detail mostly through brightness. Colour that's a little blurry, sitting on
   a sharp brightness picture, looks sharp to us. Broadcast TV and JPEG photos use the same trick.
4. The receiver measures the carrier's exact timing (its phase) during those moments, and it needs
   a moment when only I is there to do that. If colour were on Q then, the colour would shift
   the timing it measures, and every colour on the line would come out with the wrong hue.

</details>

Previous: [Analog TV, one line at a time](02-one-line-at-a-time.md) · Next: [Digital pictures: squeeze and protect](04-squeeze-and-protect.md)
