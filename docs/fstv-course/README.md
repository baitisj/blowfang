# Television on a handheld radio: a course on FSTV and DATV

The Baofeng UV-5R Mini is a small, cheap handheld radio for talking on the 2 m and 70 cm bands. It
also has a Bluetooth chip inside, and Bluetooth lives at 2.4 GHz, right next to the amateur 13 cm
band. In December 2026 blowfang taught that Bluetooth chip to receive **television**: live,
moving, colour pictures sent from a small software radio (an ADALM-Pluto SDR) on the bench, shown
on the Mini's 128 × 128 screen.

It does this two ways:

- **FSTV** (fast-scan television) is the analog way, the way broadcast TV worked for 60 years: the
  picture's brightness rides directly on the strength of the radio wave, one line after another.
- **DATV** (digital amateur television) is the digital way: the picture is squeezed into bits,
  protected against errors and sent on 192 small carriers at once (OFDM, the same idea as Wi-Fi).

This course explains how both modes work, starting from what a picture is, and then how they were
fitted into a radio that was never meant to do any of this. By the end you'll know why the analog
picture gets snowy as you walk away while the digital one stays perfect and then suddenly
vanishes, and why the Mini can only show these pictures on 13 cm, not on the 70 cm band it was
built for.

It is written for a high-school student (about 10th grade) or any curious reader. You need:

- a little algebra (graphs, percentages, powers of 2),
- an idea of what a radio wave is: something that wiggles back and forth very fast, a certain
  number of times a second (its frequency, in hertz),
- no electronics and no programming. Chapter 6 shows some of the real engineering, but you can
  read it for the story.

![What the Pluto sent, and what the Mini showed](figures/on-the-radio.png)

*Left: the colour test card the Pluto sends. Middle: the same card received by the Mini as analog
FSTV. Right: received as DATV. Both pictures on the right are real: they came off the Mini's
screen during bench runs on 2026-12-14.*

## Chapters

1. [Pictures as numbers](01-pictures-as-numbers.md): pixels, scanning, frames a second, and why
   television needs millions of wiggles a second where speech needs thousands.
2. [Analog TV, one line at a time](02-one-line-at-a-time.md): sync pulses, lines and fields, and
   why white is *weak* in this kind of TV.
3. [Analog TV on the air](03-analog-on-the-air.md): AM, sidebands and bandwidth, the 13 cm band,
   and how colour rides along without making the signal wider.
4. [Digital pictures: squeeze and protect](04-squeeze-and-protect.md): DXT1 compression, checks
   (CRC) and error correction (the Golay code).
5. [OFDM: many slow carriers](05-ofdm.md): how 192 carriers carry one picture strip in 1.3 ms, and
   how a receiver finds, measures and reads them.
6. [Inside the Mini](06-inside-the-mini.md): a Bluetooth chip as a TV receiver, a memory too small
   for one picture, and a race against the clock.
7. [Analog or digital? Range, rules and what's next](07-analog-or-digital.md): the "cliff",
   how far it reaches, the law, and why 70 cm can't carry fast-scan TV on these radios.
8. [Glossary](glossary.md): every term in the course, in plain words.

Each chapter ends with **Try it** questions. Answers are in a fold-out box at the bottom of each
chapter.

## A note on what's real

Everything here was built and run on the bench in December 2026. The Pluto's transmitters are
[`tools/pluto_fstv.py`](../../tools/pluto_fstv.py) (analog) and
[`tools/pluto_datv.py`](../../tools/pluto_datv.py) (digital). The Mini's receivers are RAM modules,
programs loaded into the radio's memory over its cable without changing its firmware:
[`radios/uv5rmini/mod/fstv.c`](../../radios/uv5rmini/mod/fstv.c) with
[`fstv_core.h`](../../radios/uv5rmini/mod/fstv_core.h) for analog, and
[`radios/uv5rmini/mod/datv.c`](../../radios/uv5rmini/mod/datv.c) with
[`datv_core.h`](../../radios/uv5rmini/mod/datv_core.h) for DATV. The engineering notes, with every
bench run's numbers, are [`docs/uv5rmini-fstv-notes.md`](../uv5rmini-fstv-notes.md) and
[`docs/uv5rmini-fstv-plan.md`](../uv5rmini-fstv-plan.md).

The Mini only *receives* on 13 cm. Every test transmission came from the Pluto, on 2410 MHz under
the station's amateur licence, identified as AG7EW in Morse before and after and in the picture
itself.

## Rebuilding the figures

Every waveform, spectrum and picture in the course comes from the same code the bench runs. The
two pictures the Mini received are kept as they came off the radio
(`figures/mini-analog-x1a.png`, `figures/mini-datv-r2a.png`); the Mini's timing chart uses the
measured numbers from the notes.

```sh
pip install numpy matplotlib
python3 docs/fstv-course/make_figures.py      # writes docs/fstv-course/figures/*.png
```
