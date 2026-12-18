# 4. Digital pictures: squeeze and protect

Analog TV sends the picture as the wave's strength, so any noise that gets into the wave gets into
the picture: snow. Digital TV sends *numbers*. A receiver either reads the numbers right and shows
the picture exactly as it was sent, or knows it got them wrong and doesn't show them at all. This
chapter is about preparing a picture for that trip: squeezing it into fewer bits, and protecting
those bits so they arrive right.

## Squeeze: DXT1 compression

A 128 × 120 colour frame is 245,760 bits (chapter 1). Sending them all, 8 times a second, plus
the extra bits that protect them, would take more than the Mini could ever keep up with. So the
picture is **compressed** first: written in fewer bits, in a way that can be undone.

The best-known picture compression, JPEG, can shrink a picture ten times or more, but undoing it
takes a lot of arithmetic and memory, and one wrong bit can spoil a large part of the picture.
The Mini has little of either to spare (chapter 6). So DATV uses **DXT1**, a format invented in the
late 1990s for 3D graphics cards in games. Those chips had to undo it for every pixel of every
frame, so it's very simple.

DXT1 cuts the picture into blocks of 4 × 4 pixels and stores each block in 64 bits:

- **two colours**, 16 bits each (RGB565, as in chapter 1);
- two more colours that aren't stored at all, but worked out as the points one third and two
  thirds of the way between the two stored ones;
- for each of the 16 pixels, a **2-bit choice**: which of those four colours to paint it.

![DXT1: the card, the card after DXT1, and one block](figures/dxt1.png)

That's 64 bits for 16 pixels, or **4 bits a pixel**, a quarter of the original 16. On the
right you can see one block from the fish (outlined in red): the real 16 pixels, and the same
block rebuilt from just two colours plus the numbers 0 to 3. Because a 4 × 4 patch of a picture
usually has only a couple of main colours, this works surprisingly well, though sharp patterns
with three or more colours in one block get a little blotchy.

One whole picture is 30 × 32 = 960 blocks, or 7,680 bytes. Each row of 32 blocks covers 4 lines
of pixels and is called a **strip**: 256 bytes, and 30 strips make a picture.

### Better squeezing at the sender

There's more than one way to pick the two colours of a block, and some ways are better. The Pluto
first used a quick method; a better one now tries several pairs for each block, adjusts them twice
and keeps whichever comes closest to the real pixels. The picture on the Mini went from noticeably
blotchy to very close to the original (a measure called PSNR went from 24.6 dB to 32.4 dB; above
about 30 dB, people find it hard to tell the two apart at a glance). The Mini didn't change at
all. That's a nice property of this kind of format: improve the sender, and every receiver gets a
better picture for free.

## Packets

Each strip goes out in its own **packet** of 262 bytes:

| Bytes | What |
|---|---|
| 2 | a fixed "magic" pattern (D7 A5), so the receiver can recognise one of our packets |
| 1 | which strip this is (0 to 29) |
| 1 | which frame it belongs to |
| 256 | the strip's 32 DXT1 blocks |
| 2 | the CRC, a check number |

## Check: the CRC

The **CRC** (cyclic redundancy check) is a 16-bit number the sender works out from the other 260
bytes, by a fixed recipe. The receiver works it out again from the bytes it received. If its answer
matches the CRC in the packet, the packet almost certainly arrived perfectly; if not, something
was damaged, and the receiver throws the strip away and keeps showing the old one. A random mess
of bits would pass the check only about once in 65,536 tries.

This is why digital pictures never get snowy: a strip is either perfect or not shown.

## Protect: the Golay code

Throwing damaged strips away is safe, but if most of them are damaged you get no picture. Better
to *fix* the damage. **Error correction** sends extra bits, worked out from the real ones, that
let the receiver find and repair wrong bits.

DATV uses the **extended Golay code (24, 12)**, found by Marcel Golay in 1949. It takes 12 bits
of data and adds 12 check bits, to make a 24-bit **codeword**. Out of all 16.7 million possible
24-bit patterns, only 4,096 are real codewords, and any two of them differ in at least 8 places.
So if 1, 2 or 3 bits get flipped on the way, the damaged pattern is still closer to the codeword
that was sent than to any other, and the receiver can put it right. The Voyager spacecraft used
this same code to send colour pictures of Jupiter and Saturn back to Earth.

The price is that every packet doubles in size: 262 bytes = 2,096 bits become 175 codewords =
4,200 bits. It's worth it:

![Strips that arrive whole, with and without the Golay code](figures/golay.png)

Without the code (red), every one of the 2,096 bits must arrive right. If just one bit in a
thousand is wrong, only about 1 strip in 8 survives. With the code (green), almost every strip
survives until about 1 bit in 100 is wrong, and many still do at 3 in 100.

### Spreading the damage: interleaving

Errors on the air tend to come in bunches: a short burst of interference, or one frequency that
fades out. A bunch of 10 wrong bits in one codeword is far too many for Golay to fix. So the
sender **interleaves** the bits: it spreads each codeword's 24 bits all over the packet (bit *k*
goes to place *k* × 97, counted round 4,224 places), so the bits that sit next to each other on the
air belong to different codewords. A bunch of 10 wrong bits on the air becomes 10 codewords with
one wrong bit each, and Golay fixes every one.

### Using "how sure": soft decisions

When the Mini reads a bit, it also knows how *sure* it is: a bit that arrived clearly near 1 is
more trustworthy than one that only just tipped over the line. When Golay can't fix a codeword,
the Mini tries flipping the four least sure bits, in all 16 combinations, and keeps the one that
makes a real codeword with the smallest penalty. This trick (called **Chase-2**) lets the Mini
read pictures through about 2 dB more noise, which is like the signal being 60% stronger.

## Try it

1. A 4 × 4 block at 16 bits a pixel has how many bits? DXT1 stores it in 64. How many times
   smaller is that?
2. Golay fixes up to 3 wrong bits in each 24-bit codeword. A burst of noise ruins 12 bits that
   sit next to each other on the air. What happens without interleaving? With it?
3. Why is it better to throw away a strip whose CRC doesn't match than to show it?
4. With the Golay code, a picture takes twice as many bits. Suppose instead you sent each strip
   twice without any code. Why is Golay the better deal?

<details>
<summary>Answers</summary>

1. 16 × 16 = 256 bits. 256 ÷ 64 = 4 times smaller.
2. Without interleaving, the 12 wrong bits land in one or two codewords: far more than 3 each, so
   they can't be fixed and the strip is lost. With interleaving, the 12 bits belong to 12
   different codewords with one error each, and every one is fixed.
3. A strip with wrong bits would draw wrong colours in random blocks, and could even land in the
   wrong place if the strip number was hit. Keeping the old strip for one more frame looks much
   better than a flash of garbage.
4. Sending twice also doubles the bits, but if both copies have an error you can't tell which is
   right, and errors anywhere in a 262-byte strip are likely at a bad bit rate. Golay can *repair*
   3 errors in every 24 bits, so a strip survives even when there are dozens of wrong bits
   scattered through it.

</details>

Previous: [Analog TV on the air](03-analog-on-the-air.md) · Next: [OFDM: many slow carriers](05-ofdm.md)
