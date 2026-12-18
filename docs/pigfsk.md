# pigfsk: a repeater-proof, weak-signal 16-FSK for PigAlarm

PigAlarm's alerts are short (about 30 bytes, e.g. `ALERT TEMP=1.07 THRESH=2.00`) and have to
reach the house through an ordinary FM voice repeater, from a transmitter that may be barely
reaching it. `modem/pigfsk.py` is the mode, `sim/fmrepeater.py` the channel model it was sized
on, and `tools/pluto_bench.py relay` the bench test through a real cross-band repeater
(440.850 MHz PL 100 Hz in, 145.750 MHz out).

## Why audio FSK, and why slow

- **Everything is audio.** A voice repeater only promises to pass speech: its discriminator,
  de-emphasis, PL high-pass (about 300 Hz), 3 kHz low-pass, pre-emphasis and deviation limiter
  all carry an audio tone between 500 Hz and 2.5 kHz. Chip FSK (1200-6347 baud, DC-coupled) does
  not survive the PL filter, and the repeater's audio chain is not a data path.
- **No carrier to find.** An audio tone keeps its exact frequency through any number of FM hops:
  a transmitter's carrier offset only moves the discriminator's DC. The receiver only has to find
  the timing, so tones can sit one baud apart and the detector can be a plain DFT bin per tone.
- **The uplink's FM threshold sets the floor.** The downlink is strong. What kills a weak uplink
  is the repeater receiver going below its FM threshold: the discriminator's output turns into
  clicks (impulses with a flat spectrum) and the wanted audio is suppressed. A long symbol
  averages many clicks, so a slow tone mode keeps decoding well under the threshold, where speech
  and fast data have long gone. Below threshold the gains shrink fast (see the results), so there
  is no point going slower than a few baud.
- **Low tones.** Above threshold the discriminator's noise rises with frequency (6 dB less noise
  at 600 Hz than at 1200 Hz), and below threshold it is flat, so the tones sit low, 600 Hz up,
  and inside one octave so a limiter's 2nd and 3rd harmonics fall outside the set.
- **PL under the data.** The repeater opens on PL 100 Hz, so the transmission carries it all the
  way (750 Hz deviation, a little hotter than usual, to keep the tone squelch open longer).

## The packet

| | |
|---|---|
| payload | 30 bytes, then CRC-16/CCITT-FALSE: 256 bits |
| code | tail-biting K=7 rate 1/3 (133, 171, 165; `modem/fec.py`): 768 coded bits, no tail |
| interleave | coded bit *i* to slot *i* x 467 mod 768, 4 bits a symbol, Gray coded |
| frame | C16, 96 data, C16, 96 data, C16 = 240 symbols (C16: the order-16 Welch-Costas array, 3^i mod 17 - 1) |
| tones | 16, phase continuous, F0 = 600 Hz, one baud apart |
| on air | PL lead 1 s, MCW AG7EW, the packet(s), MCW AG7EW, all over PL; data 2500 Hz, PL 750 Hz deviation (`--dev 3250`) |

| profile | samples a symbol (8 kHz) | baud | tones | one packet |
|---|---|---|---|---|
| quick | 160 | 50 | 600-1350 Hz | 4.8 s |
| fast | 320 | 25 | 600-975 Hz | 9.6 s |
| slow | 640 | 12.5 | 600-787 Hz | 19.2 s |
| slower | 1280 | 6.25 | 600-694 Hz | 38.4 s |

The receiver bandpasses the tone set, takes the 16 tones' energies every 1/8 symbol, scores each
start on the three Costas arrays (each sync symbol's Costas tone as a share of that symbol's
energy, so a click that lights every tone scores nothing), and for the best starts refines the
timing to 1/32 symbol, normalises each tone by its own median over the data symbols, estimates
the symbol SNR from the sync tones, and turns the energies into bit LLRs with the noncoherent
likelihood log I0(2 sqrt(snr e)), then Viterbi and the CRC. Every tone a transmitter needs is
one frequency at a time, so a BK4819/BK4829 radio can send it with its tone generator (REG_71,
as `ft8tx` does) while its CTCSS generator sends the PL.

