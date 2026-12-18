# 7. Analog or digital? Range, rules and what's next

The Mini can show both kinds of television. This last chapter compares them as the signal gets
weaker, looks at how far they reach and why, covers the rules every amateur TV station follows,
and explains why the 70 cm band can't carry fast-scan TV on these radios.

## The cliff

Here is the same colour card, sent as analog FSTV (top) and as DATV (bottom), with more and more
noise added. Both come from a transmitter with the same peak strength, and the noise is measured
against that peak, across the Mini's 6 MHz window. The pictures come from the bench's reference
receivers, the same programs used to check what the Pluto sends.

![The same picture through more and more noise, analog and digital](figures/cliff.png)

The two fail in completely different ways:

- **Analog fades gracefully.** As the noise grows, snow creeps in, colours wash out, and fine
  detail goes first, but you can still make out the picture. At 14 dB it's very snowy but AG7EW is
  still readable. One step further, the receiver can no longer find the sync pulses reliably, and
  the picture is lost.
- **Digital stays perfect, then falls off a cliff.** At 30, 20 and 16 dB the DATV picture is
  exactly what was sent, with no snow at all, because every strip that passes its CRC is perfect.
  Then, in the space of 3 or 4 dB, strips start going missing (black bands), and soon there's
  nothing. This sudden drop is called the **cliff effect**, and every digital radio and TV
  system has one.

So which is better? Over most of the range, digital: a perfect picture where analog is snowy.
Right at the edge, analog can still show *something* you can recognise, where digital shows only
the pieces it caught. Digital TV broadcasting won anyway, because most viewers aren't at the edge.
For a radio amateur working the edge of range, the graceful fade is sometimes worth more.

## How far does it reach?

<!-- SITE-SPECIFIC: the bench range result below (see docs/site-specific.md) -->
Not far, yet. On the bench, with the Pluto at full power through its own small antenna, DATV
pictures kept updating out to about 17 ft (5 m). Range is the weak point of this project so far.
The reasons stack up:

- **The transmitter is tiny.** The Pluto is a test instrument, and puts out only a few
  thousandths of a watt.
- **The antennas are small,** and the Mini's antenna is built for 2 m and 70 cm, not 2.4 GHz.
- **The Mini's receiver isn't built for TV.** A Bluetooth receiver only needs to hear a phone a few
  metres away.
- **Wide signals collect more noise.** This is the big one. Noise is spread all over the radio
  dial, and a receiver collects all the noise across the width it listens to. A 2.5 MHz TV signal
  collects 200 times the noise of a 12.5 kHz voice channel. That's the price of fast-scan: to get
  the same picture quality, a TV signal needs to be about 200 times stronger than a voice signal
  heard just as clearly.

Some ideas for more range: a "DX mode" that sends DATV at half the rate with stronger protection
(each halving of rate is worth about 3 dB), sending each strip twice and combining the copies,
averaging several analog fields for still pictures, and better antennas. None of these has been
tried yet.

## The rules

In the US, amateur radio is governed by the FCC's rules called Part 97. For amateur TV, the parts
that matter most are:

- **You need a licence to transmit.** Any US amateur licence from Technician upward allows
  television on 13 cm. Anyone can *receive*, though.
- **Identify your station.** Every transmission must carry the station's callsign, at least every
  10 minutes and at the end. A TV station may identify in its picture. The bench does both: AG7EW
  in Morse code before and after every send, and AG7EW in every picture (it's burnt into the
  corner of every cartoon frame too).
- **No music.** Amateur radio may not broadcast music. The bench sent old public-domain cartoons
  (*Steamboat Willie*, *The Wacky Wabbit*) with their sound left off.
- **No secret codes.** Amateur signals may not be encoded to hide their meaning. DATV is digital
  and compressed, but not secret: its format is published (in this course and in
  [`tools/pluto_datv.py`](../../tools/pluto_datv.py)), and anyone can build a receiver.
- **Stay in the band.** 13 cm amateur frequencies in the US are 2390-2450 MHz. The bench signal
  sits at 2410 MHz and is about 2.5 MHz wide, well inside.

## Why not on 70 cm?

The Mini was built for 70 cm, and amateurs do send television on 70 cm: in the US there are AM TV
channels around 421, 426 and 439 MHz, 6 MHz wide. So why can't the Mini show them?

