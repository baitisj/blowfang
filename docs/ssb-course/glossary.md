# Glossary

Every term in the course, in plain words. The chapter where it first matters is in brackets.

**AM** (amplitude modulation). Sending sound by making a carrier stronger and weaker. It makes a
carrier and two sidebands. [1]

**Amplitude.** How big a wave's wiggles are: its strength. [2]

**Bias.** The high byte of REG_36: how hard the Mini's power amplifier is turned on. Slow (about
80 Hz) and lumpy, with about 35 dB of range. [4]

**BK4829.** The Mini's radio chip. Built for FM; it has no SSB mode. [1]

**Bus.** The three-wire connection the Mini's processor uses to write the radio chip's registers,
one at a time, about 200 to 270 µs a write. [3]

**Carrier.** The steady radio wave a transmitter makes, which modulation then changes. [1]

**CDCSS** (also DCS). A digital squelch code: a slow string of bits under an FM voice that opens
only receivers set to the same code. Its gain register, REG_51, was the Mini's first frequency
control. [3]

**Closed loop.** A method that measures where its output ended up and corrects the next step for
it, so errors can't pile up. [5]

**Compressed.** An amplifier already giving all it can: pushing it harder or slightly softer
changes nothing. [4]

**dB** (decibel). A way to write a ratio of strengths: 10 dB is 10 times the power, 3 dB about
twice, −30 dB a thousandth. [4]

**Dial frequency.** Where an SSB receiver is tuned: where the carrier would be if it were sent.
Each audio tone appears that many hertz above (USB) or below (LSB) it. [1]

**Dithering.** Switching quickly between two neighbouring settings so that, smoothed, they average
to a value in between. [3]

**Driver gain.** The low byte of REG_36: how strongly the stage before the amplifier pushes it. At
bias 120 it makes a fast ladder of levels down to −36 dB. [4]

**EER** (envelope elimination and restoration). Leonard Kahn's 1952 name for polar transmission:
send the frequency and phase with a constant-strength carrier, and put the envelope back in the
amplifier. [2]

**Envelope.** A signal's strength as it changes over time, the outline of its wiggles. [2]

**ESTOI.** A stricter version of STOI that punishes smeared sounds more. [5]

**FM** (frequency modulation). Sending sound by moving the carrier's frequency up and down. What
the Mini was made for. [1]

**FSK** (frequency-shift keying). Sending bits by moving a carrier between frequencies, a 1 on one
side and a 0 on the other. Held on its "1" side, the Mini's FSK modem became its fast frequency
control. [3]

**FT8.** A digital mode for weak-signal contacts: 79 tones, 0.16 s each, 6.25 Hz apart, 12.6 s per
message. [3]

**Harmonics.** A voice's tones at whole-number multiples of its pitch. [5]

**Hilbert transform.** A calculation that shifts every tone of a signal by a quarter wiggle,
giving the second half (Q) of the spinning arrow. [2]

**I and Q.** The two numbers that describe the spinning arrow: how far it points across, and how
far up. [2]

**Image** (firmware image). The whole program a radio runs, flashed into its memory. Images 11 and
12 let the Mini change its amplifier while transmitting. [4]

**Instantaneous frequency.** How fast a signal's arrow is turning at one moment. It can swing far
outside the voice band where the strength dips. [2]

**Intermodulation products.** Extra tones, not in the original, that appear when a transmitter
gets two tones' sum wrong. [6]

**LSB / USB.** Lower and upper sideband: SSB sending the copy of the voice below or above the
dial. [1]

**Modulation.** Changing a carrier in step with a sound or data so it carries it. [1]

**Over.** One transmission, from pressing the transmit key to letting it go. [5]

**Phase.** Where a wave is in its wiggle at a moment: the angle of the spinning arrow. [2]

**Polar transmission.** Making a signal from its strength (the arrow's length) and its angle
(frequency and phase) instead of from I and Q. [2]

**Pluto** (ADALM-Pluto). A small software-defined radio: the bench's receiver for these tests. [intro]

**RAM module.** A program sent to the Mini over its cable and run from memory, without changing
its firmware. [3]

**Register.** A numbered 16-bit memory slot inside the radio chip that controls one part of how it
works. [3]

**Sideband.** A copy of the sound's tones that modulation puts next to the carrier, one above and
one below. [1]

**Sibilants.** Hissing speech sounds like "s" and "sh". [5]

**Slot.** The time between two register writes, when the carrier holds one setting. [5]

**SSB** (single sideband). Sending only one sideband: no carrier, no mirror image. Narrow, and all
the power goes into the sound. [1]

**STOI** (short-time objective intelligibility). A computer's 0-to-1 score of how understandable
received speech is, compared with the original. [5]

**Tone grid.** A test of single tones at set frequencies and strengths, to measure frequency,
level and purity. [6]
