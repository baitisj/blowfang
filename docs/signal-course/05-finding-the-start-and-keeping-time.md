# 5. Finding the start, and keeping time

Even with a perfect tap point, a decoder has two more jobs before it can read a single letter: find where a message starts, and keep track of where each bit is. Both jobs fail in ways that look like "the decoder is broken" when it is really the clock or the odds.

## Sync words

A receiver hears a never-ending stream of bits, most of them noise. Senders mark the start of a message with a **preamble** (a steady, easy pattern that lets the receiver set its level and its clock; ACARS calls its preamble the **pre-key**) and then a **sync word**, a fixed pattern of bits agreed in advance. The receiver slides the pattern along the incoming stream and shouts "found it!" when every bit lines up. It is like a teacher saying "Eyes up here" before an announcement: the words themselves carry no news, they mark where the news begins.

The chip's FSK receivers have this built in. You load a 16-bit or 32-bit sync word and the chip starts saving bits when it sees it.

## False alarms

Noise is random, and random bits sometimes spell out the sync word by luck. For a 16-bit word, each position has a 1 in 2^16 = 65,536 chance. At 4,800 samples a second that is 4,800 / 65,536, about 0.07 matches every second, or one false alarm every **14 seconds** or so. On the bench, with no signal on the air, the K6's DMR detector fired on noise about once every **11 seconds**: close to the arithmetic.

The fix is to ask for more proof. DMR repeats its sync word in every frame, so the K6 only counts DMR when it finds a **second** sync field in the right place. Two 16-bit fields make a 32-bit test, and 1 in 2^32 is about 1 in 4.3 billion. Over three long bench runs the detector looked at about 480,000 noise samples, saw one lone chance match, and the second-field rule threw it out. Meanwhile it caught every real DMR transmission.

The same idea appears everywhere detection does, from smoke alarms to medical tests: you trade **misses** against **false alarms**. A looser rule catches more weak signals and cries wolf more often. A stricter rule is rarely fooled but may miss the faint ones. Good designs add a second, independent check instead of just making one test stricter.

ACARS had the opposite problem. The chip **never** found its sync word (the characters SYN SYN), not once in dozens of settings over several runs, even with a strong, clean test signal. Lesson 6 explains why: the bits that make up SYN SYN never came out of the chip intact. A trick did get past it. The pre-key is a steady tone, which comes out as all 0s (or all 1s), so we set the sync word to 0000 and the chip handed over everything after the pre-key for our software to search.

## Clocks drift

To read bits, a receiver has to sample each one at the right moment. It keeps its own clock for that, and no two clocks agree exactly.

The pager decoder shows how a tiny error grows. The chip was set to take 4 samples per pager bit, but its clock ran **1.75% slow**, so it really took about 3.93. That sounds harmless. But 1.75% adds up to a whole sample after about 1 / 0.0175 = **57 samples**. The first decoder read the chip's memory on a stopwatch schedule, so every 57 samples or so it either read the same sample twice or skipped one. Messages came out with 16 to 36 extra bits, and only 30 of 188 decoded exactly.

The fix: stop trusting the stopwatch and **follow the content**. The new decoder reads the chip's memory constantly and treats a *new* value as the arrival of a new sample. In the emulator it then read 24 of 24 messages exactly, with the chip's clock anywhere from 1.75% slow to 1.7% fast.

## Two kinds of clock

There are two ways for a receiver to keep time with a signal:

- A **flywheel clock** runs at a steady pace and gets nudged a little by each edge (each place the signal flips) it sees. Its timing is smooth: one jittery edge barely moves it.
- A **snap clock** restarts its count at every edge. It never drifts far, but it also forgets where it was: every gap between edges gets rounded to a whole number of samples on its own.

Picture someone clapping along to a drum. A flywheel clapper keeps the beat in their head and adjusts slowly. A snap clapper starts counting fresh at every drum hit, so a hit that falls between two beats gets pushed onto one of them.

The K6 chip's FSK receivers behave mostly like snap clocks. For signals whose edges always fall a whole number of samples apart (APRS at 4 samples a bit, pagers, DMR) that is fine. For ACARS it is fatal, as the next lesson shows.

## Try it

1. A 16-bit sync word is checked 4,800 times a second against pure noise. About how many false alarms do you expect in one hour?
2. Now the receiver requires two matching 16-bit fields (32 bits). Roughly how long between false alarms? (Use 2^32 ≈ 4.3 billion.)
3. A clock runs 0.5% fast. After how many samples is it a whole sample ahead?

<details>
<summary>Answers</summary>

1. 4,800 / 65,536 × 3,600 is about 260 false alarms an hour.
2. 2^32 / 4,800 is about 900,000 seconds, roughly 10 days.
3. 1 / 0.005 = 200 samples.

</details>

Previous: [Where you listen matters most](04-where-you-listen-matters-most.md) · Next: [Case study: the ACARS hunt](06-case-study-the-acars-hunt.md)
