# 6. Inside the Mini

So far this course has been about the signals. This chapter is about the receiver: a handheld
radio that costs about as much as a pizza, was designed to talk on 2 m and 70 cm, and was never
meant to show television at all. Getting it to do that took a few surprises, some detective work,
and a lot of counting microseconds.

## Two radios in one

The UV-5R Mini has two chips that matter here:

- a **BK4829** radio chip, which does the radio's normal job: FM voice on 2 m and 70 cm;
- a **JieLi AC695N**, the radio's "brain". It holds the processor that runs the firmware, 192 KB
  of memory, the screen's connection, and a complete **Bluetooth radio** for 2.4 GHz, used by the
  stock radio to talk to a phone or a headset.

Bluetooth lives at 2.4 GHz, and the amateur 13 cm band is right there too. Bluetooth signals are
only about 1 MHz wide, so the chip's receiver doesn't need to be special. But somewhere inside, it
turns the incoming radio wave into two streams of numbers, **I and Q**, and the blowfang project
found a way for a program to copy those numbers straight into memory. We call that the **I/Q
tap**. It delivers 6 million samples a second, which means the Mini can hear a slice of the radio
dial 6 MHz wide, anywhere in 2390-2450 MHz. That turns the Mini into a small
**software-defined radio**: the hardware only delivers raw samples, and a program decides what to
make of them.

![The Mini's receive path](figures/mini-blocks.png)

The TV receivers run as **RAM modules**: programs sent to the radio over its cable and run from
memory, without changing the radio's firmware. They only receive: they never switch on the
Bluetooth transmitter.

## Tuning a little to one side

The Mini doesn't tune exactly to the TV carrier. It tunes its receiver (its **LO**, local
oscillator) 1.5 MHz below it, so the carrier lands 1.5 MHz above the middle of its 6 MHz window.
That's because the middle of the window is messy: the chip's own oscillator leaks a little
signal there, and a faint mirror image of everything appears on the opposite side. Putting the TV
signal off to one side keeps it clear of both.

For DATV this offset has a lovely bonus. The Mini's FFT machine splits its 6 MHz window into 512
slots exactly 11,718.75 Hz apart, the same spacing as the DATV subcarriers (chapter 5). With the
carrier 1.5 MHz up, the DATV signal's centre lands *exactly* on slot 128, with every subcarrier
on a slot of its own. The transmitter and receiver were designed to fit each other like that.

## Lesson 1: the samples come out backwards

The first pictures came out as noise, then as a picture with a strange smooth ramp across every
line, which looked like the receiver's gain was drifting. It took a day to find the real reason:
the I/Q tap writes each burst into memory **backwards in time**. The first sample is at the end.
Read forwards, every line was mirrored and the sync pulses were in the wrong place. Once the
program read the burst from the end, the test card appeared.

## Lesson 2: there isn't room for a picture

One field of analog TV at 6 million samples a second is 99,822 samples, and each sample takes 4
bytes: about **400 KB**. The whole chip has 192 KB, and a module gets about 88 KB of it. The Mini
can't even hold one field.

So the analog receiver works in **strips**. During one field it grabs a burst of up to about 2 ms,
which covers a few dozen lines: one strip of the picture. It turns those lines into pixels, draws the
strip on the screen, and then, during the *next* field, grabs a *different* strip. The picture
is built up from 10 or 12 strips over 10 or 12 fields. Since a field is 16.6 ms, a whole picture
takes about a sixth of a second to sweep through, and the colour receiver shows about **10 to 11
whole pictures a second**.

To read each line the Mini uses the carrier itself. During the sync pulse and back porch, when the
colour signal on Q is zero, it measures exactly where in its swing the carrier is (its phase).
Then, knowing that, it can read I (brightness) and Q (colour) separately for the rest of the line.
This is called **coherent** detection, and it's why the big carrier of chapter 3 isn't wasted.
It adds the two lines of each picture row together, which lowers the noise.

## Lesson 3: the radio can hear itself

When the Mini drew on its screen while a burst was coming in, DATV packets suddenly started
failing. A test that changed only that one thing gave startling numbers:

| What else was happening during the I/Q tap | Packets found | Packets clean |
|---|---|---|
| nothing | 100% | 99% |
| sending pixels to the screen (by DMA) | 21% | 0% |
| sending pixels to the screen (by the processor) | 18% | 0% |

The screen's wires carry fast digital signals, and their electrical noise reaches the 2.4 GHz
receiver a few centimetres away. Even scanning the keypad was enough to spoil some packets. The
rule that came out of it: **while the tap runs, nothing touches the screen or the keys**. The
modules draw and check keys only in the gaps between bursts.

## Lesson 4: speed up the brain, carefully

