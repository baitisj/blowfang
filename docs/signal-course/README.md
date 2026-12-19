# Listening for a whisper: signal detection and the ACARS hunt

In November 2026 we spent two days trying to make a $30 handheld radio read the text messages that airliners send to the ground, and it never read a single one. This course explains why, and what the failure teaches about detecting any signal.

The radio is a Baofeng UV-K6 running our own firmware, called **blowfang**. Inside it is one radio chip that does almost everything. The messages are **ACARS** (say *AY-cars*), the short text system airliners use on 131.550 MHz. Along the way the same chip *did* learn to read three other kinds of signal: APRS position reports, POCSAG pagers and DMR digital voice. Comparing the failure with the successes is the heart of the course.

It is written for a high-school student (about 10th grade). You need:

- a little algebra (powers of 10, percentages),
- the idea of a sine wave (we review it),
- no electronics. Every circuit is a box with an arrow in and an arrow out.

The big idea fits on one line: **where you listen matters more than how cleverly you listen.** The lessons build up to it:

1. [**What is a signal?**](01-what-is-a-signal.md) Carriers, and the three ways to put a message on one: AM, FM and FSK.
2. [**Inside a receiver.**](02-inside-a-radio-receiver.md) The chain from antenna to decoder, and which boxes can hear which kind of signal.
3. [**Noise.**](03-noise-and-the-noise-floor.md) Why every receiver has a floor it cannot hear under, and how decibels measure it.
4. [**Tap points.**](04-where-you-listen-matters-most.md) Why the same signal can be loud at one place in a radio and invisible at another.
5. [**Finding the start.**](05-finding-the-start-and-keeping-time.md) Sync words, false alarms, and clocks that drift.
6. [**Case study: the ACARS hunt.**](06-case-study-the-acars-hunt.md) Every attempt, and why each one failed.
7. [**What worked.**](07-what-worked-and-why.md) APRS, POCSAG and DMR, and what they had that ACARS did not.
8. [**The detective's checklist.**](08-the-detectives-checklist.md) Questions to ask before you write a decoder.
9. [**Glossary.**](glossary.md) Every term, with how to say it.

Each lesson ends with **Try it** questions. Answers are in a fold-out box at the end of each lesson. All the numbers come from real bench runs on the real radio; where a number is an estimate, the course says so.

## Sources

All from the blowfang repository (the K6 firmware) and its bench logs, November 2026:

- [ACARS on the K6](https://github.com/baitisj/blowfang/blob/main/docs/k6-acars.md): every ACARS run in this course; pull requests [#65](https://github.com/baitisj/blowfang/pull/65) and [#67](https://github.com/baitisj/blowfang/pull/67).
- [APRS clock and receivers](https://github.com/baitisj/blowfang/blob/main/docs/k6-aprs-clock.md): the IF tap, the tone receiver and the plain FSK sampler.
- [DMR on the K6](https://github.com/baitisj/blowfang/blob/main/docs/k6-dmr.md): sync detection and its sensitivity edge.
- [POCSAG on the K6](https://github.com/baitisj/blowfang/blob/main/docs/k6-pocsag.md): pager speeds and the clock-drift fix.
- [Front-end switch probe](https://github.com/baitisj/blowfang/blob/main/docs/k6-fesw.md): the chip's own floor and the 70 cm and 2 m floors.

This course was first written as a shared document on 2026-11-11 and moved here unchanged except for its layout (one page a lesson, answers under each lesson) and its two figures, now drawn by [`make_figures.py`](make_figures.py).

```sh
pip install numpy matplotlib
python3 docs/signal-course/make_figures.py      # writes docs/signal-course/figures/*.png
```
