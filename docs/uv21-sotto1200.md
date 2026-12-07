# [S12] sotto 1200 receive and decode on the UV-21 Pro

Status (2026-11-28): step 1 of the handoff plan (audit, fit check), the decoder build and its
benchmark are done, on the host and on the radio, with nothing flashed. The firmware integration
(stage B below) waits on one decision of Jeff's: whether the codebook may be written once to the
UV-21's SPI flash.

## Audit

| Part | What the UV-21 Pro has | Source |
|---|---|---|
| Speaker audio | PA11, TMR1 CH4 PWM with DMA: the K6's path, so `sp_pcm_to_pwm` carries over | [uv21-characteristics.md](uv21-characteristics.md), "Other" |
| Audio amplifier enable | PB2 (active high, from the stock image). PB7 is probably the flashlight, not the amp | `radios/uv21/base/hw.h` (then the Rust port's `board/rf.rs`) |
| Packet receive | the BK4829's own FSK modem (REG_58-5F), as the K6 pager uses it; the Rust port's `fd6818b.rs` then had the register names, no sotto packet path yet | `c/common/bk4829.h` (then `fd6818b.rs`) |
| Framing | the K6 pager's 0xA9 voice packets (profile L 64 B or XL 128 B, PN9 whitening, CRC-16/CCITT-FALSE, interleave groups), which `c/k6/sotto_pager.c` parses unchanged | `c/k6/sotto_pager.h` |
| RAM | the 12 KB arena (then `hal::arena`), which SURF (4,000 B) and RAM modules share and never hold at once | `radios/uv21/base/surf.c` |
| SPI flash | 2 MB, blank from 0x14C000 to the end in the dump `uv21-flash-2e`; the firmware's SPI flash driver is READ_ONLY | `radios/uv21/base/nor.c` |

## Fit: why the codebook goes in SPI flash

The K6's sotto 1200 decoder, built for the Cortex-M4 with ATfE clang 22 (`-Oz`, the K6's codec
flags, `ld.lld --gc-sections`):

| Build | Flash |
|---|---|
| codebook in MCU flash (`fx_cb0`-`fx_cb3`, 30,720 B packed) | 44,348 B |
| the same, codebook unpacked (what `FX_ARM_DSP` does on any ARMv7E-M by default) | 83,572 B |
| codebook in SPI flash (`-DFX_CB_SPI`, `radios/uv21/sotto/build.sh`) | **14,749 B** |

Port 21 (0c02e0a) is 26,104 B of the 61,440 B app area, leaving 35,336 B. A lossless repacking of
the codebook was estimated at 24.5 KB (a bit width per coefficient position), 23.7 KB (widths per
group of 32 vectors) and about 19.2 KB at best (order-0 entropy), which still leaves the
MCU-flash build 1 to 6 KB over once the firmware's own glue is added. A RAM module can't hold the
codebook either (12 KB arena). So the plan is the K6's SPI image (`sotto-cb.bin`: 32-byte header
and the 30,720-byte table, CRC 0xd5856ecd), written once into the blank area, with the port
reading it and never writing anywhere else. That one write needs Jeff's OK: it lifts READ_ONLY for
one verified range, and Jeff ruled out SPI writes for sotto on the K6 (2026-11-07).

## Build

`sh radios/uv21/sotto/build.sh` makes `radios/uv21/build/sotto/`:

- `libsotto_uv21.a`, what the port will link: `c/k6/sotto_pager.c -DSP_LR` and the fixed-point
  decoder, with the K6 SPI build's codec flags (bit-exact with the K6), the decoder's pool in the
  firmware's arena (`SP_DEC_POOL`, 3,232 B), synth's arrays in that pool rather than on the stack
  (`FX_SYNTH_STATE`: port 21 has about 2.5 KB of stack spare) and the yield hook (`FX_YIELD_HOOK`);
