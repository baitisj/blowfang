# A chirp modem on the K6: chirp1

*2026-11-30. Code: `modem/chirp.py`, `c/k6/mod/chirpcap.c` (and `chirpcap_lin.c`),
`tools/pluto_bench.py chirp`, `tests/test_k6_chirpcap.py`.*

## The question

Can a BK4819-family radio (the K6's FD6818) carry a LoRa-style chirp modem, and would it reach
further than the chip's own 2400 baud FSK? LoRa itself is a separate radio chip; what we can borrow
is the waveform: chirp spread spectrum (CSS). A symbol is a linear sweep, cyclically shifted by
its value; the receiver multiplies by the conjugate unshifted sweep and an FFT finds one tone. Each
doubling of the spreading factor (SF) halves the rate and buys about 3 dB.

The FD6818 can't send a true RF chirp from its synthesiser (its registers latch, no ramp), but any
FM radio can send an **audio** chirp (300 to 2700 Hz) through its tone oscillator or microphone
path. The K6 can hear it through PA11, the beep pin read as a one-pin converter on the chip's audio
output (`c/k6/mod/pa11adc.h`, about 8 kHz, the whole CPU while it runs).

Our own numpy model (5 dB noise figure, symbol error rate 5 % or less) puts the edges at:

| path | edge, C/N0 | about, at the K6 | rate |
| --- | --- | --- | --- |
| 2400 baud 2-FSK through the FM discriminator (ideal detector) | 49 dB-Hz | -120 dBm | 2400 bit/s |
| audio chirp SF7 through the FM discriminator | 40 dB-Hz | -129 dBm | 131 bit/s |
| audio chirp SF10 through the FM discriminator | 35 dB-Hz | -134 dBm | 23 bit/s |
| audio chirp SF7, linear baseband (AF select 4) | 36 dB-Hz | | |
| true RF chirp SF7, linear baseband | 29 dB-Hz | | |

The FM rows sit below the FM threshold (C/N under 0 dB in 12.5 kHz). Classic FM theory says the
discriminator's clicks wreck everything there; the model says the dechirp still integrates enough
of the energy. chirp1 is the bench test that settles which.

What the chirp receiver keeps from the published LoRa structure (facts, not code: gr-lora_sdr is
GPL-3): dechirp and FFT, an up-and-down preamble (to separate a frequency offset from a timing
offset), Gray coding, a diagonal interleaver, and the low-data-rate mode for long symbols. What it
drops: the LoRa header and CRC quirks, the sync-word nibbles, the whitening table, soft LLRs.

## The test

Receive only on the K6. The Pluto sends; the K6's RAM module records and dumps.

- **Packet** (`modem/chirp.py`): SF7, 2400 Hz sweep from 300 Hz (128 symbols of 53.3 ms). 8
  upchirps, 2 sync symbols (24, 104), 2 downchirps, then 10 known data symbols from a seed (the
  slot number), so the reader counts symbol errors. 1.17 s.
- **Grid**: 48 slots of 6 s; slot k starts 2 s + 6k s after the cue (the Pluto's opening MCW ID,
  6 dB over its base level) ends. The packet starts 0.45 s into its slot. Each round walks the
  ladder 0, -4, ... -40 dB below the base gain (digital levels) and one silent slot; the FM pass
  is 4 rounds, the linear pass 2 rounds of each of its two kinds.
- **K6** (`chirpcap.c`): once the upload's tail is gone (a second under -85 dBm) it reads its RSSI
  floor for a second, says `chirp ready` and waits for the cue: a carrier that rises 8 dB over the
  floor's highest reading (and over -112 dBm), holds 1 to 15 s, and falls. Each
  slot: 1100 samples to settle (and set a gain shift from the noise), then about 2 s of 4-bit IMA
  ADPCM, the RSSI before and at the middle, and the dump (`chirp s` and `c` lines, see the module's
  header). It writes REG_47 (AF select) and REG_48 (AF gain) and puts them back; the speaker's
  amplifier stays off. Nothing is transmitted.
- **Passes**: `chirpcap` (AF select 1, the FM receiver, `fm` packets at 2.5 kHz deviation);
  `chirpcap_lin` (AF select 4 with the mic ADC and TX DSP on, the channel's baseband before the
  demodulator: `fmo` packets, an FM chirp at 1.2 kHz deviation 150 Hz above the K6's frequency, and
  `rf` packets, the Pluto's carrier itself sweeping, which only a flat transmitter can send).
- **Pluto**: `pluto_bench.py chirp [--lin] --follow K6LOG --gain -70`. Base gain -70 is about -88
  dBm at the K6 (the fsk24 sweep's -60 read -79 dBm, -70 read -88), so the ladder spans about -88
  to -128 dBm, and the cue comes at about -82. The signal goes 250 kHz above the Pluto's LO, as the fsk24 sweep, so its LO leak and
  image sit off the channel.

### Without the IC-7100

`k6_upload.py --via pluto --listen log --log K6LOG` uploads with the Pluto alone: no rigctl, no
recording. It watches the K6 logger's file for the module's first say line instead of decoding the
K6's reports, and sends every chunk again (F/1800) until one shows, `--rounds` times at most. The
bench runner leaves the IC-7100 alone for such a step, even while it is held for Jeff or on HF.

A job, in order: the K6 logger (`run:k6.log`), a Pluto wake (`send job:wake.wav --gain -30`),
`k6.upload` of the built `chirpcap.bin` with `--via pluto --listen log --log run:k6.log
--pluto-gain -40 --api-level 4 --telemetry 0 --rounds 3 --run-s 0`, `pluto chirp --follow
run:k6.log --out run:chirp1`, a wait for `chirp done`, the logger's stop. A run's log is about 1.5
MB, over the inbox's 512 KB a returned file, so `--out` leaves the K6's chirp lines in parts
(`chirp1-00.txt` ..., 12 slots each, about 200 KB) and the report (`chirp1.json`, and the table in
the step's output).

### Reading it

    python3 -m modem.chirp report k6.log [--json out.json]
    python3 -m modem.chirp report chirp1-*.txt          (the parts --out left)

One row a step: packets, symbol error rate blind (the reader finds each packet's start itself) and
with the start taken from the strong packets (genie), sync found, RSSI at mid-capture, clipped
samples, bytes lost from the serial dump. Off-air captures stay off the repository; the table is
the result.

## Results

**chirp1fm, 2026-11-30 19:31-19:38Z (base gain -80): no data.** Every step ran: the wake, the
Pluto-only upload (one send, 35 s, the module's first line 1 s after it), the 297 s of packets
(kept up). But no capture held a packet at any level; each looked like the silent slots. The
K6's RSSI with the Pluto silent read -101 to -111 dBm, over the cue's fixed -112 dBm threshold, so
the module took the floor for the cue and started its grid about 4 s before the Pluto's: the
packets fell between captures. Fixed (PR #330): the floor-relative cue above, the base gain 10 dB
higher, and the returned parts keep the logger's time stamps.

**chirp1fm2, 21:17-21:23Z (base gain -70): the FM path's edge is about -103 dBm.** The cue read
fl=-102 th=-94. Blind decoding, 4 packets a step (levels from the K6's RSSI meter at mid-packet;
under about -100 dBm the meter is near its floor, so those are step-scaled):

| step dB | K6 RSSI dBm | SER blind | sync found |
| --- | --- | --- | --- |
| 0 | -94 | 12% | 3/4 |
| -4 | -98 | 18% | 4/4 |
| -8 | -100 (about -102) | 28% | 3/4 |
| -12 | -102 (about -106) | 100% | 1/4 |
| -16 to -40, silent | -102 to -105 | about 100% | 0/4 |

- Chip D/2400 FSK fell off at -96 to -99 on the same meter (docs/k6-fsk24.md, sweep 3): the chirp
  is about 5 dB better at 131 bit/s against 2400, not the model's 9 dB over an ideal detector.
- The FM threshold is real here: the capture's hiss quiets under the signal (rms 7,070 silent,
  4,830 at step 0, 5,930 at -8) and stops quieting from -12 on, where decoding collapses. The
  model's discriminator was too kind below threshold.
- Strong packets still lose symbols, nearly all one bin off, and which ones depends on the symbol's
  value (13-23 read one high, 44-76 one low): dispersion in the receiver's audio filters, most
  likely. Gray coding and FEC (one bit an off-by-one), or an equaliser trained on the preamble, fix
  that; neither moves the edge.
- The packet's start moves about 2.5 samples a slot (about 50 ppm between the K6's ms clock and the
  Pluto's stream), so the reader finds each packet's start itself.

**chirp1lin2 (21:51Z, gain -70) and chirp1lin3 (22:00Z, gain -40): the linear tap is deaf.** At
-94 dBm and below, AF select 4 with the TX DSP on held nothing over its floor (and the RSSI floor
read 9 dB higher with those bits on). At gain -40 the channel does show: +15 dB over the tap's own
floor at -59 dBm, +8 at -74, +6 at -78, nothing under about -85. The true RF chirp read its sync
and about half its symbols at -58 to -62 dBm. The floor is the tap and the converter, not the
channel: about 60 dB short of a linear receiver at that level. REG_7D (the mic ADC gain, +15 to
+17 dB in the mic tests) was left as it was.

So on the K6 a chirp modem works only through the FM receiver, where the threshold holds it to
about 5 dB past the chip's own FSK. Kept as a robust low-rate mode at best; a long-range mode
needs a receiver without the discriminator, and the K6 has none sensitive enough.
