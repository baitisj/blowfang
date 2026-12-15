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