- `-DFX_NO_ARM_DSP -DFX_WIDE_MUL`, which keeps the K6's packed 20-byte codebook vectors (the
  unpacked ones exist only for the encoder's SMLAD search) and still takes 32 x 32 products whole;
- `sotto_fx_lr.c` at `-Os`. Its `-Oz` build played a different signal from slot 53 of a 70-frame
  message in the emulator, and #309 blamed the compiler. That was wrong: it is Unicorn 2.1.4 with the
  bench's flash-read hook. The same ELF is bit-exact with the hook off, and on Unicorn 2.1.3 either
  way (2026-11-30), so UV-21 CI pins 2.1.3 (`c/fixed/cm4/README.md` warned of 2.1.4);
- `bench.elf` (the library and the K6 bench's stand-in SPI flash) and `size.txt`.

## Benchmark and calibration

`radios/uv21/sotto/bench_uv21.py` runs the bench ELF in the Cortex-M4 emulator
(`c/fixed/cm4/run.py`'s timings), feeding it 0xA9 packets and decoding the message to the end.
The flash model was calibrated on the radio by the RAM module `radios/uv21/mod/wsprobe.c` (job
s12ws1, 13:29Z, port 21 at 120 MHz, no flash). It times the port's own `crc16_xmodem` running from
flash and then from a copy in RAM, using the DWT cycle counter:

| | Flash | RAM |
|---|---|---|
| crc16 over 1,024 B (the same 60 bytes of code) | 86,059 cycles | 135,218 cycles |
| word reads, 4 KB | 5,677 cycles | 4,111 cycles |

FLASH_PSR reads 0x01f3. The model gives that crc loop 103,451 cycles with no wait states and
249,892 at 3 wait states with no prefetch. So the prefetch hides the fetch wait states (code from
SRAM is slower still, being fetched over the system bus), and a data read from flash costs about
1.5 cycles more than one from RAM. The bench's defaults are 0 fetch wait states and 2 per flash
data read.

sotto 1200, 70 frames, profile XL, one packet lost (`bench_uv21.py ... --frames 70 --lose 1`):

| | Calibrated (default) | No prefetch at all (`--ws 3 --data-ws 3`, disproved) |
|---|---|---|
| decode, mean per 20 ms call | 567 k cycles (28.4 MHz) | 1,445 k (72.3 MHz) |
| decode, worst call | 970 k (48.5 MHz) | 2,495 k (124.8 MHz) |
| worst 40 ms slot vs 4.8 M cycles | **40 %** | 103 % |
| longest stretch between yields | 3.1 ms | 8.1 ms |
| per packet (`sp_packet`) | 10-11 k cycles | 21-24 k |
| stack | 1,444 B | |

The RF chip's 8-word FSK FIFO holds 71 ms of air at 1800 baud, so yields every 3 ms leave it
plenty of room. The SPI reads of the codebook (three 20-byte vectors a slot) aren't modelled; at
SPI1's speed they are tens of microseconds a slot.

`tests/test_uv21_sotto.py` (UV-21 CI) checks that the M4's PCM equals the K6's x86 build
(`c/k6/pager_host_lr`) sample for sample (XL and L, with and without a lost packet), and checks
the 40 % budget, the yield gap, the 16 KB flash budget, and that the build links no codebook and
no SPI write or erase.

## Stage B status (2026-11-28)

- Codebook: in the SPI flash at 0x1F0000 (job s12cb2, `radios/uv21/mod/cbspi.c`), read-back CRC
  de7d1e93 and header verified.
- Receive check: `radios/uv21/mod/sottorx.c` on `radios/uv21/mod/sottorx_core.h` (the K6 pager's
  F/1800 XL setup), staged as job s12rx1 (the Pluto sends a 23-packet sotto 1200 message on
  440.850, CW ID AG7EW); it runs in the background, which the runner allows from PR #310.
- Speaker path: `radios/uv21/mod/pwmtone.c` (TMR1 CH4 on PA11, AF2, 48 kHz carrier, 8 kHz
  samples), to run with someone listening.
- Firmware: `radios/uv21/base/sotto.c` (the Rust port's `sotto.rs` until stage E of the move to C) and `radios/uv21/sotto/uv21_sotto.c`. **Long 0** in SURF
  (or `um s HHHHHHHH SSSS` on the cable) listens for sotto 1200 on the wake's frequency (440.850,
  or where a long MENU moved it) for 30 s, plays the message through TMR1 CH4 PWM with DMA1
  channel 5 as it streams in, and returns to SURF. The console's `so end ... pcm=` is the K6's
  PCM hash, so a bench run can be checked against `c/k6/pager_host_lr` with no one listening.
  Port image 42,144 B of 61,440 (local build). `tests/test_uv21_sottorx.py` runs it in the
  emulated radio: with the codebook it checks it and arms the receiver as specified, without it
  it plays nothing, and neither path writes the SPI flash or a transmit register.

### On air (2026-11-28, Pluto on 440.850, module sottorx, no flash)

| Job | PHY sent / set | Level at the UV-21 | Result |
|---|---|---|---|
| s12rx1 | F/1800 FFSK (the K6's default), Pluto -40 / -55 dB | (not logged) | 0 syncs |
| s12rx2b | F/1800, Pluto -40 / -30 dB | -76.5 / -66 dBm | 0 syncs, REG_0C bit 0 never set |
| s12rx3 | **D/2400** direct 2-FSK (REG_58 0x00E9, REG_72 0x60CB, RX HPF off), Pluto -45 / -55 dB, flat FM, 3 kHz | -81.5 / -91.5 dBm | **41 of 44 packets good, all 0xA9**, 22 of 23 heard each pass (packet 0 missed both times), 1 CRC fail each pass |

So the UV-21 receives the K6 pager's D/2400 rung, not its FFSK, as the RT-950's BK4829 did. Its
FIFO words carry the first byte on air in the low half (the K6's FD6818: the high half), so
`sottorx_core.h` swaps them (SR_SWAP). The port's receiver is built for D/2400; send with
`python -m modem.k6 tx MSG.sot OUT.wav --phy D --baud 2400 --payload XL --codec 1200`.

### First playback on the radio (job s12flash1, 2026-11-28 16:32Z, Jeff's GO)

PR #312's CI image (45804ef, 42,224 B) went on hands-free. Then the port's own receiver (`um s`,
the runner's `uv21.sotto`) listened on 440.850 while the Pluto sent the 23-packet message as D/2400:

    so start hz=440850000 cb=1 store=992 pool=3232
    so pk n=1 r=2 seq=0001 ... so pk n=22 r=1 seq=2016     (21 good, 1 bad CRC, packet 0 unheard)
    so play gain=632 frames=2                              (playback began as the message streamed)
    so end pk=22 good=21 frames=415/455 played=1000 late=0 pcm=30670
    so ret r=000003e8 stk=03ec

`c/k6/pager_host_lr` on the same 21 packets gives `got=415 total=455 pcm=30670a16 samples=160000`
(1,000 calls of 160 samples). The UV-21's frame counts match, and so does its hash as far as the
console's 64 characters let it through (the line now splits the hash onto its own `so pcm=` line).
`late=0`: the DMA never caught up with the decoder. The stack had 1,004 B to spare.

### Packet 0 needs a longer lead-in (2026-11-30, Pluto on 440.850, module sottorx, no flash)

Packet 0 never came in s12rx3 or s12flash1. The same synthetic 22-packet D/2400 message (Pluto
-45 dB, about -79 dBm at the UV-21, MCW ident first), sent with `modem.k6 tx` four ways:

| Job | Sender | Packet 0 (seq 0000) | Packets 1-21 |
|---|---|---|---|
| s12p0-old-2 | as before (150 ms lead, 16-byte first preamble), 3 sends, `SR_IDLE_REARM=1` | 0 of 3 | 60 of 63 good |
| s12p0-new-2 | the same, `SR_IDLE_REARM=0` | 0 of 3 | 59 of 61 good |
| s12p0-lead-1 a | as before | 0 of 1 | 21 of 21 |
| s12p0-lead-1 b | `--first-preamble 48` | 1 of 1 | 20 of 21 (1 CRC) |
| s12p0-lead-1 c | `--lead-ms 600` | 1 of 1 | 20 of 21 (1 CRC) |
| s12p0-lead-1 d | `--prime` | 1 of 1 | 21 of 21 |

Packet 0 brings no sync interrupt at all with the default lead (`syncs` counts only packets 1-21),
and no RX-done without a sync either (`idle=0` in every run), so the K6's old re-arm loss isn't
it. With 32 more bytes of preamble, or 450 ms more lead, the chip has settled by the first sync.
`modem.k6 tx` now sends 48 at 2400 baud and up by default (`pager.first_preamble`; s12p0-fp48-1:
packet 0 in 5 of 5 sends, all 110 packets synced, 100 good), 107 ms more air:

    python -m modem.k6 tx MSG.sot OUT.wav --phy D --baud 2400 --payload XL --codec 1200

The other sender of this format, the UV-380 (`c/common/pager_tx.c`, kept byte-identical to
`modem/pager.py` by tests/test_uv380_pager.py), would need the same; the K6 only receives it.

### The receiver side: REG_59's preamble field (2026-11-30, same message, Pluto -45 dB)

Gemini's list of cold-start suspects, one receive register at a time (sottorx's `SR_POKE_REG` /
`SR_POKE_VAL`, put back when the module ends; `SRX_CTRL_BASE` for REG_59), default sender:

| Job | Change | Packet 0 | Packets 1-21 good |
|---|---|---|---|
| s12p0-t1-1 | REG_73 0x6691 (AFC off) | 0 of 3 | 62 of 63 |
| s12p0-t2-2 | REG_7E 0x307E (DC filter) | 0 of 3 | 62 of 63 |
| s12p0-t3-2 | REG_2B 0x0400 | 0 of 3 | 61 of 63 |
| s12p0-t4a-2 / t4b-2 | REG_58 0x00E1 / 0x00C9 | 0 of 3 each | 60 / 59 of 63 |
| s12p0-t5-2 | REG_7E 0xB03E (fixed AGC) | 0 of 3 | 59 of 63 |
| s12p0-cf16-1 | none (REG_59 0x00F8, field 15) | 0 of 5 | 102 of 105 |
| s12p0-pre12-1, cf12-1 | REG_59 0x00C8 (field 12) | **8 of 8** | 148 of 168 |
| s12p0-pre4-1, cf4-1 | REG_59 0x0048 (field 4) | **8 of 8** | 150 of 168; packet 1 lost 8 of 8 |
| s12p0-pre8-1 | REG_59 0x0088 (field 8) | 3 of 3 | 20 of 63: mostly packets 1, 4, 7, 9, 13, 15, 17 each send |
| s12p0-pre2-2 | REG_59 0x0028 (field 2) | 3 of 3 | 12 of 63: packets 0, 4, 9, 13, 16 only, the same each send |

(t2-2 to t4b-2 ran with t2's REG_7E left over, and an early T6 with t5's: the module didn't put
its pokes back until c705443.) REG_59 bits 7:4, the preamble length the sender side reads, also
decide which packets the receiver syncs on, and not in order of size: 2 and 8 lose the same
packets every send, 4 loses packet 1 every send, 12 loses none in particular but more at random
than 15 (20 of 168 against 3 of 105), and only 15 loses packet 0.

### The speaker check (pre-armed, cable out)

Jeff suspects the serial cable keeps the speaker from playing (not measured), so the check is made
with it out. The UV-21 can't transmit, so with the cable out nothing on it can reach the runner:
the go is a press on another HT.

- Armed ahead, no hands: the runner's `uv21.sotto` with 0 seconds (`um s HZ 0`) puts the radio in
  SOTTO RX with no timeout, the backlight on and the prompt on its screen; then a Pluto `cue` step
  waits for one 1.5-15 s burst on 440.850 and sends the message about a second after it ends.
- Hands-on: unplug the cable, key another HT on 440.850 for 2-5 s (DTMF 1), listen. The screen then
  shows the packets, late halves and playback hash. EXIT leaves; so does the power switch, which the
  receiver ignored until 2026-11-30.

### Heard, checked and made louder (2026-11-30)

- Job s12arm1 (21:47Z, cable out): 22 of 23 packets, the screen's hash 6B5AD48B, which is
  `c/k6/pager_host_lr`'s for the message without packet 18. Jeff: the quality was good, the volume
  rather quiet, the knob at full.
- Job s12tone1 (RAM module `tonelvl`, started by the radio's PTT): a 1 kHz tone at -1 dBFS was nice
  and loud and each step below it quieter; the same speech 12 dB up with its peaks held was much
  louder and clean. So the analog path has the level, and the speech didn't use it.
- `radios/uv21/sotto/loud.h` does that in the player, after the decoder and its hash: this message
  goes from -22.4 to -14.3 dBFS rms, its peak from -0.95 to -1.06 (computed, not yet on the radio).

### Lost packets: an empty FIFO read (2026-11-30)

Packet 18 was lost in s12arm1 and s12arm2, by chance: in 24 repeats (jobs s12pkt18a-c, sottorx with
`SR_KEEP=40`, the Pluto sending the 23-packet message 8 times a job) it was never lost. 18 of the 551
packets heard were, and all 18 the same way: from the start of a 3-word FIFO read on, every word is the
one 8 back, the FIFO's depth. The chip gives a spurious second almost-full soon after a real one (the K6
pager has a guard for it, `Y_GUARD`, which `sottorx_core.h` lacked); reading the empty FIFO then hands
back the words already read. `SR_GUARD_MS` drops an almost-full within half of 3 words' air time of a read:

| Jobs | Guard | Level | Good | Bad CRC | Sync missed | Spurious dropped |
|---|---|---|---|---|---|---|
| s12pkt18d, f, g | on (10 ms) | -87 / -97 dBm | **552 of 552** | 0 | 0 | 20 |
| s12pkt18e, h | off | -87 / -97 dBm | 341 of 368 | 26 | 1 | - |

`tests/test_uv21_sotto.py` runs the receiver against a FIFO that does the same, with and without it.

## Stage B plan

1. The codebook write. Either a one-time writer RAM module (uploaded in pieces, each verified by
   read-back against `sotto-cb.bin`'s CRC), or a narrow write window in `norflash` for that range
   only, held shut by default. Choose a 64 KB-aligned offset inside the blank 0x14C000-0x1FFFFF
   and confirm it is blank on this radio first (read it back from the radio and compare with
   `uv21-flash-2e`). `sp_flash_read` maps `SP_CB_ADDR` (0x100000, the K6's) onto it.
2. Link `libsotto_uv21.a` in `build.rs` beside SURF, and give `sp_flash_read` from the read-only
   `norflash` driver. `sp_flash_write` and `sp_flash_erase4k` are not linked (the test checks it).
3. A packet receiver in the port: the K6 pager's F/1800 setup (REG_58 0x3F01, REG_72 0x4898, the
   sync words, REG_5D's length, interrupt-style FIFO reads at 3 words) polled over the 3-wire bus,
   emptied from the decoder's yield hook while a message plays. First as a RAM module that counts
   good 0xA9 packets sent by the Pluto on 70 cm (`sp_check`'s PN9 + CRC), before any flash.
4. Playback: TMR1 CH4 PWM on PA11 with DMA, the amp on PB2, `sp_play_pwm` into a two-segment
   ring in the arena (SURF leaves while a message plays, as it does for a module).
5. SURF: a key that listens for sotto on SURF's centre, a screen line for the message state.
   Jeff decides the key.
