# 5. OFDM: many slow carriers

Chapter 4 turned a strip of picture into 4,200 protected bits. Now they have to go on the air,
1.3 ms for each strip. This chapter explains how DATV does it: not with one carrier switching very
fast, but with 192 carriers side by side, each switching slowly. The method is called **OFDM**
(orthogonal frequency-division multiplexing), and Wi-Fi, 4G and 5G phones, and digital TV
broadcasting all use it.

## Why not one fast carrier?

The simple way to send bits is to change one carrier for each bit, one after another. To send
4,200 bits in 1.3 ms that way, each bit would last about a third of a microsecond. Now think
about echoes. Radio waves bounce off walls, furniture and people, and the bounces arrive a little
after the direct wave. Indoors an echo might be a few tenths of a microsecond late. If each bit
is that short, every bit gets smeared into the next ones, and the receiver has a hard job undoing
the mess.

OFDM turns the problem around. Split the bits among many carriers, called **subcarriers**, and
let each one carry its share *slowly*. DATV uses 192 subcarriers, and each one changes only once
every 96 µs. A one-microsecond echo is now a tiny smear at the edge of a long symbol, and easy to
ignore.

## Subcarriers that don't get in each other's way

The subcarriers sit 11,718.75 Hz apart, from 1.125 MHz below the centre to 1.125 MHz above. That
spacing isn't chosen at random. The receiver listens to each symbol for exactly 85.3 µs, and
11,718.75 Hz is the frequency that fits exactly one whole wave into 85.3 µs. Subcarrier 1 fits 1
wave, subcarrier 2 fits 2, subcarrier 3 fits 3, and so on.

![Subcarriers in time and in frequency](figures/ofdm.png)

That whole-number fit is what **orthogonal** means here. When the receiver measures how strong
subcarrier 2 is, every other subcarrier adds up to exactly zero over the listening window: as
much of each wave goes up as comes down. In the bottom graph, each subcarrier's spectrum is wide
and overlaps its neighbours, but at the exact centre of each one, all the others pass through
zero. So the subcarriers can be packed tightly with no gaps between them, and none of them leaks
into the others.

The receiver separates all 192 at once with the **fast Fourier transform** (FFT), a classic
algorithm that turns a stretch of signal into the strength and timing of every frequency in it.
The Mini has a small FFT machine built into its chip, which is a big part of why DATV works on it
at all (chapter 6).

### The cyclic prefix

Each symbol is actually 96 µs long, not 85.3. Before the listening window, the sender puts a copy
of the symbol's last 10.7 µs: the **cyclic prefix**. An echo up to 10.7 µs late just spills into
this copy, which the receiver ignores, and the listening window still sees whole waves. The
prefix also gives the receiver some slack: it doesn't have to start listening at exactly the right
instant.

## Two bits per subcarrier: QPSK

Each subcarrier, in each symbol, carries 2 bits by sitting in one of four positions. Remember I
and Q from chapter 3: a carrier can be pushed two ways at once. Each subcarrier is pushed either
forwards or backwards on I (1 bit), and forwards or backwards on Q (another bit). That makes four
corners, and this is called **QPSK** (quadrature phase-shift keying).

![QPSK points received at three signal strengths](figures/constellation.png)

Each dot is one subcarrier in one symbol, after the receiver has measured and undone how the
signal arrived. With a strong signal (left), the dots sit tightly in their four corners. As noise
grows, the clouds spread; at 6 dB (right) many dots have wandered across the lines into the wrong
corner. Those are the wrong bits that the Golay code of chapter 4 must fix.

Of the 192 subcarriers, 176 carry data and 16 are **pilots**: subcarriers with known values that
the receiver watches to track how the signal's phase slowly drifts during a packet.

## A packet

![One DATV packet, and a frame of 30 packets](figures/packet.png)

Each packet is 14 symbols, 1.344 ms:

1. **STF** (short training field). This symbol is built so that its first half and second half are
   identical. The receiver slides along the incoming signal, comparing each stretch with the
   stretch right after it. Noise never matches itself, but the STF does, so where the two halves
   suddenly match, a packet starts. How the two halves differ also tells the receiver how far off
   frequency it is, to a fraction of a subcarrier.
2. **LTF** (long training field). Every subcarrier carries a value the receiver already knows. By
   comparing what arrived with what it knows was sent, the receiver learns how each subcarrier was
   changed on the way: weakened, delayed, or turned. This is the **channel estimate**, and the
   receiver uses it to undo those changes on every data symbol after it. The LTF also catches
   larger frequency errors, up to about 70 kHz.
3. **12 data symbols**: 176 data subcarriers × 2 bits × 12 symbols = 4,224 bit slots, of which
   4,200 hold the strip's Golay codewords (the last 24 are padding).

Thirty packets, one per strip, make a whole picture in 40.3 ms, so the Pluto sends **744 packets
a second**, about 25 complete pictures a second. That's about 3.1 million raw bits a second, or
1.56 million bits of picture after the error correction.

### Two more details

- **Clipping the peaks.** When 192 subcarriers add up, they occasionally line up into a tall peak.
  The transmitter's strength is limited by its peaks, so a few tall peaks would force the whole
  signal to be quieter. The Pluto simply cuts the peaks off at twice the average level. That adds
  a few errors, which Golay mops up, and in exchange the average power goes up by 3.9 dB, more
  than double.
- **Frequency error.** No two radios agree perfectly on frequency. The Pluto and the Mini can be
  a few kHz apart at 2410 MHz, which is a big fraction of the 11.7 kHz between subcarriers. Left
  alone, it would blur neighbouring subcarriers together. The STF and LTF measure the error, and
  the Mini retunes itself to cancel it (this is **AFC**, automatic frequency control).

Wi-Fi works the same way, with more subcarriers, more bits on each and a much wider channel. DATV
here is a small, home-made cousin sized to what the Mini can catch.

## Try it

1. Symbols are 96 µs long. How many symbols a second is that? How many 14-symbol packets?
2. An echo arrives 3 µs after the direct wave. Why doesn't it spoil the symbols?
3. The STF already tells the receiver where a packet starts. What does the LTF add?
4. Why can't the subcarriers be spaced *closer* than 11,718.75 Hz, if the listening window stays
   85.3 µs long?

<details>
<summary>Answers</summary>

1. 1 second ÷ 96 µs ≈ 10,417 symbols a second, and 10,417 ÷ 14 ≈ 744 packets a second.
2. The echo is a copy of the same symbol, arriving 3 µs late. Its first 3 µs overlap the end of
   the cyclic prefix, which is 10.7 µs long and ignored. During the listening window, the echo
   is still inside the same symbol, so it just adds to the direct wave (making each subcarrier a
   bit stronger or weaker, and turned a little), and the LTF's channel estimate undoes that.
3. How the channel changed each subcarrier: its strength and how far it was turned. Without that,
   the receiver wouldn't know which of the four QPSK corners each subcarrier was meant to be in.
4. Closer subcarriers would fit a fractional number of waves into the window, so they'd no longer
   add up to zero at each other's centres. They would leak into each other and the receiver
   couldn't separate them.

</details>

Previous: [Digital pictures: squeeze and protect](04-squeeze-and-protect.md) · Next: [Inside the Mini](06-inside-the-mini.md)
