# HD Radio (NRSC-5): looked at, out of scope

*2026-12-01. Status: parked by the operator. No code, no bench run. Kept as a record that we
looked at the idea and why it doesn't fit blowfang.*

## The question

FM stations that carry HD Radio (NRSC-5 hybrid IBOC) send OFDM sidebands beside the analog carrier.
Is there anything useful in them, and can any of our radios, or the Pluto, decode it? We reviewed
two projects: [nrsc5](https://github.com/theori-io/nrsc5), an open receiver, and
[hdfm](https://github.com/KYDronePilot/hdfm), a GUI.

## Verdict

- **The BK radios (K6, UV-21) and their broadcast chips can't do it.** They miss on bandwidth,
  signal path and memory, each by an order of magnitude (table below).
- **The Pluto could.** nrsc5 takes complex IQ at 744,187.5 samples/s, and the Pluto (an ad9364,
  receiving from 70 MHz) can supply it. That is host-side SDR work, not radio firmware, so it falls
  outside blowfang. If it comes back, it belongs on the earshot side.
- **hdfm brings nothing.** It is "All Rights Reserved" pay-source software: a Rust GUI that runs
  the nrsc5 binary. The public repository holds a README and no source.

## What nrsc5 decodes

From its public header (`include/nrsc5.h`) and `src/pids.c`, checked 2026-12-01:

| Service | Use | Where it works |
| --- | --- | --- |
| Station ID (country, FCC facility ID), name, slogan, message | ties a signal to its public FCC record | every HD station |
| Transmitter latitude, longitude, altitude | known-position beacons | most stations |
| Frequency offset of the OFDM signal (exciters are GPS-locked) | a frequency reference at 88-108 MHz | every HD station |
| Leap seconds, local UTC offset and DST | part of a time source | every HD station |
| Absolute frame number (ALFN, GPS-locked 1.486 s frames) | GPS-grade time | nrsc5 doesn't parse it; it skips SIS message 3 and reads the reference-subcarrier control bits only during sync |
| Song metadata (ID3), album art and logos (LOT files) | low value | most stations |
| HERE traffic map tiles and weather radar image, with map corners | offline weather radar | iHeart-operated stations only |
| Emergency alerts (text, CAP-style categories, SAME/FIPS/ZIP locations) | like NOAA SAME | only when a station sends one |
| Other data ports | raw bytes; car-navigation traffic is marked restricted | varies |

## Why the BK radios can't

| Need | K6 / UV-21 (BK4819 family) | RDA5807-class FM chip |
| --- | --- | --- |
| Coherent complex IQ at 744,187.5 samples/s, carrier +-198.4 kHz | no IQ output; channel filters sized for 12.5/25 kHz channels | no IQ output; demodulated audio, RSSI and RDS only |
| At least one whole primary sideband: 69 kHz wide, 129.4-198.4 kHz off the carrier, 191 subcarriers at 363.4 Hz | a 25 kHz filter sees about a third of one sideband, and each codeword is spread over all 10 partitions | the sidebands come out of the FM detector as noise above the 15 kHz audio |
| Phase-coherent QPSK on every subcarrier | FM and AM detectors destroy the phase; USB mode is linear but about 3 kHz wide (8 of 191 subcarriers) | FM detector only |
| Signal level | digital carriers at 1-10 % of the analog power (-20 to -10 dBc), next to a strong carrier | same |
| Memory and compute: a 2048-point FFT 344.5 times a second, rate-2/5 Viterbi over 365,440 coded bits per 1.486 s frame (about 365 KB as 8-bit soft bits) | the K6 has 16 KB of RAM on a Cortex-M0-class MCU | no user DSP |

The Si4732 in the RT-950 has no HD Radio either; HD needs dedicated, licensed HD Radio receiver
chips.

## If it ever comes back

A receive-only Pluto test was sketched, then parked:

1. Survey 88-108 MHz for the HD shoulders 129-198 kHz either side of each carrier (PSD only).
2. Capture 30 s of an HD station at 2,976,750 samples/s (above the AD9361's 2.083 MS/s FIR
   limit) and decimate by 4 to 744,187.5.
3. Decode with `nrsc5 -r FILE --iq-input-format cs16`.

The current `tools/pluto_bench.py` capture decimates to 240 kS/s through a 200 kHz filter, which is
too narrow for this. The first unknown is reception: does any HD station reach the bench at all?
Real decodes are site-specific broadcast content and stay out of Git
([site-specific.md](site-specific.md)).

## Licences

- nrsc5: GPL-3.0-or-later. It also bundles a GPL-3 Viterbi decoder, Phil Karn's Reed-Solomon
  code (GPL), and FAAD2 with a patch (GPL-2+). Run it as a separate program; take facts only into
  blowfang's MIT code. A GPL-3 project such as earshot could link libnrsc5.
- hdfm: proprietary pay-source, with redistribution of its source forbidden. Nothing to use.

Related: [k6-fm-chip.md](k6-fm-chip.md) (the K6's RDA5807M and its RDS clock),
[k6-chirp.md](k6-chirp.md) (another parked modem study).
