# 7. What worked, and why

The same chip, the same bench and the same people succeeded with three other signals. Every success was FM, slow enough for the chip's clock (or only asked to be detected, not read), and judged by our own software rather than the chip.

| Signal | Wave | Speed | What we asked for | Result |
| --- | --- | --- | --- | --- |
| APRS | FM, two audio tones | 1,200 bits/s, 4 samples a bit | Read every packet | 137 of 140 bench packets clean |
| POCSAG pager | FM, two carrier frequencies | 512 bits/s | Read every message | Perfect on the bench |
| POCSAG pager | the same | 1,200 bits/s, 4 samples a bit | Read every message | 24 of 24 exact in the emulator once reads followed the content |
| POCSAG pager | the same | 2,400 bits/s | Read every message | Never started |
| DMR digital voice | FM, four carrier frequencies | 4,800 symbols/s | Only detect it | Every transmission caught, down to about -122 dBm |
| ACARS | **AM**, two audio tones | 2,400 bits/s, 2 samples a bit | Read every message | Nothing |

## APRS: right property, enough samples

APRS is FM, so the discriminator, and the chip's quiet front end behind it, sees it properly. At 4 samples a bit, a timing error of half a sample is only an eighth of a bit, small enough for our software to round correctly. We also taught the software two small rules from real packets: a single short blip between two long marks is part of the mark, and the packet's own opening pattern tells how much each run of samples comes out short. That took clean reads from 17 to 28 of 36 hard test captures, and the full bench set to 137 of 140.

<!-- SITE-SPECIFIC --> The on-air result is a reminder of Lesson 3. On the real APRS channel at our site the floor was -102 dBm, 15 to 20 dB noisier than the same chip on 6 m and 70 cm, and real packets peaked at -94 to -99. The decoder works; the neighbourhood is too loud. No decoder change can fix that.

## POCSAG: a speed limit, and a clock lesson

Pagers show the speed wall from the other side. At 512 bits a second they read perfectly. At 1,200 they read once the decoder stopped trusting a stopwatch and followed the chip's memory (Lesson 5). At 2,400 bits a second the chip never started at all. ACARS is also 2,400 bits a second, and also failed on the clock: the same chip, the same limit.

## DMR: ask for less

DMR's four tones change faster than the chip's snap clock can keep straight, so the K6 can't *decode* DMR voice. But it can *detect* it: watch for DMR's sync word, and count a hit only when a second sync field shows up where it should (Lesson 5). That is a smaller goal, and the chip meets it well. It caught 6 of 6 transmissions in one run and 4 of 4 in another, with zero false alarms on noise, and worked down to about 10 dB over the floor, around -122 dBm. The old IF-tap DMR receiver needed -79.

Knowing what you actually need is part of detection. A radio scanner that says "DMR is active on this channel" is useful even if it can't play the voice.

## The pattern

Put the successes next to ACARS and four differences stand out:

1. **Right property at the tap.** All the successes are FM, which is what the chip's sensitive path measures. ACARS is AM.
2. **Enough samples per bit.** The successes had 4 or more, or bits whose edges land on whole samples. ACARS had 2, with edges landing on half samples.
3. **Software does the judging.** In every success the chip just sampled and our code decided, so we could fix the rules. For ACARS the chip's own clock threw the information away before our code saw it.
4. **A goal the hardware can meet.** When reading was impossible (DMR), detecting was still worth having. For ACARS even detection was out of reach for real aircraft, because they were under the floor of the only path that let AM in.

## Try it

1. <!-- SITE-SPECIFIC --> Why can't a better APRS decoder fix the result on the real channel at our site? What could?
2. POCSAG at 2,400 bits a second and ACARS at 2,400 bits a second both failed. What do they have in common, and what extra problem does ACARS have?
3. Think of a signal you'd like the K6 to hear. Using the four differences above, predict whether it would work.

<details>
<summary>Answers</summary>

1. The floor on that channel is set by local noise, and real packets arrive close to it; the decoder can't separate a signal from noise that is nearly as strong. Finding and removing the noise source, or a better antenna position, could.
2. Both run at 2,400 bits a second, too fast for the chip's clock. ACARS is also AM, which the chip's sensitive path can't see.
3. Open: any reasoned answer.

</details>

Previous: [Case study: the ACARS hunt](06-case-study-the-acars-hunt.md) · Next: [The detective's checklist](08-the-detectives-checklist.md)
