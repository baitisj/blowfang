# Single sideband from a radio that can't: a course on SSB

The Baofeng UV-5R Mini is a small handheld radio that sells for about $15. It talks **FM** on the
2 m and 70 cm bands, and that's all it was built to do. Its radio chip, a BK4829, has no
single-sideband transmitter: no SSB mode, no filter for it, and no way for the firmware to hand it
a sound and say "send this as SSB".

In December 2026 blowfang made it send SSB anyway. First FT8, a slow digital mode that a computer
on the bench decoded off the air (`CQ AG7EW CN87`), then **voice**: a recorded sentence, sent on
70 cm and heard back in a normal SSB receiver (a software radio, an ADALM-Pluto, tuned to upper
sideband). Nobody changed a single wire. The trick was to steer the radio's carrier, its one
steady wave, by writing numbers into the chip's settings thousands of times a second while it
transmits.

Listen to the beginning and the end of the story. Both are the same 11 seconds of a speaker from
the LibriSpeech audiobook collection, sent from the Mini and received off the air:

- [The first try](audio/mini-on-air-first.flac): only the carrier's frequency moves (2026-12-16).
- [The best so far](audio/mini-on-air-best.flac): frequency, phase and strength all move
  (2026-12-18).

This course explains what SSB is and how it works, and then how it was squeezed out of a radio
that doesn't have it. By the end you'll know why any radio signal at all can be made from just a
changing frequency and a changing strength, and why that idea is so much harder to use than to
say.

It is written for a high-school student (about 10th grade) or any curious reader. You need:

- a little algebra (graphs, percentages, the idea of a rate: "so many per second"),
- an idea of what a radio wave is: something that wiggles back and forth very fast, a certain
  number of times a second (its frequency, in hertz),
- no electronics and no programming. Chapters 3 to 5 show real engineering, but you can read them
  for the story.

![Five steps toward clear SSB from the Mini](figures/progress.png)

*How understandable the Mini's SSB voice was, measured by a computer (STOI, chapter 5), at each
step of the work. Every bar is a bench run on 440.850 MHz.*

## Chapters

1. [What SSB is](01-what-ssb-is.md): sound as a mix of tones, AM and its mirror-image sidebands,
   and why sending only one sideband is so efficient.
2. [Any signal is a spinning arrow](02-a-spinning-arrow.md): I and Q, strength and angle, and the
   idea of sending SSB as a moving frequency plus a moving strength (polar transmission).
3. [Steering a carrier that won't steer](03-steering-the-carrier.md): a radio chip's registers,
   a squelch-code trick that sent FT8, and a data modem held still that moves the carrier fast.
4. [The strength: an amplifier that only knows "on"](04-the-envelope.md): the amplifier's bias,
   its driver gains, and a ladder of 24 levels.
5. [Chasing the phase](05-chasing-the-phase.md): why "the right frequency" isn't enough, steps
   picked to land on the right phase, 4,000 writes a second, and how to score a voice.
6. [How good is it, and what's next](06-how-good.md): test tones, a humming charger, the limits
   that are left, and the rules for sending all this.
7. [Glossary](glossary.md): every term in the course, in plain words.

Each chapter ends with **Try it** questions. Answers are in a fold-out box at the bottom of each
chapter.

## A note on what's real

Everything here was built and run on the bench in December 2026. The Mini ran blowfang's own
system image (images 11 and 12 let a program change the amplifier while transmitting) and RAM
modules, programs sent to the radio over its cable. The transmitters are
[`radios/uv5rmini/mod/cdcss_ft8.c`](../../radios/uv5rmini/mod/cdcss_ft8.c) (FT8) and
[`radios/uv5rmini/mod/fmssb.c`](../../radios/uv5rmini/mod/fmssb.c) (voice). The tables they play
are made on a computer by
[`radios/uv5rmini/tools/mini_ft8seq.py`](../../radios/uv5rmini/tools/mini_ft8seq.py) and
[`radios/uv5rmini/tools/mini_fmssb.py`](../../radios/uv5rmini/tools/mini_fmssb.py) from the
measured tables in [`radios/uv5rmini/tools/data/`](../../radios/uv5rmini/tools/data/). The
engineering record, with every bench run's numbers, is the SSB part of
[`docs/uv5rmini-characteristics.md`](../uv5rmini-characteristics.md), and the plan it started
from is `docs/bk-ssb-test-plan.md` on the `docs/bk-ssb-test-plan` branch.

Every test transmission went out on 440.850 MHz in the 70 cm amateur band at low power under the
station's licence, identified as AG7EW in Morse code before and after. The receiver was the
bench's Pluto, a few feet away.

## Rebuilding the figures

The curves come from the Mini's measured tables; the scores are the bench runs' numbers; the rest
is drawn from signals made in the script.

```sh
pip install numpy scipy matplotlib
python3 docs/ssb-course/make_figures.py      # writes docs/ssb-course/figures/*.png
```

The two clips in `audio/` are kept as they came off the air (8 kHz, demodulated as upper
sideband by `radios/uv5rmini/tools/mini_fmssb_demod.py`). The speech is LibriSpeech speaker 251
(CC BY 4.0, V. Panayotov, G. Chen, D. Povey and S. Khudanpur).
