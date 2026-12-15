# UV-5R Mini 13 cm TV: what we learned, and where it could go

Notes from the FSTV/DATV prototype (2026-12-13 to 2026-12-14). They gather what the bench taught us and what the next steps could be.
The step-by-step plan and every run's numbers are in [uv5rmini-fstv-plan.md](uv5rmini-fstv-plan.md).
Results tied to the bench's place and antennas are tagged `SITE-SPECIFIC` ([site-specific.md](site-specific.md)).

## Where it ended

| What | Start | End | Where |
|---|---|---|---|
| Analog FSTV, grey card | 1 fps, noise (tap read forwards) | 11 fps at 120 MHz, card corr 0.97 | `fstv.c` `VID_MODE=2`, PRs 493-508 |
| Analog FSTV, color (I/Q line-sequential) | none | 10.5-11 fps, RGB corr 0.92-0.97 | `VID_COLOR=1`, PR 505, `say_q` PR 518 |
| DATV (OFDM + Golay + DXT1), strips | no decode (link budget) | 7.9 fps (strips / 30), CRC 98% of found packets | `datv.c`, PRs 505-518 |
| DATV, whole frames (tear-free) | heavy tearing (strips from ~4 pictures) | 7.0 whole frames a second | `DATV_FRAME_BUF` + `DATV_FRAME_SPREAD`, PRs 518-519 |
| DATV picture quality | 24.6 dB vs card | 32.4 dB vs card, bit-exact to the encoder | Pluto LS DXT1 encoder, PR 513 |
| Armed hands-on tests | ad hoc per module | one paradigm (UP or DTMF 1) for DATV and analog | `arm_mini.h`, PRs 509, 520 |

`SITE-SPECIFIC`: with the Pluto's own short 2.4 GHz antenna (much better than the 2 m / 70 cm HT antenna it had on), DATV frames kept updating out to about 17 ft from the bench at Pluto gain 0, amp 0.9.

## Hardware facts that cost a day to learn