Because of its receiver chip, not the law. The BK4829 that handles 70 cm is built for voice: it
filters the signal down to a voice channel tens of kilohertz wide and hands out either audio, or
bits from its built-in modem at 2,400 bits a second. There's no way to get megahertz of signal
through it, and so no fast-scan TV, analog or digital.

What 70 cm *can* carry on our radios is a slide show: "digital slow-scan". A DXT1 picture is 7,680
bytes. Here is how long one takes at three speeds:

![Time to send one picture at three speeds](figures/rates.png)

At 2,400 bits a second, one picture takes about 26 seconds before error correction (twice that
with the Golay code). That's slow-scan, not fast-scan, but it could run between any two of the
project's handhelds. In the middle is an idea for 2 m: the Mini's FM-broadcast chip also turned out
to have an I/Q tap, about 600,000 samples a second, and a narrow cousin of DATV about 20 kHz wide
could carry a picture every 2 to 4 seconds, sized to fit Part 97's limits for data on 2 m. It
hasn't been built yet.

## What could come next

The bench notes ([`docs/uv5rmini-fstv-notes.md`](../uv5rmini-fstv-notes.md)) list ideas that would
push this further. A few of the most interesting:

- **TV with sound.** Speech coded with sotto at 1,200 bits a second needs one 256-byte packet
  every 1.7 seconds, well under 1% of what DATV carries. Speech is allowed where music isn't.
- **Send only what changed.** In most cartoon frames only some strips change. Sending only those
  would let the Mini keep a whole, up-to-date picture even when it can't read every packet.
- **A TV finder.** The Mini already has a band scope (SURF). Teaching it to spot the STF pattern
  would let it find a DATV station on its own and lock on.
- **A fast data link.** A DATV packet is just 256 bytes of anything. The same link could send
  files, chat pages or new programs to the Mini over the air.
- **Mini to Mini.** If the Bluetooth transmitter can be made to send arbitrary I and Q, two Minis
  could exchange pictures with no Pluto at all. That's the step that would turn a bench experiment
  into a radio.

## The whole course in a few lines

- A picture is a grid of numbers; moving pictures need millions of them a second, which needs
  megahertz of bandwidth, which is why TV lives on the microwave bands.
- Analog FSTV draws each line as the carrier's strength, with sync pulses to keep the receiver's
  place; colour rides on Q, a quarter-swing away from the brightness.
- DATV squeezes the picture (DXT1), checks it (CRC), protects it (Golay, interleaving) and sends it
  on 192 slow subcarriers at once (OFDM).
- The Mini's Bluetooth chip can be read as a 6 MHz software radio. With too little memory for one
  picture and too little speed for every packet, it builds pictures from strips and catches one
  packet in three, timed by a flywheel.
- Analog fades; digital is perfect until it falls off a cliff. Range is the next frontier.

## Try it

1. A receiver collects noise in proportion to the width it listens to. How many times more noise
   does a 2.5 MHz TV receiver collect than a 12.5 kHz voice receiver? How many dB is that?
   (Every factor of 10 is 10 dB.)
2. At 2,400 bits a second, how long does a 7,680-byte picture take? And with the Golay code, which
   doubles the bits?
3. Look at the cliff figure. At 16 dB, would you rather watch the analog or the DATV picture? At
   14 dB?
4. Why were the cartoons sent without their soundtracks?

<details>
<summary>Answers</summary>

1. 2,500 kHz ÷ 12.5 kHz = 200 times. 200 is 10 × 10 × 2, so 10 + 10 + 3 = 23 dB.
2. 7,680 × 8 = 61,440 bits, ÷ 2,400 = 25.6 seconds. With the Golay code, 51.2 seconds.
3. At 16 dB the DATV picture is perfect except for one strip, while the analog one is noticeably
   snowy, so DATV. At 14 dB DATV has lost about half its strips and the analog picture, though very
   snowy, still shows the whole card, so many people would pick analog there.
4. Part 97 doesn't allow amateur stations to transmit music, and the cartoons' soundtracks are
   music.

</details>

Previous: [Inside the Mini](06-inside-the-mini.md) · Back to the [start of the course](README.md) · [Glossary](glossary.md)
