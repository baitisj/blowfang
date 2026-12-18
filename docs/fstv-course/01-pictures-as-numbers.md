# 1. Pictures as numbers

Before a radio can send a picture, the picture has to become something a radio can send: a
stream of numbers, one after another. This chapter is about turning a picture into that stream,
and about how fast the stream has to flow for the picture to move.

## A grid of dots

Look closely at any screen and you'll see it's made of tiny dots in a grid. Each dot is a
**pixel** (short for "picture element"). The Mini's screen is 128 pixels wide and 128 tall. The
television pictures in this course use 128 × 120 of them and leave the bottom 8 rows for a status
line (the frequency, how well the picture is locked, how many frames a second).

For a grey picture, each pixel is one number: how bright it is. We use 0 for black and 255 for
white, which fits in 8 bits (2⁸ = 256 levels). A colour pixel needs three numbers, how much red,
green and blue light to mix. The Mini's screen takes 16 bits a pixel: 5 bits of red, 6 of green
and 5 of blue (green gets the extra bit because our eyes are most sensitive to it). That format is
called **RGB565**.

![The grey and colour test cards](figures/cards.png)

These are the two **test cards** the bench sends. A test card is a picture built to show what's
wrong when something is wrong:

- The **bars** along the top step from black to white (grey card) or run through the colours
  (colour card). If the receiver gets brightness or colour wrong, the bars show it at once.
- The callsign **AG7EW** is the station's identification. The law says every amateur
  transmission must identify itself, and a TV station can do that in the picture.
- The **thin stripes** right of AG7EW (grey card) are 1, 2 and 4 pixels wide. If the receiver
  can't follow fast changes, the 1-pixel stripes blur into grey first.
- The **checkerboard** and the **diagonal edge** at the bottom show whether the lines of the
  picture are lined up with each other. If they slide sideways, the edges go jagged.
- The colour card's **fish** (the blowfang logo) has smooth shading and fine detail, which is
  the hardest thing to send well.

## Scanning: one number after another

A radio sends one thing at a time, so the grid must be put in order. Television does it the way
you read a book: the top row of pixels from left to right, then the next row, and so on to the
bottom. Each row is a **line**, and going through all the lines is a **scan**. When the scan
reaches the bottom it starts again at the top with the next picture.

![Scanning the picture, and one row as numbers](figures/scan.png)

The graph on the right is row 10 of the colour card as brightness numbers: the white bar first
(255), stepping down through the colours to the black bar (0). A row of a picture is just a graph
like this, and sending a picture means sending 120 of these graphs one after another.

## Pictures a second

A moving picture is a series of still pictures shown quickly, one after another. Your brain
blends them into motion. Around 10 pictures a second, motion starts to look like motion; film
uses 24 a second and North American broadcast TV used about 30. Each still picture is a
**frame**, and the speed is counted in **frames per second** (fps).

Now count. One 128 × 120 frame has 15,360 pixels. In colour at 16 bits each, that's 245,760 bits.
At 10 frames a second the picture needs **about 2.5 million bits every second**.

Compare that with speech. The blowfang project's voice codec, sotto, sends speech at 1,200 bits a
second. A moving picture, even this small one, needs about 2,000 times as much.

## Why TV needs so much room on the air

A radio signal that changes faster takes up more room on the dial. This room is called
**bandwidth**, measured in hertz, and it's the most important number in this course.

Think about the hardest thing a line of picture can do: alternate black, white, black, white,
pixel by pixel. To draw that, the signal has to go down and up once for every two pixels. In the
analog TV of the next chapter, the 128 pixels of a line pass in 52.6 millionths of a second
(52.6 µs). That's 64 ups and downs in 52.6 µs, or about **1.2 million a second**: the picture
needs a bandwidth of about 1.25 MHz.

A voice needs about 3,000 hertz (3 kHz). So even our small TV picture needs roughly 400 times the
room of a voice channel, and a full-size broadcast TV channel is 6 MHz wide. The whole 2 m amateur
band is only 4 MHz wide (144-148 MHz), so one TV signal wouldn't fit in it. TV goes where there's
room: the higher, microwave bands. The 13 cm band (2390-2450 MHz in the US) is 60 MHz wide, and
that's where the Mini receives it.

## Slow scan and fast scan

There's another way to send pictures by radio. **Slow-scan TV** (SSTV) squeezes a picture into an
ordinary voice channel by sending it slowly, taking from 8 seconds to a couple of minutes for one
picture. Hams use it on the shortwave bands and astronauts use it from the International Space
Station. It's lovely, but it's a slide show.

**Fast-scan TV** (FSTV) sends the pictures as fast as they happen, so they move. That's what this
course is about, in two forms: the analog way (chapters 2 and 3) and the digital way (chapters 4
and 5).

## Try it

1. How many bits are in one *grey* 128 × 120 picture, at 8 bits a pixel? How many bytes (8 bits
   each)?
2. A link carries 2,400 bits a second. How long does one *colour* 128 × 120 picture (16 bits a
   pixel) take to send through it?
3. Why does a row of alternating black and white pixels need the fastest-changing signal? What
   about a row that is all the same grey?
4. If one line of 128 pixels had to pass in half the time (26.3 µs), what bandwidth would the
   picture need?

<details>
<summary>Answers</summary>

1. 128 × 120 × 8 = 122,880 bits, which is 15,360 bytes.
2. 245,760 bits ÷ 2,400 bits a second = 102.4 seconds, almost two minutes. That's slow-scan
   territory.
3. Alternating pixels make the signal go up and down as often as it possibly can: once every two
   pixels. A row of one grey is a flat line, which hardly changes at all, so it needs almost no
   bandwidth.
4. Twice as much: about 2.5 MHz. Halving the time doubles how fast the signal must change.

</details>

Next: [Analog TV, one line at a time](02-one-line-at-a-time.md)