- **The 13 cm tap writes each burst backwards in time.** Forward sample 0 sits at `w[nw - 1]`; read it forwards and the picture is mirrored, with a ramp across each line that looks like an AGC. Reverse and conjugate (`fv_reverse`) or index from the end.
- **The tap is complex I/Q at 6.000 MS/s.** The low 16 bits are I and the high 16 bits are Q. With the LO 1.5 MHz under the carrier, the carrier lands at +1.5 MHz; the zero-IF image is only ~3 dB down within ±1.5 MHz.
- **The tap is a DMA that fills in real time from its kick** (about +30 Q8 Timer 2 ticks of latency, 2 Q8 ticks a word). A demodulator can work behind it (`DATV_STREAM`, `DV_NEED`), waiting on Timer 2 for the samples it needs.
- **Anything on the LCD's SPI1 lines during the tap ruins the tap**: by DMA or by the CPU, at any rate tried. Run z1a: LCD idle 100% found / 99% clean; SPI by DMA 21% / 0%; SPI by CPU 18% / 0%. The tap's length doesn't change, so this is RF coupling into the 2.4 GHz front end, not a bus fight.
- **`A->keys()` during the tap ruins it too** (CRC fell to 82% when one burst in four scanned). `A->poll()` is clean.
- **Rule:** never touch the panel or scan keys while the tap runs, in any 13 cm module. Draw and scan in the gaps (`dv_tap_done`, the flywheel's idle wait).
- **Never run two DMAs at once beside the tap** (run e7a: LCD DMA kicked beside the tap: CRC 81%, 2.1 fps).
- **CPU clock:** `mod/cpu_clk.h` (48/96/120 MHz) keeps the 13 cm radio alive. Any `clk_early_init` (incl. `hs_clk`, FM init) deafens it until a reset. Run a reset module (`hang.m5u`) after every 120 MHz job.
- **`A->say` holds the caller ~1 ms a character** at 9,600 baud. `A->say_q` (level 5+) sends up to 206 characters by DMA. Use it in any loop that's timed.
- **`JL_FFT`:** 512 points ~147 µs, 256 points ~42 µs. Halving to 3 MS/s with a 7-tap half-band before a 256-point FFT costs ~1 dB at the band edge and saves ~1 ms a packet. The FFT block stalls the CPU, so running it beside the equalizer gained nothing.
- **pi32v2 at -O2** runs ~1.5-2 cycles an instruction, with heavy stack spills in loops that have many live values. Instruction count matters more than loads. The equalizer's hard-decision loop is ~30 instructions a subcarrier, of which the coded-bit scatter (read-modify-write) is ~6.
- **RAM is the wall:** with `DATV_FRAME_BUF` and `DATV_FRAME_SPREAD`, statics are ~29 KB and ~44 KB of arena is left for the burst (a 3-period flywheel grab needs 8,576 words = 34 KB).

## How the DATV receiver spends its time

The Pluto sends 744 packets a second. Each packet is 14 OFDM symbols = 8,064 tap words = 1.344 ms and carries one 4-line DXT1 strip; a frame is 30 strips (40.32 ms).
The Mini's flywheel grabs whole packet periods: L periods a burst gives about 4.0 / 4.8 / 6.1 / 8.3 fps at L = 6 / 5 / 4 / 3.

Per packet at 120 MHz (run h7a), 3.8 ms in all:

| Stage | Time |
|---|---|
| STF search | 0.35 ms |
| FFTs (13 × copy + half-band + 42 µs `JL_FFT`) | 1.5 ms |
| Equalizer (of which LTF and channel estimate 0.44 ms) | 1.8 ms |
| Golay + CRC | 0.17 ms |

L = 3 (4.03 ms) holds; L = 2 (2.69 ms) would need ~1.3 ms less, which the equalizer can't give (~0.2 ms left there).

What moved the frame rate, in order of size:

- Streaming demod behind the tap.
- 256-point FFT after a half-band.
- `say_q` instead of `say`.
- The key scan moved into the flywheel's idle wait.
- STF search that stops at a strong plateau.
- AFC with de-rotation skipped.
- The Chase-2 adapt (no soft bits when the link is clean).

Anything that pushes a burst past 3 periods costs far more than its own time. With the whole-frame buffer, slipping to 4 periods scatters the strips a frame still needs, and the wait for them grows (run s1c: 6.0-6.5 frames a second; s2a, one strip a burst: 7.0).

## Bench and process lessons

- **Times to Jeff come only from runner stamps** (`ARMED`, `GO`, `start`, `end` lines), never estimates.
- **Armed tests:** the runner's `arm` step reads the module's `ARM` lines over the cable. If the cable is pulled before the go, the runner never sees the go: either keep the cable in, or use the cue (`cue=1` and a `pluto cue` step, [armed-tests.md](armed-tests.md)). A Pluto-only job can start the sends by hand once the module is receiving.
- **The inbox runs jobs in id order, not submit order.** Each id is single-use, so re-arming needs a new id.
- **A runner cancel used to leave the module running on the radio,** and the next job's first module step then found no system image answering. Since PR 519, the job sends the Mini's `stop` at its end. Before that, use a reset job with a `stop` step.
- **A module step's timeout must be at least its seconds + 30.** One background Mini module per job, and no Mini step may follow it.
- **The runner self-updates to `main` only when idle.** A job that needs new runner code waits until `runner_commit` includes the merge.
- **Pluto `--video` used to send ~26% dead air** (the next picture was made in line with the writes). `FSTV_AHEAD` (a worker thread) fixed that. A slow Pluto looks like a receiver bug.
- **Pluto `--check` and AM:** the AD9363's RX DC tracking kills a carrier at the LO, so the check listens 500 kHz off (`FSTV_CHECK_IF`).
- **The `fps` field counts CRC-clean strips / 30, duplicates included.** Whole frames shown are `frm` (per 2 s). Don't lower the flywheel's todo threshold to raise `fps`: it inflates the number, not the refresh.
- **Range settings:** Pluto `--gain 0 --amp 0.9` (+4.7 dB over amp 0.5, no clipping); DATV clip at 2 × RMS (+3.9 dB average at the same peak). The analog receiver register sweeps (PGA, IF, MDM_24) found nothing better than the defaults.
- **Part 97.113(a)(4):** no music on the air, so the cartoons went out silent.

## Ideas that would push the project forward

### Picture and frame rate

- **Changed-strip updates (delta frames).** Most cartoon frames change only some strips. The Pluto could send only changed strips, tagging each with the frame it belongs to. The Mini then keeps a whole, consistent picture at 7-8 updates a second even when a full refresh would take longer.
- **A strip order that suits the flywheel.** At L = 3 and 30 strips a frame (a multiple of 3), the Mini sees strips 0, 3, 6, … and must slip a period to reach the rest. A co-prime frame (31 packets, e.g. a pilot or ID packet) or a 3-interleaved strip order would let L = 3 sweep all 30 strips in 30 bursts with no tail.
- **A fast header.** `strip_y` and `frame_id` are spread over the whole Golay block, so the Mini must demodulate a packet to learn it didn't need it. A short BPSK header symbol, or pilot-sign coding, could let it skip unneeded packets after ~0.3 ms, trading wasted demods for more useful bursts.
- **Partial frames by row confidence.** Draw a strip from the next frame when the current one has been stuck for N ms, with a one-pixel marker, instead of waiting for all 24 strips.

### Range

- **A BPSK "DX" mode and repetition:** half the rate, +3 dB; the same strip sent twice in a frame for a soft combine.
- **Coherent integration on the analog side** (several fields averaged by line) for still pictures past the DATV edge.
- **Antenna and polarization map** at the bench, with the Mini lying on its side (vs standing it gave z 400-790 vs 300-600). This is `SITE-SPECIFIC`, but it tells us the Mini's pattern.

### New uses of the same pieces

- **2 m "digital SSTV" through the Mini's FM-chip I/Q** (601.6 kS/s complex, loadable channel filter with ~8-9 dB sensitivity gain at ~14-18 kHz). A ~20 kHz OFDM variant of the DATV packet would carry an estimated 20-40 kbps, a picture every 2-4 s. It would run on the standing 145.750 channel, after checking Part 97's 2 m data limits (19.6 kbaud, 20 kHz).
- **70 cm digital stills** on any of our radios through plain FSK at 2,400 bps (BK4829's limit): one DXT1 picture in ~25-30 s, error-corrected, as a K6/Mini module pair.
- **A 13 cm data link:** the DATV packet (256 payload bytes, CRC, Golay; 744 packets a second, ~1.5 Mbps on air, of which the Mini decodes ~240 a second, ~0.5 Mbps) is a general-purpose fast downlink. File or firmware-module delivery to the Mini over the air, Ragtime/keyboard chat pages, or SURF screenshots pushed from the Pluto.
- **Sound with the picture:** a sotto 1,200 bps speech stream (not music) fits one 256-byte packet every ~1.7 s. That's well under 1% of the DATV capacity, and it gives "TV with sound" legally.
- **Mini-to-Mini video:** the 13 cm thread found the I/Q receive side. If the Bluetooth radio's test-mode TX can be driven with arbitrary I/Q, two Minis could exchange DXT1 pictures with no Pluto. That's the demo that makes it a radio, not a bench rig.
- **A 13 cm SURF "TV finder":** the band scope already exists. Add an "OFDM present" detector (STF correlation) so the Mini can find and lock a DATV signal on its own.

### Bench and tools

- **Arm with automatic cue:** `arm.h` could notice the cable going away while armed (`A->poll` says so) and switch itself to the Morse cue, so a cable-out go always reaches the runner.
- **A runner step that starts a background Pluto send on the go** (rather than the next step), to cut the ~1-2 s between the go and the first picture.
- **Keep the host sweep harness in the repo** (`datv_host.c` with random packets, CFO, timing and noise) as a CI sensitivity check, so a speedup that costs dB is caught before the bench.

---

## Additional DSP lessons & project translations (Neon)

### DSP & firmware lessons worth preserving

- **Design around exact integer ratios from day one.** Three exact ratios removed almost every division and NCO multiply from the receiver:
  - `6.000 MS/s / 46,875 Hz (T2) = 128` tap words/tick (`8,064 / 128 = 63.000` ticks/packet) gave the flywheel zero fractional-tick drift.
  - `LO = carrier - 1.500 MHz = fs/4` landed the signal on exact bin `+128` and the image on `384`, turning baseband downconversion and `DV_DEC2` half-band mixing into `{+1, -j, -1, +j}` sign/swap arithmetic.
  - `DV_IL_MUL = 97 = 8 × 12 + 1` (`97⁻¹ mod 4,224 = 3,745`) eliminated 4,200 software integer divisions/packet on `pi32v2`.
- **Chase-2 on Extended Golay `(24, 12)` (`d_min = 8`) must check weight-3 hard decodes, not just `dec < 0`.** A 5-bit error sits at Hamming distance 3 from a neighboring codeword and silently miscorrects under hard decoding. Triggering `p = 4` Chase-2 on *both* `dec < 0` (4-bit) and `popcnt(cw ^ w24) >= 3` (5-bit) moved the host cliff (`noise = 34`) from `4/20` (hard) → `15/20` (4-bit-only Chase-2) → `20/20` (100%).
- **Matched-filter LLRs come for free.** Equalizing via `Y · conj(H) · conj(CPE)` (instead of dividing by `|H|²`) naturally weights each bit's magnitude by `|H|²`, which is the exact optimal soft reliability for Chase-2—faded subcarriers automatically sort to the bottom and get flipped first.
- **De-ramped 5-bin LTF smoothing buys `+2.2 dB` free SNR.** Estimating timing phase slope from adjacent-bin LTF correlation, de-ramping `H`, averaging 5 bins (`* 6554 >> 15`), and re-ramping removes most of the 1-bin LTF noise penalty with zero extra TX overhead.
- **Zero-penalty analog color via `Q = 0` sync/porch.** Keeping `Q = 0` during sync and back porch preserved exact carrier phase recovery on saturated left-edge bars while keeping `|I + jQ| <= 0.78 < 1.00` (0 dB peak RF penalty).
- **Freestanding `pi32v2-clang` hygiene.** Avoid `__builtin_ctz`/`clz` (may emit missing `__ctzsi2`), `int64_t`/`uint64_t` (`pi32_lint.py`), and signed left shifts of negative values. Treat `mod/cpu_clk.h` (`48/96/120 MHz`) as the canonical clock-up path; the `VID_CLKD=1/2` divider shortcut ended in identical PLL registers.
- **"Quiet-tap / noisy-gap" as a universal 13 cm rule.** Because both SPI1 and `A->keys()` couple into the 2.4 GHz front end (`run z1a`, `h4a`), any future high-sensitivity 13 cm module should structure its main loop as a strict peripheral-silent tap followed by an inter-tap UI/key/`say_q` burst. Worth a 2-line follow-up test: gating the backlight PWM (`PB7`) off only during the `1.4 ms` tap (`~30%` duty at 240 Hz, invisible to the eye) to see if switching noise is costing extra dB on the 13 cm noise floor.

### Creative translations to push Blowfang forward

- **13 cm / 2.4 GHz 60 fps real-time waterfall & signal classifier.** At `42 µs` per 256-pt `JL_FFT` and `85 µs` per 512-word tap, the Mini can run **>1,000 live 6 MHz FFT sweeps/s**—sweeping the entire `2400–2485 MHz` ISM/13 cm band in `< 15 ms`. Pairing `cpu_clk.h`, `hw_fft.h`, and quiet-tap ping-pong SPI1 DMA turns a $20 HT into a pocket persistence spectrum analyzer spotting Wi-Fi beacons, BLE FHSS hops, FPV video, microwave ovens, and 13 cm ham activity.
- **Zero-TX passive 2.4 GHz micro-Doppler / motion radar.** Using coherent 6 MS/s I/Q and `42 µs` hardware FFTs against a nearby 2.4 GHz CW beacon or Wi-Fi carrier (`λ = 12.5 cm`, `1 m/s ≈ 16 Hz` Doppler), the Mini can render a live Doppler-velocity waterfall of moving objects—strictly receive-only, zero Part 97 TX constraints.
- **Wireless 13 cm "Air-Drop" OTA `.m5u` module loader & shack-to-handheld kiosk.** At `~60 KB/s` (`~0.5 Mbps`) CRC+Chase-2 verified downlink, a tiny `~8 KB` resident fountain-coded (XOR carousel) receiver could beam and launch a 30 KB `.m5u` RAM module over the air in `< 0.6 s` with no K1 cable—or push live APRS/Winlink map tiles, satellite pass footprints, and POTA spot pages from a shack gateway to handhelds around Field Day camp.
- **Lossless `hamFLAC` digital voice + video + telemetry on 13 cm.** The decoded `~500 kbps` payload is 6× what `baitisj/hamflac` needs for 16-bit lossless speech (`~58–85 kbps`, legal non-music amateur voice under Part 97) and 15× IMA-ADPCM (`32 kbps`). Interleaving 1 audio packet every ~6 video strips delivers studio-grade speech alongside 5–6 fps tear-free color video in the same 2.25 MHz channel.
- **16-QAM close-in turbo & dual-strip packets (`10–14 fps` digital color).** At gain 0, `e9a`/`h7a` runs 98.6% CRC-clean with adaptive Chase-2 idle, leaving headroom for either **2 strips per 26-symbol QPSK packet** (amortizing STF + LTF + flywheel wait for `~10–11 fps` at the same SNR) or **16-QAM** (2 strips in the exact same 14 symbols → `~14 fps` close-in). Paired with a 1-symbol BPSK header, Pluto could run adaptive modulation (ACM) so close Minis get 12+ fps while distant Minis decode the QPSK/BPSK base layer.
- **Standalone VHF/UHF `JL_FFT` weak-signal & space-image modes.** `JL_FFT` (`mod/hw_fft.h`) is completely independent of the 13 cm radio. Feeding it from the Mini's audio ADC or 2 m FM-chip I/Q tap (`601.6 kS/s`) unlocks on-radio **FT8 / JS8Call / WSPR waterfall + decoding**, **VHF/UHF pseudo-Doppler DF** (narrowband bin phase tracking), and **ISS SSTV / NOAA APT** image reception using the exact same `cpu_clk.h` + ping-pong SPI1 DMA display pipeline.

