# UV-5R Mini: the AC695N's FM broadcast receiver as a second receiver

The Mini's MCU, a JieLi AC695N, has its own FM broadcast receiver. The stock firmware uses it for
the FM radio function. From 2026-12-09 to 12-10 we drove it from RAM modules (no flash) to see
how far it could go past broadcast FM. It turned out to be a useful second receiver for 2 m, and
for 1.25 m through a harmonic. On 12-11 a register sweep from Gemini's plan
([uv5rmini-fm-iq-plan.md](uv5rmini-fm-iq-plan.md), PR #465) found that it also gives **complex
baseband I/Q at about 600 kS/s**, so it is a small SDR, not only an FM receiver. It runs beside the BK4829 (SURF keeps scanning 70 cm while it listens)
and beside Bluetooth (its audio plays in a headset). This page sums up what works, how to use
it, and what we tried that did not work.

Everything here was measured on one radio (board `5RMINI NRFB`, firmware V0.05, our image 9) with
the Pluto as the signal source on the bench's standing channels: 145.750 MHz, and 223.440 MHz
for 1.25 m. Bench job ids are given so the runs can be found on the `claude/bench-jobs` branch.

## Use it

- `radios/uv5rmini/mod/fm_rx.h` (MIT) is the library:
  - `fmrx_init(api)` sets the clock tree, runs JieLi's configuration and VCO bank scan (about 3 s), and loads our n5 channel filter.
  - `fmrx_tune(khz)` tunes in about 250 us.
  - `fmrx_pw()` reads the power estimate.
  - `fmrx_reach(khz)` tells where a frequency can be heard: direct, or 1.25 m by the 3rd harmonic.
  - `fmrx_end()` resets the radio by its watchdog. The FM clock tree stays changed until a reset, so a module that uses the receiver ends this way.
- The library links JieLi's Apache-2.0 objects from `cpu.a`: `clock`, `efuse`, `p33`, `fm_rf`, `fm_init`, `fm_scan` and `fm_inside_api` (see `mod/NOTICE`).
- `mod/fmprobe.c` is the probe that found all of this. Its modes 1 to 18 are documented in the file (17: the register corners and the I/Q stream, with `FP_R1_ONLYIQ` / `FP_R1_IQSWEEP`; 18: the envelope, built, not yet run).
- `mod/surf.c -D SURF_FM=1` puts the second receiver in SURF:
  - FM ZOOM (key 6) is an 81-bin fast sweep. Keys 1 and 3 change the span between +-100 kHz, +-500 kHz and +-2 MHz, at about 12 sweeps a second.
  - A dual watch on 145.750.
  - `-D SURF_GO=1` sends an FSK "go" packet for cable-out tests.
- `mod/hsfm.c` plays the FM receiver in a Bluetooth headset. Details are below.
- `tools/bench_mini_fm.py` reads the runs' lines: audio captures to WAV, sample grabs, ADC dumps, channel-filter ladders and hsfm summaries.

## What the receiver is

| | | Evidence |
| --- | --- | --- |
| Registers | FM block at 0x1F1700:<br>CON +0x00<br>BASE +0x04 (DMA buffer)<br>ADC_CON +0x08<br>ADC_CON1 +0x0C<br>HF_CON0 +0x10<br>HF_CON1 +0x14<br>HF_CRAM +0x18<br>HF_CRAM2 +0x1C<br>HF_DRAM +0x20 (write-only)<br>LF_CON +0x24<br>FMRX_CON4 +0x2C<br>FMRX_CON5 +0x30 | JieLi's `fm_*` objects; probes |
| Tuning | VCO = 4 x dy x (f - 2143 kHz) from a 48 MHz reference, which is JieLi's `fm_set_freq` (fs 1, PLL mode 2) with our own divider. The tuner sits within ~30 Hz of the asked frequency; a carrier on the tuning reads 0 +- 10 counts | mini-fmprobe-a, mini-fmfmt-a |
| Divider | dy 8 to 15 give 4 x dy. dy 1, 3, 5 and 7 all act as 7 (x28), and 0, 2, 4 and 6 as 6 (x24). | mini-fmhunt-b |
| VCO | runs from about 3.765 GHz to about 4.50 GHz. Forced capacitor banks lock above JieLi's own table (to ~4.49 GHz), and banks run high number = low frequency, in families that are not monotonic. Nothing runs below ~3.765 GHz. | mini-fmbank-a, mini-fmlock-a, mini-fmcal-a |
| Coverage | **about 65 to 189 MHz** directly. With the window comparator on (below), every one of the 128 banks locks somewhere and together they cover **3.77 to 4.61 GHz with no gap**, about 65 to 194 MHz. **Reception confirmed at the top:** 145.740 tuned with dy 8 puts the VCO at 4.595 GHz, and on bank 0 (or bank 1, comparator reading 1) the Pluto carrier comes in at +10.1 kHz with 47-55 dB to spare, the same as dy 7 at 4.02 GHz (mini-fmhivco-7, -b0, -b1). A comparator reading of 1 or 2 is a tuning-voltage warning, not loss of lock. | as above |
| 1.25 m | **heard on the LO's 3rd harmonic.** Tune 77.337 MHz: the LO is 75.194 and 3 LO - IF = 223.440. The Pluto at gain -30 gives +13.3 dB on/off at centre and +7.5 dB at +-5 kHz. RF tuning steps are 3 times the tuning steps. | mini-fmharm-a |
| The BK4829's band beside it | Tuning the BK4829 to a VHF frequency raises what the FM receiver gets on VHF: on 2 m (145.740) the power meter reads -32 with the BK4829 on 145.750 or 223.440 against -39 on 440.850, and on 223.440 (3rd harmonic) the carrier stands 51 dB clear against 37. Keep the BK4829 on VHF while the FM receiver listens on VHF. | mini-fmw26-a, mini-fmrange3-b |
| Output | **an FM discriminator by default.** 601.6 kS/s real, about 337 counts a kHz; the mean is the carrier's offset, with a range of about +-97 kHz. Two halves of 512 32-bit words at BASE, and HF_CON1 bit 5 names the half being written (about 1,175 halves a second). | mini-fmfmt-a (Pluto CW at offsets) |
| I/Q output | **HF_CON1 bit 1 adds complex baseband I/Q.** Interleaved I, Q as signed 32-bit words, 512 pairs a half: the buffer then holds the I/Q of both halves (2,048 words) followed by the discriminator's (1,024 words), and the halves still switch 1,175 times a second. A carrier above the tuning turns positive; the turn per sample matches the offset at ~601.6 kS/s within 2-3 % from -20 to +20 kHz (the tuning slope says ~614 kS/s, not yet explained). Pluto CW at gain -30 reads a magnitude of ~150-200. Coherence across samples, 8-pair blocks and halves 0.98-1.00. Bit 2 gives a noisier I/Q; bit 3 stops the stream; bit 4 does nothing seen. | mini-fmcorner-a, mini-fmcorner-b, mini-fmiqsweep-a |
| DMA length | HF_CON1 bits 15-8 are the length of a half in 16-word units: JieLi's `0x2000` is length 0x20 = 512 words, not an interrupt enable. 0x21-0x30 gave 528-768 words a half, with the half rate falling to match. 0x00 means 4,096 a half and ran past our buffer, as did 0xA0, and the module hung. **Clearing HF_CON1 bit 0 does not stop the DMA**, so read a picture of the buffer within a half, not over a slow cable dump. | mini-fmcorner-a, mini-fmcorner-b |
| IF modes and 752 kS/s | All three of JieLi's IF modes give the same clean I/Q: fs 1 (2143 kHz), fs 2 (1875 kHz) and fs 0 (1500 kHz), a carrier found at +-10 kHz with ~42 dB to spare. **ADC_CON bits 3-2 = 00 gives 752 kS/s I/Q (1.25 x) at the same 2143 kHz IF**: a 25 kHz LO step moved the carrier 25 kHz, the strong window is about +-75 kHz around 2143 (the channel filter), and the halves come 293 times in 200 ms instead of 234. | mini-fmrange4-a |
| Window comparator | WLA30 bits 6-5 work once WLA24 bits 25 and 19 are set (JieLi's bank scan sets them on entry and clears them on exit, which is why they always read 0 before): 0 = locked, 2 = the target is below the bank's window, 1 = above. JieLi's table stops at 4.265 GHz because `vco_trim_freq` sets vco_max = vco_min + 500. Banks come in families of 16, each locking a 10-30 MHz window. VCO1 LDO trim 3 raises the top only ~10 MHz; PLL mode 1 or 2 changes nothing. | mini-fmrange1-a |
| Audio | means of 64 words give 9.4 kS/s. The Pluto's 800 Hz MCW ID read 802 Hz at 48 dB tone/noise, and "AG7EW" was readable. 223.440 through the harmonic gave a 1 kHz tone at 35.7 dB. | mini-fmaud-a, mini-fmaud-b, mini-fmaud223-a |
| Sensitivity, stock filter | the power estimate rises about 1 dB per dB from Pluto gain -50 up (floor -58.1, sd 0.8): -60 +0.6, -45 +6.5, -30 +21 | mini-fmladder-a |
| Channel filter | HF_CRAM takes 16 words, which are taps 0 to 31 two to a word; the hardware mirrors them into a 64-tap symmetric FIR. JieLi's `cs75` has its -3 dB point at 78 kHz. **Our n5** (remez, pass 5 kHz / stop 24 kHz) gives about **8-9 dB more sensitivity** on narrow FM: the 1 kHz tone at Pluto -51 reads -30.3 dB on the stock filter, -15.6 on n8 and -12.1 on n5. The n5 filter's -3 dB is about 14 kHz. | mini-fmcf-a, mini-fmcf-b |
| Filter-only retune | a bandpass (cos-shifted n5 taps, `mod/fmprobe_bp.h`, 41 of them from 0 to 100 kHz) loaded in 150 us moves the passband without touching the PLL. 40-55 kHz off works, 60 is weaker, and 75 is lost (the discriminator's limit). A 41-point sweep takes 15 ms this way, against 18 ms by retuning the PLL (250 us a step). | mini-fmmeter-a |
| Power meter | ADC_CON bits 31-24 **run freely** while bit 4 stays set. A read takes ~5 us, the value changes every 40-65 us, and it settles 1-2 ms after a tune; it is roughly 1 dB a step. The spread of the discriminator is a quieting meter: CW ~200, a tone ~600, noise 4,000-5,800. | mini-fmmeter-a |
| ADC_CON bits | 1 clear: signal lost. Bits 3-2 select the digital IF to go with the LO (JieLi's `fm_set_freq`: fs 1 = 01, 2143 kHz, the default; fs 2 = 11, 1875 kHz; fs 0 = 10, 1500 kHz, with CLK_CON1 bits 23-22). 00 made the output rate x1.25 (~752 kS/s), still a discriminator; setting bit 3 alone moved the IF 268 kHz off the tuned LO, which threw the carrier out of the channel (the "scrambled" stream of run mini-fmadc-b). 4: the estimator runs. Bits 31-16 (estimates) and 15-8 (live status) ignore writes. | mini-fmadc-a, mini-fmadc-b; `fm_rf.c.o` (PR #465) |
| Interrupt | IRQ 43 (JieLi's `IRQ_FMRX_IDX`). HF_CON1 bit 7 = a half is full, bit 6 clears it. Each interrupt took exactly one half, with no spurious ones in 350,268. | mini-hsfm-b, mini-hsfm-c, mini-hsfm-d |
| The radio's own spurs | the 24 MHz crystal's harmonics: 120 (5th) and 168 (7th) MHz, and 144.000 MHz (6th) in FM ZOOM's +-2 MHz span at +24-29 | mini-fmprobe-a, mini-surffm-a |
| Broadcast markers <!-- SITE-SPECIFIC --> | local stations 88.1, 93.7, 95.8 (strongest, pw -20 against a floor of about -60) and 107.7 MHz served as markers for the bank map | mini-fmprobe-a, mini-fmbank-a |

## SURF with a second receiver

`-D SURF_FM=1` (built `--level 3`). The default SURF build is byte-identical without it.

- **Dual watch.** 145.750 is polled every 10 ms while SURF sweeps 70 cm. It flags activity at 13 dB over a tracking floor for 5 reads. In run mini-surffm-a every Pluto burst on 145.750 was marked, peak +20 dB, while SURF kept going on 440.850. Jeff found the bar on its own "not particularly useful", so it should open FM ZOOM and its audio instead.
- **FM ZOOM** (key 6). It centres on SURF's middle if that is reachable, otherwise on the watch channel. Key 2 sets the watch channel. Its bar scale (2 px a dB) differs from SURF's, which uses another receiver, so the two strips' brightness doesn't compare.

## USB and LSB in SURF (`-D SURF_SSB=1`, with SURF_FFT)

Jeff, 2026-12-13: "Right now we have DSB -- so let's remove that and instead add LSB and USB". Key 4
goes FM, USB, LSB, AM, CW on the Mini (`c/common/surf_core.inc`; the other radios keep DSB). The
sideband comes from this receiver's I/Q (`mod/ssb_core.h`, Weaver: host test `mod/host/ssb_host.c`
puts the other sideband ~60 dB down), out through the audio DAC; the BK4829 stays on the middle
for its level, its own audio off.

- **Tuning.** The receiver sits so the sideband's middle (the listening frequency + or - 1.5 kHz)
  is near fs/4 (150.4 kHz): turning the samples by a quarter cycle each is then swaps and signs,
  and the group of 4 summed is a first decimation; a second-order CIC at fs/4 to 8 kHz, then the
  rest of the turn (under 1 kHz) at 8 kHz. SURF's reads within 200 kHz of that tuning come from
  its spectrum, the rest from the BK4829 (its audio is off, so its sweeping is silent).
- **The interrupt.** A poll took about a third of the halves inside SURF (run mini-surfssb-a).
  IRQ 43 does not fire in a plain module, as the CPU's two interrupt gates are shut (run
  mini-surfssb-b: none at all); the module opens them as `mod/ble.c` does (every other interrupt
  switched off, all put back after). One product per input sample in the handler starved SURF's
  loop until the watchdog (runs c, d); the quarter-turn front end takes every half the handler
  sees, ~1,130 a second, with SURF's lines on time (run mini-surfssb-e).
- **Run mini-surfssb-e** (Pluto CW 145.750 -30, the sideband 1 kHz under): USB heard the 1 kHz
  tone (AGC gain x3.5), LSB only noise (gain x25-47).

## Frequency stability for WSPR (`mod/fstab.c`)

The receiver tuned 1 kHz under a Pluto carrier on 145.750 (-30), the offset taken from the phase
of the complex I/Q's lag-1 products summed over 2 s (run mini-13cm-fstab-e, `FX_EARLY` 0): the
carrier read +1094 to +1103 Hz over four minutes from the FM receiver's start, about +9 Hz in the
first minute and then +1.5 Hz a minute (0.01 ppm a minute), 2 s readings scattered ~9 Hz. A WSPR
transmission (110.6 s) on 2 m would drift under 3 Hz once the receiver has run a minute, inside
what WSPR decoders follow; the Mini sat ~100 Hz (0.7 ppm) above the Pluto, a fixed offset to
calibrate out. (Run mini-13cm-fstab-d, a cold start, read +1047 to +1073 Hz over 220 s.)

## FM into a Bluetooth headset (`mod/hsfm.c`)

This is the headset host (`mod/hshost.c`, HFP Audio Gateway) together with `fm_rx.h`:

- **Audio path.** The FM block's interrupt takes each half into a ring. Means of 75 or 76 words give 8,000 samples a second. The DC (the carrier's offset) is removed, then 750 us de-emphasis and the gain. Squelched audio goes into the voice link, which is CVSD at 8 kHz.
- **Squelch.** A noise squelch: the mean step between neighbouring words, because hiss is wide and a carrier's audio is not. Hiss measured 2,000-2,400, a carrier about 95.
- **Voice link.** The voice link opens when the headset asks, or by itself when the squelch opens (`FH_AUTO`, the default).
- **Bench run.** In mini-hsfm-d, hamlet's adapter stood in as the headset and the Pluto sent a gated 1 kHz tone on 145.750:
  - pairing, the service level connection and the voice link all came up with the tuner running;
  - 1,170-1,176 halves a second were taken during the voice link, with nothing dropped;
  - the squelch opened on the signal and stayed shut on hiss;
  - the headset heard the level the radio sent.

What it took to get there:

| Try | Result | Run |
| --- | --- | --- |
| Poll the half flag from the Bluetooth loop | Bluetooth and FM run together, but only ~590 of 1,175 halves a second were caught while the voice link was up, so the audio came out choppy | mini-hsfm-a |
| The power estimate as squelch (10 dB over a floor) | opened on hiss: the floor follows single low readings (-86) while hiss reads -65 to -75 | mini-hsfm-a |
| The FM interrupt, with a line on the cable each second | every half taken except during the lines: a cable line holds interrupts off ~90 ms, which cost ~106 halves a second | mini-hsfm-b |
| A 1,024-sample ring | overflowed: the Bluetooth loop stalled up to 262 ms while the headset connected. The ring is now 4,096. | mini-hsfm-b |
| A hiss reference learnt from the air | stayed shut for a run that started with the Pluto already on. It now starts at, and never decays under, the measured hiss. | mini-hsfm-c |

The stand-in headset's 1 kHz meter (a 1 s Goertzel) reads low on the Pluto's tone. Through this
receiver the tone has measured ~1,002.5-1,002.7 Hz (0.25-0.27 % off), and that falls between the
meter's 1 Hz bins. The heard level matched the radio's own.

## Tried and failed

| Idea | What we did | Result | Run |
| --- | --- | --- | --- |
| Raw I/Q, first search (12-10) | `fmrx_state_debug`'s second DMA stream on HF_CON0, every bit of HF_CON0, LF_CON, FMRX_CON5, FMRX_CON4 and ADC_CON1, and the CON bits | **missed it.** HF_CON0, LF_CON and FMRX_CON5 hold no bits (JieLi's older FM block, dead on this chip); FMRX_CON4 holds 0x13 to no effect; ADC_CON1 changes nothing. CON bit 3 stops the stream, bit 14 (RX/TX select: `fmtx_init` clears it) stops it and hangs the module, bit 10 cuts the RF input, bits 6-7 lower the level ~5 dB. The live register, HF_CON1, was never swept; its bit 1 is the I/Q (found 12-11, above). | mini-fmtap-a, mini-fmbits-a/-b/-c |
| ADC_CON bit 3 as packed I/Q (Gemini's idea) | dumped and FFT'd as interleaved I/Q | not I/Q: bits 3-2 select the IF, and bit 3 alone moved it off the LO (see ADC_CON bits above) | mini-fmadc-b |
| I/Q pictures over the cable | stopped the DMA (HF_CON1 bit 0 clear) and dumped the buffer, 16 words a line | phase jumped every 16 words, which looked like a scrambled block order. The DMA never stopped: each line was read ~0.2 s after the last. Sums taken within a half showed a clean stream. Restoring HF_CON1 after that hung the module once; `fm_hw_init`'s order again does not. | mini-fmcorner-b, mini-fmiqmap-a |
| A slower VCO or another x4 | WLA23 bits 20-23 and 27-29 (PLL mode bits), dy 0 to 7 | no effect from the mode bits; dy below 6 aliases to 6 or 7; the VCO won't run below ~3.765 GHz. The survey's "islands" from 191 to 534 MHz (12-09) were these aliases, not real coverage | mini-fmhunt-b |
| 70 cm (or 6 m) | 440.850 through the LO's 3rd and 5th harmonics, both signs | nothing at the 3rd; at the 5th (5 LO + IF, 89.884) a broad +2 dB over 60 kHz, not a harmonic peak, so inconclusive. 2nd harmonic and 3 LO + IF for 1.25 m: nothing either. Only 3 LO - IF works. | mini-fmwatch-b, mini-fmharm-a, mini-fmharm-b |
| See the receiver's LO from outside ("wacky product mixing") | parked the VCO and looked with the Pluto's 10 Hz-bin `peaks` at LO, 2 LO, 3 LO, f and f + IF | no line anywhere 20 dB over the floor. Blind spot: with the tuner within 30 Hz the LO would sit on the Pluto's own DC spike, so offset the Pluto ~5 kHz next time. | mini-fmpark-a, mini-fmpark-b |
| A PLL lock flag | WLA30 bits 5-6 | read 0 at every VCO, even 3.0 and 5.6 GHz: useless. The discriminator's mean (near 0 on a carrier) is the lock check instead | mini-fmprobe-a, mini-fmlock-a |
| JieLi's LDO trim | its SARADC VBG path, through our `adc_sample` | read 15-26, so every trim level is 0. The receiver works anyway | mini-fmprobe-a |
| Read the filter memory back | HF_DRAM | always reads 0 (write-only), also with HF_CON1 bit 0 clear | mini-fmadc-a |
| APRS bursts on 144.390 | 120 s dwell | flat ~-45, no bursts heard (the stock filter, before n5) | mini-fmwatch-b |
| 70 cm on the 3rd harmonic, coherent I/Q (12-11) | 440.850 (Pluto -30) at 149.807 MHz, PLL locked on bank 58, 16-half coherent search (~73 Hz bins), the BK4829 on 440/145/223, then every WLA19 bit | **nothing** (13-22 dB noise peaks at random offsets). The same search on 223.440 shows the carrier 51 dB clear (37 dB with the BK4829 on 440.850) and moves 3x the tuning step, so the detector works. WLA19 bits 11 and 23 cut the signal; no bit helped | mini-fmrange3-b, mini-fmrange3-c |
| A hidden divider bit (12-11) | every untested bit of WLA23, WLA26 and WLA22 one at a time at 145.740 (Pluto 145.750, +10 kHz, 45 dB); then at 101.839 and at 251.383 with dy 4, both set so a /2 LO or WLA23 bit 11 as dy bit 4 would land on an IC-7100 tone at 52 MHz | no bit moves the carrier. WLA23 bits 1 and 11, WLA22 bit 9 and WLA26 bits 17-18 lose it (bit 11 locks the PLL but kills the signal path); nothing heard at 52 MHz either way. WLA21 (shared with the Bluetooth analog) left alone | mini-fmrange2-b, mini-fm6m-a, mini-fm6m-b |
| HF straight into the IF (12-11) | LO parked at 100 MHz, each IF mode, WLA23 bits 11/14 and WLA24 bit 14 cleared in turn, IC-7100 2 kHz tone on 1.874 MHz USB (1.876 MHz, RF 0) | **no line from the tone.** The one steady line (-18 kHz in the 1875 kHz mode) fits a broadcast station near 99.7 MHz through the parked LO | mini-fmhf-a |
| Gemini's trials 2-3 (12-11) | FMRX_CON4 to 0x01-0x13 while running and before init; CON bits 1+2; CON, ADC_CON1, LF_RES, HF_CRAM2 hold masks; ADC_CON1 at 0, 0x80000000, 0xFFFFFFFF (running and with the converter off); HF_CRAM2 loaded with zeros and JieLi's noise filter; a read of 0x1F1720-0x1F17FF | **no second path.** FMRX_CON4 changes nothing; CON bits 1+2 kill the signal (stream runs on, pw -96); CON holds 0x3CF6 (beyond bits 0, 3, 14); ADC_CON1 holds every bit and all three extremes kill the signal (the default 0x8007F9FE matters even though single bits did nothing); LF_RES and HF_CRAM2 hold nothing and loads change nothing; the page after 0x1F1720 reads all zeros | mini-fmtrial23-a |
| Envelope from the power meter (Gemini's trial 5a, 12-11) | ADC_CON read ~15,800 times a second on a Pluto FM tone at 100-3000 Hz, tuned on the carrier and 16 kHz up n5's skirt; then the Pluto's 1 kHz tone from gain -30 to -75 in 5 dB steps as 200 ms bins | **a level meter, not an AM demodulator.** Bits 31-24 follow the ladder at ~4.5 dB per 5 dB from -30 to -45, compress by -50 and meet the floor (~-61) at about -55. In the captures the strongest line is the Pluto's own ~120 Hz mains ripple; the slope-AM tones come out 5-22 dB over the median, short of a clean tone. The I/Q makes this path moot | mini-fmenv-a |
| WLA_CON26 bits 17-18 and 20-31 (Gemini's trial 5, 12-11) | the four states of bits 18:17 (default 01) against banks 0-127 over 0.8-9.6 GHz targets; nine assumed PFD references with a carrier check; each of bits 20-31 on 145.740 (Pluto 145.750, +10 kHz) | **only the default works.** Bit 17 clear: the comparator reads "above" at every target and the carrier is gone. Bit 18 set: the bank windows move ~25 MHz down (bank 58 4101-4121 instead of 4128-4143) and the carrier is gone. Only the 48 MHz reference locks. Bits 20-31 change nothing (carrier 44-46 dB throughout) | mini-fmw26-a |
| Weak signals on the stock filter | Pluto 146.520 at gain -50 | fell before the sweeps began; the later ladder put the stock filter's useful edge near -45 to -50 (n5 adds 8-9 dB) | mini-fm2m-b, mini-fmladder-a |

## Lessons for modules that use it

- The FM clock tree stays changed after a module returns. End by the watchdog's reset (`fmrx_end`), and expect the runner to log "MODULE HUNG ... the image came back up".
- A background module that ignores the cable's stop keeps running after the runner stops. Wait for the module's own end before a reset job.
- `A->ticks` reads unreliably inside tight loops; time by halves or by `A->ms` instead.
- Size line buffers for the longest line: hangs in the speaker check were a 124-character line in a 120-byte buffer.
- On this receiver, the Pluto's tones come out ~0.25 % high, relative to the Mini's clock.
- Sweep the register the hardware actually uses first (HF_CON1 here), and never sweep a length or address field past the buffer behind it.
- The pi32v2 compiler's int64 spill fault (`pi32_lint.py`) shows up in long-accumulator loops: sum in int32 on scaled words.

## Next

- I/Q: a narrow-FM demodulator of our own, AM and SSB, and a +-300 kHz panorama from the I/Q with the chip's FFT; capture I/Q by the FM interrupt into a ring (the stream never stops); pin the rate (601.6 or ~614 kS/s); the I/Q's dynamic range and how the AGC sets it.
- Gemini's trials 2-3 (FMRX_CON4 values, CON bits 1+2, ADC_CON1 extremes, HF_CRAM2 loads, the page's tail read only) were built (`FP_MODE 17`) but the run hung on the length field before reaching them; with the I/Q found they matter less.
- FM ZOOM audio on key * with this squelch, through the speaker (the audio DAC path, `mod/dacprobe.c`) or the headset (`hsfm`).
- The dual watch reworked to open the zoom and its audio when 145.750 is busy.
- Data from the discriminator: 1200 AFSK APRS, 9600 FSK, POCSAG.
- The LO-sniff rerun with the Pluto offset.
- The 752 kS/s mode in SURF's I/Q panadapter (+-376 kHz a tuning).
- Remaining I/Q tap and envelope/AM trials: [uv5rmini-fm-iq-plan.md](uv5rmini-fm-iq-plan.md).
- Frequency-range expansion trials (`FP_MODE 19`): [uv5rmini-fm-range-plan.md](uv5rmini-fm-range-plan.md).