The processor normally runs at 48 MHz. The chip's usual way of raising its speed left the 13 cm
receiver deaf until the next restart. A careful way to change only the right clock settings
(`mod/cpu_clk.h`) reached **120 MHz** with the receiver still awake. Each TV module raises the
clock when it starts and puts it back when it ends.

## DATV: a race against the clock

DATV packets arrive every 1.344 ms, and there's no slowing them down. Each one needs work: find
the STF, run 13 FFTs, undo the channel on every subcarrier (the **equalizer**), and check and fix
the Golay codewords. At first that took about 15 ms a packet, and the Mini managed **1.1
pictures a second**. After many rounds of speed-ups it takes 3.8 ms:

![The Mini's work for one packet, against the packets on the air](figures/mini-budget.png)

3.8 ms is still almost three packets' worth of time. The Mini can't read every packet, so it reads
**one in every three**. Here the regular timing of the packets helps again: they arrive like
clockwork, every 1.344 ms, so once the Mini has caught one it knows exactly when the next useful
one will start. It grabs a burst just long enough for that packet, decodes it while the next ones
go by, and is ready just in time for the one after. This is the same **flywheel** idea as the
analog sync of chapter 2. Catching one packet in three, it can collect 744 ÷ 3 ÷ 30 = 8.3
pictures a second at best, and it measured **7.9**.

The speed-ups that mattered most:

- **Work while the samples arrive.** The tap fills memory at a steady pace, so the Mini starts
  decoding the start of a burst before the end of it has arrived.
- **Halve the samples before the FFT.** A small filter halves the sample rate, so each FFT has 256
  points instead of 512.
- **Don't wait for the cable.** Status messages sent over the cable at 9,600 baud were holding the
  processor up for a millisecond per character. Handing them to the chip's DMA freed that time.
- **Check the keys in the gaps**, not during a burst (lesson 3 again).
- **Stop searching early.** Once the STF is clearly found, stop looking further.

### Tearing, and how to stop it

Reading one packet in three has a side effect. The strips of one picture arrive spread over
several of the Pluto's pictures, so in a moving scene the top of the screen might come from one
moment and the bottom from another: **tearing**. The fix is to collect a whole picture's strips
first, using the frame number in each packet (chapter 4), and only then draw it. With that, the
Mini shows **7 whole, tear-free pictures a second**.

## The result

![What the Pluto sent, and what the Mini showed](figures/on-the-radio.png)

| | Analog colour FSTV | DATV |
|---|---|---|
| On the air | AM, colour on Q, 2.5 MHz wide | OFDM, 192 subcarriers, 2.25 MHz wide |
| How the Mini reads it | finds sync, measures the carrier's phase, reads lines in strips | finds packets, FFT, equalizer, Golay, CRC |
| Pictures a second | 10-11 | 7.9 (7.0 whole, tear-free) |
| How it looks | grainy, softer | sharp, exactly as sent |
| Module | `radios/uv5rmini/mod/fstv.c` | `radios/uv5rmini/mod/datv.c` |

Both pictures above came off the Mini's own screen. The analog one is grainy because at this
signal level some noise gets into every pixel. The DATV one matches what the Pluto encoded bit for
bit.

## Try it

1. A module has about 88 KB. At 4 bytes a sample and 381 samples a line, how many lines of analog
   TV fit into 88 KB? (1 KB = 1,024 bytes.)
2. Suppose the Mini could decode a packet in 2.5 ms. It would then read one packet in every two.
   How many pictures a second could it collect?
3. The screen is inside the same radio. Why can drawing on it spoil the reception of a station
   that's metres away?
4. Why does the Mini tune 1.5 MHz *below* the TV carrier, instead of right on it?

<details>
<summary>Answers</summary>

1. 88 × 1,024 = 90,112 bytes, ÷ 4 = 22,528 samples, ÷ 381 ≈ 59 lines. A whole field is 262
   lines, so the Mini works on strips of about 30 lines and leaves the rest of its memory for the
   program and the picture.
2. 744 packets a second ÷ 2 = 372 packets it reads, ÷ 30 strips a picture = 12.4 pictures a second.
3. The station's signal is very weak by the time it reaches the Mini, far weaker than the
   electrical noise of the screen's fast-switching wires just a few centimetres from the antenna
   and the receiver. That noise reaches the receiver and drowns the weak signal.
4. The middle of the Mini's window has the chip's own leaking oscillator, and the opposite side
   has a faint mirror image. With the carrier 1.5 MHz up, the TV signal avoids both. For DATV it
   also lines the subcarriers up exactly with the Mini's FFT slots.

</details>

Previous: [OFDM: many slow carriers](05-ofdm.md) · Next: [Analog or digital? Range, rules and what's next](07-analog-or-digital.md)
