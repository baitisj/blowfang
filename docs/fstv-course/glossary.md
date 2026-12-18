# Glossary

Every term in the course, in plain words. The chapter where it first matters is in brackets.

**AFC** (automatic frequency control). The receiver measuring how far off frequency a signal is
and retuning itself to cancel the difference. The Mini does it for DATV. [5]

**AM** (amplitude modulation). Sending a signal by changing a carrier's strength. Analog FSTV on the
Mini is AM. [3]

**Back porch.** The 4.7 µs after a line's sync pulse, at the blanking level, before the picture
starts. The Mini measures the carrier's phase here. [2]

**Bandwidth.** How much room on the radio dial a signal takes, in hertz. The faster a signal
changes, the more bandwidth it needs. [1]

**Blanking level.** The carrier strength (0.75) when nothing is being drawn: between the sync pulse
and the picture, and on the lines with no picture. [2]

**Burst.** One stretch of samples the Mini grabs through its I/Q tap, a few milliseconds long. [6]

**Carrier.** The steady radio wave a transmitter sends, at one exact frequency, that the
information is put onto. [3]

**Cb, Cr.** The two colour differences: how much bluer (Cb) or redder (Cr) a pixel is than its
brightness. With brightness (Y), they give red, green and blue. [3]

**Channel estimate.** What the receiver learns from the LTF about how each subcarrier was weakened
and turned on the way, so it can undo that. [5]

**Chase-2.** A trick for fixing a codeword the Golay code alone can't: try flipping the least sure
bits and keep the best result. [4]

**Cliff effect.** The way a digital signal stays perfect as it weakens and then fails within a few
dB. [7]

**Codeword.** A block of bits with its check bits added. In the Golay code, 12 data bits + 12 check
bits = 24. [4]

**Coherent detection.** Reading a signal using its carrier's exact phase, which lets a receiver
separate I from Q. [6]

**Compression.** Writing a picture (or sound) in fewer bits. DXT1 is a simple kind. [4]

**CRC** (cyclic redundancy check). A check number worked out from a packet's bytes, so the receiver
can tell whether the packet arrived damaged. [4]

**Cyclic prefix.** A copy of the end of an OFDM symbol put in front of it, so echoes don't spoil
the part the receiver listens to. [5]

**dB** (decibel). A way to compare two strengths by ratio. +3 dB is about double, +10 dB is ten
times, +20 dB is a hundred times. [4]

**DATV** (digital amateur television). Television sent as bits. Here: DXT1 pictures, Golay-coded,
on OFDM. [Intro]

**DMA** (direct memory access). Part of a chip that moves data (for example from the I/Q tap into
memory, or from memory to the screen) without the processor doing it. [6]

**DXT1.** A picture compression format from 3D graphics cards: each 4 × 4 block stored as two
colours and a 2-bit choice per pixel, 4 bits a pixel in all. [4]

**Equalizer.** The part of the DATV receiver that undoes the channel's effect on every subcarrier,
using the channel estimate. [6]

**FFT** (fast Fourier transform). An algorithm that turns a stretch of signal into the strength and
phase of every frequency in it. The Mini's chip has an FFT machine built in. [5]

**Field.** One pass down the screen: 262 lines, 16.6 ms, with its own vertical sync. [2]

**Flywheel.** Using the fact that something repeats on a fixed schedule (lines every 63.5 µs,
packets every 1.344 ms) to predict when the next one comes, so the receiver only needs to look
there. [2, 6]

**FM** (frequency modulation). Sending a signal by moving a carrier's frequency up and down. Most
amateur TV on 13 cm and 23 cm uses FM, but it's too wide for the Mini. [3]

**Frame.** One complete picture of a moving sequence. Counted in frames per second (fps). [1]

**Front porch.** The short gap (1.5 µs) at the end of a line, after the picture and before the next
sync pulse. [2]

**FSTV** (fast-scan television). Television that sends pictures as fast as they move, like
broadcast TV, as opposed to slow-scan. In this course, the analog kind. [Intro]

**Golay code (24, 12).** An error-correcting code that adds 12 check bits to every 12 data bits and
can fix any 3 wrong bits out of the 24. [4]

