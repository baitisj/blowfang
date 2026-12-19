# 6. Case study: the ACARS hunt

ACARS hit four walls on the K6, and three of them would each have stopped it alone: the chip's sensitive receivers only see FM, the chip's clock can't place ACARS's half-cycle bits (and error checks can't repair what it loses), and real aircraft were weaker than the floor of the one path that let AM in. Over about 24 hours (10 to 11 November 2026) we made sixteen bench runs, six in FM on 70 cm and ten in AM on 6 m. Here is each attempt in order.

## The bench

We never transmitted on the aircraft band; that is illegal and dangerous. Instead a ham radio (an Icom IC-7100) sent ACARS-format test messages that carried our call sign, and the K6 listened. The IC-7100 can't send AM on 70 cm, so the AM tests used the 6 m ham band (50.650 MHz) at very low power, with the station owner's permission for each run. Real aircraft were heard only by listening on 131.550 MHz.

## Every attempt

| Attempt | What we tried | What happened | Which wall it hit |
| --- | --- | --- | --- |
| 1 | The IF tap, listening to 131.550 MHz | Heard nothing in 2 minutes | Noise floor: the tap needs about -79 dBm, aircraft were near -105 |
| 2 | The tone receiver, FM test signal | Never found a sync word, not even on a test opening of the chip's own kind | Clock: it is built for 1200 bits/s, a whole cycle per bit; ACARS is 2400 |
| 3 | The plain FSK receiver as a sampler, FM test signal | Started on every message; lone 1200 Hz half cycles went missing (13 pairs sent, 12 read) | Clock (explained below) |
| 4 | Plain receiver on 131.550 MHz, real aircraft | Six weak carriers in 10 minutes, 9 to 12 dB over the floor; the receiver started on none | Both: weak signals, and AM |
| 5 | AM on 6 m, chip's AF source set to AM, wide filter | Nothing at all, even with the signal 40 dB over the floor | Wrong property: the slicer sees FM only |
| 6 | AM on 6 m, narrow filter | Saw the steady pre-key, never the data; tuned 100 Hz away, saw nothing | Wrong property: the filter edge turns a trace of AM into FM, less than 100 Hz of swing |
| 7 | AM on 6 m, **zero IF** (the chip's double-sideband mode) | Whole messages went in for the first time | Clock: the bits could not be read back out |
| 8 | Zero IF, clock swept from 5,200 to 6,348 samples/s | Still no message; 3 to 6 timing errors per hundred at 40 dB SNR | Clock |
| 9 | Plain receiver at 2,400 samples/s, one per bit | The chip's clock snapped to every flip, so it still took two samples a bit | Clock |
| 10 | Tone receiver again, pre-key as sync word, FM and zero-IF AM | Tone bits visible at last, but 1 in 6 to 1 in 9 wrong: 54 to 90 wrong of 512 | Clock: lone half cycles dropped |
| 11 | Tone receiver with the chip in its real AM mode | Output matched the message no better than coin flips (167 to 207 wrong of 504) | Wrong property: the tone receiver is wired to FM too |

The project owner parked ACARS on 11 November at 05:55 UTC. Attempt 11 came after, to answer the one question still open, and closed it.

## Wall 1: the wrong property

Attempts 5, 6 and 11 settled the wiring. Setting the chip's AF source to AM made the speaker play AM nicely and changed nothing at the FSK receivers. The slicer only twitched when a filter edge accidentally turned a sliver of the AM into FM, and that sliver was under 100 Hz of swing: enough to notice a steady tone, never enough to follow data. In flashlight terms, we were watching the colour meter while someone dimmed the lamp.

## Wall 2: the half cycle and the snap clock

Attempt 7 found a way through wall 1. In the chip's **zero IF** mode both halves of the AM signal fold on top of each other, and the FM discriminator happens to turn that into something the slicer can follow. For the first time whole messages reached the chip's memory. Then the clock wall stopped us.

The slicer flips at the peaks of the audio. Sample at 4,800 times a second (one sample = 1/4800 s) and count the samples between flips:

- inside a run of 2400 Hz, flips come **1** sample apart;
- inside a run of 1200 Hz, flips come **2** samples apart;
- where the tone changes, flips come **1.5** samples apart.

A snap clock must round every gap to a whole number. It rounds 1.5 down to 1 most of the time. A lone half cycle of 1200 Hz between 2400 Hz bits makes two gaps of 1.5, both get read as 1, and the result looks exactly like more 2400 Hz. **The changed bit disappears, and nothing in the samples says where it was.**

The cure would be to sample at 9,600 a second, where the gaps become 2, 3 and 4: all whole numbers. The chip's sample clock stops at 6,348. Attempts 8 and 9 tried every clock setting in between; the clock locked itself back toward the signal's own rhythm, and 1.5 still came out as 1 or 2 depending on what came before. A flywheel clock at 2,400 a second would have given the message's bytes directly, but the chip's clock snaps.

## Wall 3: error checks can't save you

Attempt 10 got the closest: the tone receiver's bits were right 85 to 90% of the time. That sounds good until you look at what the message needs. Each ACARS character is 7 bits plus one **parity** bit, which can *detect* one wrong bit but cannot fix it. The message ends with a 16-bit **CRC** check that detects errors in the whole block. With one bit in six to nine wrong, almost every character has an error. A block needs every bit right, and no amount of searching through "most likely" corrections brings that back.

## Wall 4: the floor, even if decoding had worked

<!-- SITE-SPECIFIC --> The zero IF had a noise floor of **-93 dBm**, against about -117 dBm in the chip's normal mode on the same band. Real aircraft at our site arrived at **-103 to -106 dBm**. So even a perfect decoder on the only path that let AM in would have heard aircraft 10 to 13 dB *under* its floor.

## What would reopen it

The write-up names two ways, and neither is on this radio:

- a receiver chip whose sample clock runs over 6,348 per second and can be held steady by the software, or
- a way for the MCU to read the AM audio itself, which on the K6 needs a hardware change.

## Try it

1. Attempts 5 and 11 used a strong signal 40 dB over the floor and still decoded nothing. Why was a strong signal important for proving the wiring, rather than just for decoding?
2. At 9,600 samples a second, how many samples apart are the flips inside 2400 Hz, inside 1200 Hz, and at a change of tone?
3. A decoder gets 1 bit in 8 wrong. An ACARS character is 8 bits. On average, how many wrong bits does each character have?

<details>
<summary>Answers</summary>

1. With a signal 40 dB over the floor, "nothing decoded" can't be blamed on noise. If the receiver still shows nothing of the message, the message isn't reaching it: a wiring answer, not a weakness answer.
2. 2 samples inside 2400 Hz, 4 inside 1200 Hz, 3 at a change of tone: all whole numbers.
3. 8 × 1/8 = 1 wrong bit per character on average, so nearly every character is damaged.

</details>

Previous: [Finding the start, and keeping time](05-finding-the-start-and-keeping-time.md) · Next: [What worked, and why](07-what-worked-and-why.md)