```
python3 -m modem.pigfsk wav OUT.wav --profile slow --text "ALERT TEMP=1.07 THRESH=2.00"
python3 -m modem.pigfsk decode IN.wav --profile slow
```

## Model results (2026-12-15)

`python3 -m sim.fmrepeater sweep --profile P --cnr=... --trials N`: complex noise ahead of a
12 kHz IF filter and a limiter-discriminator (so the clicks are real), then the repeater's audio
chain, a clean downlink. CNR is in the repeater's IF bandwidth; dBm assumes a 7 dB noise figure
(-126 dBm at CNR 0 dB). A typical "0.2 uV for 12 dB SINAD" receiver is near CNR +5 dB here.

| profile | decodes every packet down to | last partial | PL tone over noise there |
|---|---|---|---|
| fast (9.6 s) | CNR -4.5 dB (-131 dBm) | -5.5 dB | ~8 dB |
| slow (19.2 s) | CNR -6 dB (-132 dBm) | -7 dB | ~5 dB |
| slower (38.4 s) | CNR -7 dB (-133 dBm) | -8 dB | ~4 dB |

- The edge is about 10 dB under the receiver's 12 dB SINAD point, and roughly where the PL tone
  itself sinks to 5-8 dB over the noise. So through a real repeater the **repeater's squelch is
  likely the floor, not the modem**: a repeater that drops out when its tone decoder loses PL
  stops relaying about where pigfsk stops decoding. Slower profiles only pay off if the repeater
  keeps relaying (a tone squelch that holds, or carrier squelch wide open).
- Halving the baud buys only 1-1.5 dB here: under threshold the click rate and the signal
  suppression grow fast. Changing the LLRs (per-symbol click blanking, clipping) changed nothing:
  the cliff is the FM threshold, not the code.
- Deviation: data at 3.5 kHz (`--dev 4500`) gains ~1 dB over 2.5 kHz; 1.7 kHz loses ~1.5 dB.
  A narrow (7.5 kHz) repeater IF has the same CNR edge and 2 dB less noise, so 2 dB better in dBm.
- For scale: K6 chip FSK 2400 stops near -96..-98 dBm and the FM chirp modem near -103 dBm on
  the bench (`docs/k6-chirp.md`); those were the K6's own receiver, so the bench run is what
  settles pigfsk's real number.

## Bench: through the cross-band repeater

`pluto_bench.py relay` sends one WAV at each total TX gain (the AD9361 down to -89.75 dB, then
digital down to 50 dB more, the signal 250 kHz above the TX LO so its leak is off the channel),
each its own transmission with the MCW ID, while the Pluto's own RX hears the repeater's output
(LO 60 kHz below `--rx-hz`). Each send's discriminator WAV stays in the run folder on hamlet; the
JSON that comes back has the repeater's carrier share during each send (did it relay?), the RX
floor and level, and with `--decode pigfsk:PROFILE` the packets that came through.

```
python3 -m modem.pigfsk wav pig-fast.wav --profile fast --packets 1
python3 tools/pluto_bench.py relay pig-fast.wav --hz 440850000 --rx-hz 145750000 \
    --gains=-60,-70,-80,-90,-100,-110,-120 --decode pigfsk:fast --out relay.json
```

A runner job using it claims the whole bench (`"freq_mhz": "bench"`). Pluto gain -60 is about
-55 dBm into its antenna, so the path loss to the repeater, not the Pluto, decides what a gain
means at the repeater's input; the run reads the gain where the repeater stops relaying and the
gain where pigfsk stops decoding, and the difference between them is the answer.

