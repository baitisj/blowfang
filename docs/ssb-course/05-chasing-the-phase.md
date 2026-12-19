# 5. Chasing the phase

By chapter 4 the Mini could set its carrier's frequency and its strength. This chapter is about
using the frequency control well: a subtle idea that made a big difference, a faster processor,
and how a computer scores how understandable a voice is.

## Steps, not a smooth glide

The Mini can't glide its frequency smoothly. It writes a new setting into the chip a few thousand
times a second, and between writes the carrier holds still at one of the measured settings
(chapter 3). So the voice is sent as a staircase: each step a fixed frequency, each held for a
fraction of a millisecond. Each of those moments is called a **slot**.

The first program worked out, for each slot, the voice's frequency at that moment (chapter 2's
"how fast the arrow turns") and picked the nearest setting. It also had to keep the frequency
inside 300 to 3000 Hz, because at the voice's dips the true frequency swings wildly (the spikes in
chapter 2's figure), and it smoothed the result. It sounded rough, and it took a while to see why.

## The wave remembers

Think again of the spinning arrow. Its frequency is how fast it turns, and its **phase** is where
it points. If the arrow turns a little too slowly for one slot, it ends up pointing a little
behind where it should. Next slot, even with exactly the right frequency, it's still behind. Small
frequency mistakes **add up** into a phase error, and nothing pulls them back. Smoothing and
clipping the frequency at the dips throws away exactly the big, quick turns the arrow should make
there, so after each dip the arrow points the wrong way.

Why does phase matter, if the ear hears tones? Because the voice's tones are its harmonics, and
the envelope's beats between them only come out right if the arrow points the right way at the
right moment. A wrong phase between harmonics smears them into noise.

## Aim for where the arrow should be

The fix is to stop asking "what frequency should this slot have?" and ask instead "where should
the arrow point at the end of this slot, and which setting gets it closest?". Each slot, the
program:

1. looks up where the voice's arrow points at the end of the slot,
2. looks at where the carrier's arrow points now,
3. picks the setting whose measured frequency turns the carrier closest to the target in one
   slot.

Any leftover error is still there at the next slot, and the next choice makes up for it. Mistakes
can't pile up. Engineers call this **closed-loop** tracking: the output is fed back into the
next choice. The figure shows the difference on a made-up tone that glides around, sent in 4,000
steps a second with settings 43 Hz apart, like the Mini's:

![Setting each step's frequency drifts; aiming each step at the right phase stays on it](figures/tracking.png)

The orange line drifts as much as 40 degrees and wanders back and forth. The blue line stays
within a couple of degrees. The tracker also knows which slots are taken by envelope writes (the
frequency holds one slot longer there) and keeps tracking through pauses, so the phase is right
when the next word starts.

Two trackers were written, one by Claude and one by Gemini, another AI assistant asked to review
the work. Gemini's is the one in use, with fixes from the bench where it fell short. On the
air the voice went from STOI 0.57 and 0.61 to **0.63 and 0.68**.

## Scoring a voice: STOI

How do you measure "understandable"? Asking people is the real test, but it's slow, and people
remember the words after the first listen. **STOI**, short-time objective intelligibility, is a
computer's estimate. It cuts the original recording and the received one into short pieces, about
0.4 seconds each, splits each piece into bands of frequency the way the ear does, and checks how
closely the received bands rise and fall with the original's. The score runs from 0 (nothing in
common) to 1 (the same).

As a rough guide, a perfect frequency-only SSB of our test clip scores about 0.54 in the computer
model, and the Mini's best is now in the 0.70s. A stricter version, **ESTOI**, punishes smeared
sounds more. The bench also checks the **sibilants**, "s" and "sh" sounds, whose hissy spectra are
the hardest thing for this transmitter to copy.

Every score in this course comes in pairs because the test sentence is 11 seconds long and the
Mini only transmits for 10 seconds at a time: it's sent as two **overs**, with a quick re-key in a
pause, and each over is scored on its own.

## Faster writes

A slot is only as short as a bus write. At its normal 48 MHz, the Mini's processor takes about
270 µs a write. A module can raise the processor's clock to 120 MHz while it runs, and then a
write takes about 200 µs: about 5,000 writes a second at most. At 4,000 writes a second the
staircase has twice as many steps as at 2,000.

The phase tracker could already keep the overall shape right at 2,000, so for most speech the
extra speed changed little. The sibilants were different: noise-like sounds need the phase
updated faster, and their match rose from 0.82 to 0.88. Together with the deeper envelope
ladder and the slower envelope from chapter 4, the best run so far scored **STOI 0.71 and 0.76,
ESTOI 0.50 and 0.52, sibilants 0.90**. That's the second clip in the
[introduction](README.md).

![Five steps toward clear SSB from the Mini](figures/progress.png)

## Try it

1. A carrier should turn at 1000 Hz for one slot of 0.25 ms, but the nearest setting is 1040 Hz.
   How far ahead (in degrees of a turn) does it end up after the slot?
2. With the "aim for the phase" method, what does the next slot do about that error?
3. Why is the test sentence sent as two overs, and why is the re-key placed in a pause?
4. Why would sibilants ("s", "sh") need faster writes than vowels?

<details>
<summary>Answers</summary>

1. 40 Hz extra for 0.00025 s is 0.01 of a turn, which is 3.6 degrees.
2. It starts from where the carrier actually points, 3.6 degrees ahead, so to land on the voice's
   arrow at the end of the next slot it picks a setting a little lower than the voice's frequency.
   The 3.6 degrees are taken back instead of carried on forever.
3. The Mini's firmware stops any transmission after 10 seconds, and the sentence is 11. Re-keying
   takes a moment with no signal; in a pause nothing is lost.
4. A vowel is a few strong, steady harmonics, so the arrow's turning changes smoothly. An "s" is
   noise: its arrow jitters in every direction, all the time, and following it needs many small,
   quick changes.

</details>

Previous: [The strength: an amplifier that only knows "on"](04-the-envelope.md) · Next: [How good is it, and what's next](06-how-good.md)