**I and Q** (in-phase and quadrature). Two parts of a signal a quarter of a swing apart, which can
carry two separate things on one carrier. [3]

**I/Q tap.** The way into the Mini's Bluetooth chip, found by the project, that copies its received
I and Q samples into memory: 6 million a second. [6]

**Interleaving.** Spreading each codeword's bits all over a packet so that a burst of errors on the
air becomes single errors in many codewords. [4]

**Line.** One row of the picture as it's sent: 63.5 µs with its sync pulse, back porch and 128
pixels. Each picture row is sent on two lines. [2]

**LO** (local oscillator). The steady wave inside a receiver that decides which frequency it's
tuned to. The Mini sets its LO 1.5 MHz below the TV carrier. [6]

**Low-pass filter.** A filter that lets slow changes through and removes fast ones. It keeps the
TV signal from spreading wider than it needs. [3]

**LTF** (long training field). The second symbol of a DATV packet, with known values on every
subcarrier, used for the channel estimate. [5]

**Negative modulation.** Analog TV where brighter means a *weaker* carrier, so the sync pulses are
the strongest part of the signal. [2]

**OFDM** (orthogonal frequency-division multiplexing). Sending data on many closely packed
subcarriers at once, each changing slowly. Used by Wi-Fi, phones and digital TV, and by DATV
here. [5]

**Orthogonal.** Not getting in each other's way: OFDM subcarriers each fit a whole number of waves
into the listening window, so they cancel out when the receiver measures any other one. [5]

**Packet.** One unit of DATV: 14 OFDM symbols, 1.344 ms, carrying one strip (262 bytes). [4, 5]

**Part 97.** The US rules for amateur radio, from the FCC. [7]

**Phase.** Where in its swing a wave is at a given moment. [3]

**Pilot.** An OFDM subcarrier with a known value, used to track the signal's phase during a
packet. [5]

**Pixel.** One dot of a picture, described by a number (grey) or three numbers (colour). [1]

**Pluto** (ADALM-Pluto). A small software-defined radio made by Analog Devices, the bench's test
transmitter. [Intro]

**PSNR** (peak signal-to-noise ratio). A measure of how close a picture is to the original, in dB:
higher is closer. [4]

**QPSK** (quadrature phase-shift keying). Putting 2 bits on a subcarrier by pushing it forward or
back on both I and Q: four positions. [5]

**RAM module.** A program sent to the Mini over its cable and run from memory, without changing the
radio's firmware. The TV receivers are RAM modules. [6]

**RGB565.** Colour in 16 bits: 5 bits of red, 6 of green, 5 of blue. The Mini's screen uses it, and
so does DXT1. [1]

**Scan.** Going through a picture line by line, top to bottom, to send it. [1]

**Sideband.** The spread of power above and below a carrier caused by changing it. Wider for faster
changes. [3]

**Software-defined radio** (SDR). A radio whose hardware only delivers raw samples, with a program
doing the rest. The Pluto is one; the I/Q tap makes the Mini one on 2.4 GHz. [6]

**Spectrum.** A graph of where a signal's power sits on the radio dial. [3]

**SSTV** (slow-scan television). Sending still pictures slowly through a voice channel, from 8
seconds to a few minutes a picture. [1]

**STF** (short training field). The first symbol of a DATV packet, made of two identical halves, so
the receiver can find where a packet starts and how far off frequency it is. [5]

**Strip.** A horizontal band of the picture handled as one piece: in DATV, 4 rows of pixels (one
packet); in the Mini's analog receiver, the few dozen lines of one burst. [4, 6]

**Subcarrier.** One of the many small carriers in an OFDM signal. DATV has 192: 176 for data and 16
pilots. [5]

**Symbol.** In OFDM, one time slot in which every subcarrier holds one value: 96 µs here. [5]

**Sync pulse.** A marker in an analog TV signal: horizontal sync starts each line, vertical sync
starts each field. [2]

**Tearing.** A moving picture showing parts of different moments at once, because its strips came
from different frames. [6]

**Test card.** A picture designed to show what's wrong with a TV link: bars, fine stripes,
checkerboards, and the station's callsign. [1]

**Threshold** (FM). The signal strength below which an FM picture or sound falls apart instead of
just getting noisier. [3]

**Y.** Brightness, in colour TV. [3]