First run (2026-12-15, `pig2-relay`, the repeater's squelch at 1): at Pluto gains -30, -35 and
-40 the repeater relayed and one packet decoded each time (SNR 19, 18 and 14 dB on the Pluto's
own receiver, which sits a few metres from the repeater); at -45 it relayed only part of the
send and nothing decoded; below that it stayed shut. The 16-FSK passes the real repeater's
audio chain whole; the repeater's own squelch, not the mode, ends the uplink.

## Bench: the repeater's 2 m output into the K6 (pigcap)

The use case puts the PigAlarm's relay radio and the repeater side by side, so the weak link is
the repeater's 2 m output to a K6 carried around far away. pigcap plays the repeater on the
standing 2 m channel (145.750 MHz, gain -30 dB at most, the whole bench claimed) at stepped low
levels straight into the K6, and the K6's own FM receiver records what it hears:

- the K6 runs `c/k6/mod/chirpcap.c` built with `-D CAP_HZ=145750000 -D SLOTS=39`: it tunes to
  145.750 (wide), waits for the Pluto's opening ID as its cue, then keeps about 2 s of audio
  from each 6 s slot and dumps it as text lines, with the RSSI at the start and middle;
- `pluto_bench.py pigcap --hz 145750000 --follow K6LOG --gain G --out P` sends, once the module
  says "chirp ready", the ID, 2 s of nothing, then a burst of `modem/pigfsk.py` 16-FSK tones
  (each slot's own known test symbols, 2,500 Hz deviation, no PL: the repeater strips it) in
  each slot at 0, -4, ... -44 dB under G and a silent slot, three rounds, then the closing ID;
- `pigfsk.cap_report` finds each burst's timing from the known tones and reads Es/N0 and the
  symbol error rate of a plain tone pick, a slot and a step, beside the K6's RSSI in dBm.

The repeater model says a fast packet decodes while a 2 s window's tone-pick error rate stays
under about 37% (Es/N0 above about 5.7 dB); slow under about 20% at half the rate (7.6 dB, but
twice the energy a symbol). So the step where the error rate crosses those lines, read against
the K6's RSSI, is the downlink's edge in dBm.

```
{"do": "mod.run", "radio": "k6", "args": ["chirpcap", "CAP_HZ=145750000", "SLOTS=39"], "seconds": 600, "background": true}
{"do": "pluto", "args": ["pigcap", "--hz", "145750000", "--gain", "-70", "--follow", "run:k6mod.log", "--out", "run:pigcap1"]}
```

### First downlink runs (2026-12-15, the K6 on 145.750)

Two things had to be found first (job `pigdiag1`, with the `chirp w` lines chirpcap now prints
every 10 s of its wait):

- the K6 hears 2 m: the real repeater's relay read -2 dBm at the K6, so the tune and the front
  end are right;
- the Pluto couples about 21 dB worse on 2 m than on 70 cm (its TX antenna is a 70 cm duck): the
  K6 reads about the TX gain minus 48 dB (minus 27 on 70 cm), so gain -30 reads -78 dBm. And the
  K6's 2 m floor read -86 to -88 dBm that night, site noise (it was -95 to -98 on 2026-11-19 and
  -111 on 2026-11-11). Runs at base gain -70 and -40 never raised the K6's meter over that floor
  and ended "chirp no cue".

At base gain -30 (`pigcap3` fast, `pigcap4` slow, `pigcap5` slower; three slots a step; the K6's RSSI mid-capture):

| step | K6 dBm | fast Es/N0 | fast SER | slow Es/N0 | slow SER | slower Es/N0 | slower SER |
|---|---|---|---|---|---|---|---|
| 0 | -79 | 27.8 dB | 0% | 32.5 dB | 0% | 33.7 dB | 0% |
| -4 | -83 | 21.1 dB | 0% | 23.0 dB | 0% | 26.9 dB | 0% |
| -8 | -85 | 12.7 dB | 0% | 15.3 dB | 0% | 18.3 dB | 0% |
| -12 | -86 to -87 | 3.9 dB | 48% | 7.7 dB | 16% | 10.3 dB | 0% |
| -16 | -87 | -3.6 dB | 81% | 0.5 dB | 81% | 1.6 dB | 74% |
| silent | -87 | (noise) | 91% | (noise) | 86% | (noise) | 79% |

Es/N0 falls about 8 dB for every 4 dB of signal from step -4 on: the FM threshold. Against the
model's decode lines (a 2 s window's SER under 37% fast, under 20% slow), fast decodes to about
step -10, slow to about -12 or -13 and slower to about -14: a signal of about -88 dBm (fast),
-91 dBm (slow) and -92 dBm (slower) at the K6 by the coupling above, about 1, 4 and 5 dB under
the K6's own 2 m floor reading. Each halving of the rate buys about 2 to 3 dB, then less. So on the
K6's FM receiver the mode works right down to the FM threshold and a few dB past it, and no
further: the noise floor at the K6 sets the downlink's range, and the site's 2 m noise set it to
about -90 dBm on the bench. On a quiet hillside the same margin under the K6's own floor applies.

## The K6 receiver: PIG 16FSK (`c/k6/mod/pig16rx.c`)

A RAM or SPI library module (no base flash): it tunes the K6 to 145.750 MHz (wide), takes the FM
receiver's audio through PA11 as `chirpcap` does, and decodes packets live until EXIT. A good
packet (CRC checked) goes on the screen as 30 characters, lights the LED for 5 s and is said on
the serial line (`pig16 ok t=... snr=... tries=... pay=...`). `-D PIG_N=160` picks the sender's
profile (160 quick, the default; 320 fast; 640 slow; 1280 slower); `-D PIG_HZ` the channel; `-D RUN_S` a
bench run's length.

The receiver (`c/k6/mod/pig16rx_core.h`) is integer C with no division operator: 16 tone mixers on
absolute time, symbol windows at four timing phases a quarter symbol apart, a ring of the last
240 symbols per phase (3 bits a tone), a Costas score each quarter symbol, then the same chain as
the float decoder with max-log LLRs (log I0 bought nothing in the model) and a wrap-around
Viterbi with a sliding traceback. About 9 KB of scratch and 6.2 KB of code. On the host with
white noise it decodes nearly every packet at Es/N0 7 dB (fast and slow) and some at 6 dB, about
0.7 dB behind `modem.pigfsk decode` (`tests/test_k6_pig16rx.py`).

Two things cost dBs while it was built, worth knowing for any port:

- **clipping the hiss**: with the input's noise near the clip level, hard clipping of the
  Gaussian hiss cost about 2 dB. The module scales the hiss to a mean size of about 100-190
  against a +-2047 clip.
- **timing phases**: with three phases a packet that starts halfway between two of them lost
  about 1.5 dB; four phases (an eighth of a symbol at worst) recovered it, six bought nothing more.

**The sampling is not even, so the tones follow a timer.** PA11's converter is a busy loop, so
every bit of work between two samples is a pause in the audio: TIM6 (`c/k6/mod/tim6.h`, free
running at 2 us a count) measured about 0.5-1 ms at each quarter symbol's window while a packet
is in (225 such pauses in 4.4 s) and about 65 ms for a decode (`pig16tim1`, 2026-12-17). The
first build stepped the tones a fixed amount a sample, so each pause slipped every tone's phase
(0.7 ms is 180 degrees at 700 Hz) and the four quarters of a symbol no longer added up: the bench
lost about one packet in three, often the first of a transmission. Now the tones' phases and the
quarter windows advance by TIM6's counts (`pr_push_t`, `-D PIG_TIM=2`, the default), so a pause
costs only its own time's signal; TIM6's rate is checked against the 100 us ticks every 4.4 s.
On the bench the same three-packet WAV at Pluto -40 dB decoded 2 of 3 the old way (A lost, as in
every run before) and 3 of 3 the new way, with 1-2 dB more Es/N0 (`tests/test_k6_pig16rx.py` has
the host model: an 0.8 ms pause a quarter loses both packets the old way, none the new).

### The alarm beside it: `pig16hook.h` and `pig16alrx.c` (2026-12-17)

PigAlarm's alarm on the K6 (latch, wheek, big font, heartbeat: about 8.9 KB of code) and this
receiver (about 9 KB of `pr_t` state and 7 KB of code) don't fit one 16,688-byte module block.
They never run at once, though: PA11 is the receiver's audio input and the speaker's PWM. So the
receiver built with `-D PIG_ALARM_SLOT=n` (`pig16alrx.c`: that build at -Oz, slot 25 by default)
checks library slot n on each good packet for an unpacked module named PIGALARM. When there is
one, it puts the radio's set-up back, reads the alarm's position-independent code to the top of
its own scratch (over `pr_t`, idle while it rings), hands it the packet in a 48-byte block
(`ph_t`: payload, Es/N0, RSSI and the work space it may use), runs it, and listens again. When
there isn't, it says `pig16 alarm slot=n ret=-2` (a `PH_*` code) and never stops listening. No
base flash. The alarm finds its block with `ph_get`, which also serves a run on its own from the
menu. With the receiver at about 7.0 KB, the alarm's code and work space share about 9.6 KB.
The receiver's own `pr_t` (9,044 B) and 8 B more must also fit the scratch that its code leaves,
so its code can be at most 7,612 B. Version 2's ticks and copy hold took it to 7,764 B, and it
returned -8 as soon as it started (PigAlarm's pigv2-1, 2026-12-18). `pig16alrx.c` now builds
without the `pig16 dt` lines (`PIG_DT_SAY` 0), which brings it to about 7,500 B, and a test checks
the fit.
`pig16alarm_stub.c` stands in for the alarm on the bench (it says what it was handed and returns
after a few seconds or a key; EXIT stops the receiver).

Version 2 of the hand-off (2026-12-18, PigAlarm's three asks in the handoff doc):
- **Ticks.** The receiver also calls the alarm with no packet (`why` `PH_WHY_TICK`, `len` 0) every
  `PIG_ALARM_TICK_S` (60) seconds while no sync is being checked. This runs PigAlarm's heartbeat
  watch. A tick costs the receiver about a second of listening a minute.
- **The keep area.** 32 bytes after `ph_t` (`ph_keep`) that the receiver keeps between calls, all
  0 at its start. The alarm uses them for its counts, its last packet and its heartbeat clock.
- **Flags.** The alarm sets `PH_KEEP_SCREEN` in its `ph_t` before it returns, and the receiver
  then draws nothing until its next packet.
- **Copies.** The relay sends an alert twice in its over, back to back, and the K6 hears nothing
  while the alarm rings, so the second copy used to land in the ring (PigAlarm measured about 6 s
  before the receiver listened again). Now the receiver holds a good packet and keeps listening
  until its copy decodes or `PIG_ALARM_COPY_MS` passes (one packet plus half a second: 5.3 s at
  `PIG_N` 160). It then calls the alarm once, with the better copy's Es/N0 and RSSI and `copies`
  in `ph_t` (1 or 2). A different packet arriving during the wait sends the held one at once and
  is held in its place. The cost is that a single-copy packet (a BEAT) reaches the alarm 5.3 s
  later. `-D PIG_ALARM_COPY_MS=0` calls at once, as version 1 did.

An alarm built against version 1 sees a version 2 block as no block at all, so rebuild and
reinstall slot 25 together with the receiver.

## The Mini sender: `radios/uv5rmini/mod/pig16tx.c`

A Mini RAM module (`--level 4`) that sends packets on 440.850 with PL 100 Hz: 1 s of PL, the CW
ID AG7EW, the packets, the CW ID again. The tones are the BK4829's own tone generator (REG_71
word, REG_70 level), so the radio's FM modulator carries clean 16-FSK; the encoder is
`c/common/pigfsk_tx.h`, the same bits as `modem.pigfsk`. A slow packet is 19.2 s and the image
caps a key-up at 10 s, so the module re-keys every 9.5 s on an absolute clock (the symbols keep
their places across the gap). The image clears the PL register at each key-up, so the module
writes it again after every `tx_on`.

Bench (2026-12-16, the Mini at its lowest step `PIG_PA=1`, slow profile, one packet a run):

| run | path | tone level | data deviation | PL | result |
|---|---|---|---|---|---|
| `pig16mini4` | Mini -> Pluto on 440.850 | 0x3C | 3.6 kHz | 100.0 Hz, 650 Hz dev | decoded, Es/N0 18.5 dB, SER 0.004 |
| `pig16rpt2` | Mini -> repeater -> Pluto on 145.750 | 0x3C | 4.7 kHz | none (stripped) | decoded, Es/N0 18.8 dB, SER 0.004 |
| `pig16rpt3` | Mini -> repeater -> Pluto on 145.750 | 0x2A | 3.5 kHz | none (stripped) | decoded, Es/N0 18.3 dB, SER 0.004 |

So the whole sending side works: the repeater opens on the Mini's PL and relays the three keyings
of a slow packet as one decodable packet. The repeater adds about 1 kHz of deviation, so the
default tone level is now 0x2A (about 2.6 kHz direct, 3.5 kHz relayed) to stay clear of the
repeater's limiter. The relayed 2 m output carries no PL; the K6 receiver does not need it.

## Bench: the whole chain into the K6 (2026-12-16)

The K6 ran `pig16rx` (slow profile, 145.750 MHz) from the bench runner while the sends came in.

- **Pluto straight into the K6** (`pig16k6g3`, one slow packet a gain, the Pluto's 2 m level at
  the K6 about gain - 48 dBm): decoded at gains -30 and -36 (about -78 and -84 dBm), missed -40,
  -42 and -44 (about -88 dBm and below, at the K6's 2 m noise floor of -86..-88 dBm that evening).
- **Mini -> repeater -> K6**, the K6's antenna on (`pig16k6g3`): the Pluto beside it decoded the
  relayed packet (Es/N0 22.6 dB), but the K6 logged one failed try and then **froze hard**: no
  more lines, its run never ended, and only pulling the battery brought it back. The relay reaches
  the K6 at about -2 dBm from the repeater 15 ft away (SITE-SPECIFIC).
- **The same, the K6's antenna off** (`pig16k6h`): the K6 decoded "AG7EW PIG16 MINI RPT K6"
  9 s after its first try and ended its run normally. The whole chain works.

**The freeze was a bug in the module, not RF.** Four more antenna-on runs (2026-12-17: the Pluto's
uplink through the repeater, the Mini's, and `chirpcap` with the Mini's) all ran clean, and a replay
of the whole evening froze the K6 again during a weak direct Pluto send, before any repeater. Both
freezes came at the first good packet after 100 s and 10 tries: its serial line
(`pig16 ok t=108 snr=3 tries=10 pay=` and the 30 bytes) is 65 bytes with its end, one more than
the stack buffer it was built in. The buffer is now 96 bytes (the longest possible line is 81) and
a test checks it.

## AFSK next to 16-FSK, and PIGAFSK2 (2026-12-17)

PigAlarm's first link was plain APRS-style AFSK (Bell 202, 1200 baud, AX.25 with its FCS),
received by the K6's chip. Jeff asked how it compares with 16-FSK, and how far error correction
could carry AFSK.

**The chip's AFSK is the weak part.** Its slicer (`afskrx`/`aprsclk`, FSK_PLAIN) only decodes
with the carrier within about 300 Hz: on 145.750 the Pluto sat about 450 Hz off and nothing
decoded, while 16-FSK decoded there and about 8 dB lower. On 70 cm (Pluto -> K6 on 440.850,
K6 RSSI about Pluto gain - 64 dBm that day) the chip's ladder was 11/11 at gains -30 and -33,
4/11 at -36, 0 at -39 (`pigcmp7`); 16-FSK decoded to about gain -50.

**A software AFSK receiver: `c/k6/mod/afsoft.c` (AFSK SOFT) + `afsoft_core.h`.** PA11's samples
(about 7.4 kHz), 1200 and 2200 Hz correlators over 1.25 bits, each tone's size scaled between its
own peak and valley (so twist and the FM de-emphasis do not matter), a PLL that pulls gently once
12 of the last 16 transitions sit near its zero, then NRZI, flags and unstuffing. A frame whose
FCS fails gets its 8 least sure bits flipped, one and two at a time, but only when its mean
confidence says it was signal, and only a UI frame with AX.25-shaped addresses may come out that
way (10 minutes of host noise: no false frames). Bench `afsw1` (the same WAV as `pigcmp7`):
11/11 at -30 and -33, 6/11 at -36 (3 of them by flips), 0 at -39, and 11/11 at -33 with the
carrier 1 kHz high or low (the chip: 0/4 at 500 Hz off). So about 1 dB more than the chip, and no
carrier offset limit.

**PIGAFSK2: pigfsk's coded packet in Bell 202 tones (`modem/pigafsk2.py`).** A 0.25 s preamble of
alternating bits, a 64-bit sync (0x465FEDE035B0C5A8: its off-peak and preamble correlations are at
most 7 of 64), then the same 768 coded slots as 16-FSK (30 bytes + CRC-16, tail-biting K=7 rate
1/3, interleaved; `c/k6/mod/pigvit.h` is the shared decoder) whitened by PN9, sent as plain line
bits (no NRZI, no bit stuffing). 1200 baud (0.7 s a packet) or 300 baud (`-D AFS_BAUD=300`,
2.8 s). The receiver keeps every bit's soft value in a ring and runs the Viterbi when the sync
passes (48 of 64 hard bits and over half the soft weight). The K6 decodes AX.25 and PIGAFSK2 at
once. Host FM model, 50% points in C/N0: chip AFSK about 50 dB-Hz, AFSK SOFT 48.7, PIGAFSK2 at 1200
baud 43.5, at 300 baud 41.5, 16-FSK slow about 35. So the code buys about 5 dB over AX.25 at the
same baud, the slow gear about 2 more (not the 6 dB of theory: the FM discriminator's threshold),
and 16-FSK stays about 6 dB ahead of the best AFSK.

**The K6 froze in the first two bench runs, and the cause is found.** `afsw2b` (2026-12-17
13:02Z): at Pluto gain -36 (where AX.25 got 6/11) the K6 decoded "AG7EW PIG AFSK2 B1200 01" and
"02" and one failed try, then went silent until its battery came out. `afsw2c` (15:06Z, with the
`-D AFS_HB=5` heartbeat): two failed tries, a heartbeat at 10 s, then the same. The flips'
list of the 8 weakest bits read its last slot on the call that first filled it, before writing
it. After a PIGAFSK2 try that stack slot holds the Viterbi's path metrics, so the index sent the
read past the end of RAM; a fault at rest hangs the K6 in the bootloader's handler (no watchdog
yet: the base-firmware watchdog is planned for every radio). The emulator and the host tests
happened to find small numbers there. Fixed, and `test_the_flips_read_no_slot_before_they_fill_it`
builds the core with every local preset to 0xFE bytes, which crashed the old code.

**The IF filter.** Both K6 receivers tuned the 25 kHz filter. `-D RX_WIDE=0` takes the 12.5 kHz
one: the host model puts a 4 s 16-FSK packet's 50% point 3.6 dB lower (40.3 -> 36.7 dB-Hz, 3 kHz
deviation), and the 6.25 kHz filter with 1.5 kHz deviation 1.2 dB lower again (35.5).

**The quick profile (2026-12-17).** Jeff asked for the best mode with about 4 s on the air, right
at the discriminator's wall. In the FM model (12.5 kHz filter, 3 kHz deviation, perfect timing)
every M-FSK and code rate tried at 4.0 s of data landed between 35.5 and 38.7 dB-Hz: 64-FSK rate
1/2 35.5, 16-FSK rate 1/3 36.5, 2-FSK 38.5. So the quick profile keeps pigfsk's packet and halves
`fast`'s symbols (n = 160, 4.8 s with the syncs): the real decoder's 50% point is about 37 dB-Hz,
against 41.5 for PIGAFSK2 at 300 baud (2.8 s) and about 35 for slow (19.2 s). The Mini's
`pig16tx.c` and the K6's `pig16rx.c` take `-D PIG_N=160`.

### Bench: the quick profile, the IF filter and PIGAFSK2 (2026-12-17)

The K6 ran the watchdog image (a module quiet for 13 s is reset). Pluto -> K6, one module run a
filter, 6 packets a level (3 for the slow ones). Pluto gain is relative; on 70 cm that day the
K6's RSSI was about gain - 64 dBm, on 145.750 about gain - 48 dBm.

| job | band | mode | filter | decoded |
|---|---|---|---|---|
| `pig16bw1` | 70 cm | slow (19.2 s) | 12.5 kHz | 3/3 at -46 and -50, 0/3 at -54 |
| `pig16tim2c` | 70 cm | slow | 25 kHz | the same |
| `pig16quick2` + `3` | 70 cm | quick (4.8 s) | 12.5 kHz | 6/6 at -45, -46, -47, -48 (both runs), 0/6 at -49 |
| `pig16quick2` | 70 cm | quick | 25 kHz | 3, 0, 0, 5, 0 of 6 at -45..-49 |
| `pig16quick3` | 70 cm | quick | 25 kHz | 0, 0, 0, 2, 0 of 6 at -45..-49 |
| `pig16chainq1b` | 2 m | quick | 12.5 kHz | 6/6 at -30, -33, -36, -39, 0/6 at -42 |
| `pig16chainq1b` | 2 m | quick | 25 kHz | 6/6 at -30, -33, -36, 0/6 at -39 and -42 |
| `afsw3` | 70 cm | PIGAFSK2 1200 (0.7 s) | 25 kHz | 7/8 at -36, 7/9 at -39, 0 at -42 |
| `afsw3` | 70 cm | PIGAFSK2 300 (2.8 s) | 25 kHz | 1/5 at -39, 3/5 at -42, 0 below |

- **Quick sits about 9 dB under PIGAFSK2 at 1200 baud** and a few dB above slow, as the model said.
  On 2 m it decoded to about -87 dBm, the K6's 2 m noise floor.
- **The 12.5 kHz filter is the default now** (`pig16rx.c`, `-D RX_WIDE=1` for the wide one). Slow
  did not care; quick lost most packets with the wide filter, even strong ones, which is more than
  the model's 3.6 dB of noise (a guess: PA11's 7.4 kHz sampling folds the wide filter's extra
  discriminator noise into the tones).
- **Through the repeater** (`pig16chainq1b`): the Mini's quick sender (`-D PIG_N=160
  -D PIG_PACKETS=3`, lowest step) -> repeater -> K6 on 145.750 decoded 3/3 with either filter
  (and the Pluto beside it 3/3): the narrow filter takes the relayed deviation cleanly.
- **PIGAFSK2 at 300 baud fails on strong signals**: its syncs match (63-64 of 64 bits) and the
  packets still fail, with or without the `afs hb` lines (`afsw2d`, `afsw3`). A 2.8 s packet is
  four times as long as a 1200 baud one, so something periodic in the receiver slips its bit
  clock (afsoft samples on the busy loop; pig16rx follows TIM6 through pauses). Not fixed.
- In every pig16 run the first try of a send is a failed sync before the first packet: harmless.

**The final cut (Jeff, 2026-12-17): quick 16-FSK with the 12.5 kHz filter.** `pig16tx.c` and
`pig16rx.c` default to `PIG_N=160` now, and the K6's library slot 22 holds that receiver.
