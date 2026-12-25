# UV-5R Mini: a Bluetooth headset's microphone into sotto

Jeff's aim (2026-12-08, README plan step 7): his Bluetooth headset feeds **8 kHz microphone
audio into the sotto encoder** on the Mini, and the Mini sends it as digital voice. He picked a
classic HFP headset link (over sotto coded on a phone, and over an LE Audio probe), and asked
for "whatever BT audio level is simplest and most likely to work". So: the Mini is the **HFP
Audio Gateway** (the phone's side of a call), the link carries **CVSD**, which every HFP headset
must support and which is 8 kHz by definition, and nothing here needs wideband speech.

Serial and keyboard come first, in [uv5rmini-bluetooth.md](uv5rmini-bluetooth.md); this design
builds on its shared Bluetooth layer (`radios/uv5rmini/mod/bt/`) and its step B (the controller
in the base image).

Sizes marked **measured** were linked with pi32v2-llvm 23.1.6-2 (pinned then) and
fw-AC63_BT_SDK `fdc018d` `cpu/br23/liba` (CI's pins), LTO and `--gc-sections`, every symbol the
libraries leave open stubbed. They are lower bounds: stubs returning 0 can switch code off.

## Why not JieLi's HFP stack

`btstack.a` has an HFP AG (`hfp_ag_buf_init`, `setup_hfp_ag_esco_link`), but it is built for
JieLi's task layer: the probe of the Bluetooth thread left 195 symbols for `system.a` to give
(tasks, semaphores, lbuf/cbuf, VM storage, event notify) and came to **142,960 B of code**
(**measured**) before pools, codecs and crypto. Our own host for the LE side already works
(`mod/bt/`), and the classic part the headset needs is small. So the controller stays JieLi's
and the host is ours, as for LE.

## What the controller gives

The classic controller in `btctrler.a` has a private call interface (`include_lib/btctrler/
classic/hci_lmp.h` in the SDK, signatures read from the bitcode's debug info):

- connections: `lmp_hci_create_connection`, `lmp_hci_accept_connection_request`,
  `lmp_hci_disconnect`, `lmp_hci_write_scan_enable`, `lmp_hci_inquiry`,
  `lmp_hci_write_class_of_device`, `lmp_hci_write_local_name`;
- pairing: **Secure Simple Pairing runs inside the controller** (`lmp_ecdh_publickey`,
  `lmp_stage_auth_with_simple_pair_*`); the host only answers `lmp_hci_io_capability_request_reply`
  and `lmp_hci_user_confirmation_request_reply` (Just Works for a headset, which has no display)
  and keeps the link key (`lmp_hci_link_key_request_reply`);
- synchronous links: `lmp_hci_setup_sync_connection(handle, tx_bw, rx_bw, max_latency,
  voice_setting, retransmission, packet_type)` (JieLi's own HFP calls it with 8000, 8000, 7,
  0x0060 for CVSD, 0xFF, 4) and `lmp_hci_accept_sco_connection_request`;
- the audio itself bypasses HCI: `u8 *lmp_private_get_esco_packet(int *len, u32 *hash)`,
  `lmp_private_free_esco_packet(p)`, `lmp_private_send_esco_packet(priv, p, len)`,
  `lmp_private_get_esco_data_len()`.

**CVSD is not in the controller.** It hands the host the air bytes; JieLi's `media.a` codes them
in software (`cvsd_codec.c`). So the Mini needs its own CVSD decoder (and an encoder, to send
anything to the earpiece), written from the Core specification (Vol 2 Part B, 9.2): step size
from 10 to 1280 with syllabic companding (four equal bits in a row grow it), step decay
1023/1024, accumulator leak 31/32, 64,000 bits a second, least significant bit of each byte
first on the air. The decoder's output is 64 kHz and is filtered down to 8 kHz.

**Measured** controller sizes (same probe, our host's calls only, no `btstack.a`):

| Controller | Code | Statics |
| --- | --- | --- |
| LE only, as `mod/ble.c` today | 30,880 | 2,476 |
| classic only, no pairing crypto | 64,688 | 6,400 |
| classic only + `crypto_toolbox_Osize.a` (uECC P-192, f1/f2/f3/g for pairing) | **70,804** | 6,400 |
| classic + LE (`config_btctler_modules = 3`) + the crypto | **89,816** | 7,446 |

On top come the ACL pools (`acl_rx_pool`, `acl_tx_pool`: JieLi's apps use 3-4 KB and 2-3 KB) and
the controller's heap.

**Where it fits.** A RAM module's code may not pass 64 KB and the arena is 88 KB, so the classic
controller cannot be a module. The base image can take it: image 7 is **16,032 B** of the
176 KB behind the trial core (**measured**), and about 54 KB of RAM under the arena is unused.
The Bluetooth thread's step B (image 8) moves the controller into the image anyway; built
dual-mode, it serves serial, keyboard and headset from one copy (about 90 KB of code, about 100 KB
with the shim, leaving some 60 KB of the trial area).

## Our host for the headset (RAM module)

Estimated 10-14 KB of code, all ours (MIT), in `mod/bt/` beside the LE host:

| Part | What it does |
| --- | --- |
| classic HCI events | connection request/complete, IO capability, user confirmation, link key request and notification, encryption change, synchronous connection complete, disconnection |
| L2CAP (basic mode) | signalling (connect, configure MTU, disconnect); channels for SDP (PSM 1) and RFCOMM (PSM 3) |
| SDP | client: find the headset's HFP Hands-Free record (UUID 0x111E) and its RFCOMM channel; server: our Audio Gateway record (0x111F, 0x1203), which many headsets read before they connect |
| RFCOMM | the multiplexer on DLCI 0, parameter negotiation with credit flow control, modem status, one data channel; the 8-bit FCS from a table |
| HFP AG | the service level connection: `AT+BRSF`, `AT+CIND=?`, `AT+CIND?`, `AT+CMER`, then indicators, `AT+BVRA`, `AT+VGM`/`AT+VGS`, `AT+NREC`; no codec negotiation offered, so CVSD only |
| audio | set up eSCO (EV3, CVSD), pull packets, decode to 8 kHz into a ring for the encoder |

**Push to talk from the headset.** With no call up, a headset's button press sends `AT+BVRA=1`
(voice recognition) when the AG offers that feature. The Mini answers by opening the audio link
and keying up; `AT+BVRA=0` or the next press ends the over. The radio's own PTT does the same,
and the image's time limit for a key-up stays the backstop.

**Bonds.** The link key lives in RAM across module runs, as the keyboard's bond does; writing
it to flash is Jeff's call. Pairing the real headset needs Jeff's hands once (headset in
pairing mode), outside his working hours.

## Sotto and the air

- The slim sotto 1200 encoder (`c/fixed/sotto_fx_slim.c`, from the sotto submodule) codes
  8 kHz input in 40 ms superframes of 6 bytes. On the K6's Cortex-M0 it needed 27 MHz,
  3,148 B of state and 10.7 KB of code and tables, plus the 30 KB codebook. On the Mini the
  codebook can sit in the module (the arena takes it) or later in the image's flash.
- First air format: the coded frames in the Mini's proven link packets (plain FSK at 2400 baud,
  `mod/link.h`), received by the Pluto and decoded on hamlet. sotto 1200 is 150 bytes a second,
  half the link's raw rate, so packets go once each (no repeats) for a live over. FuSotto
  (C4FM framing, 4800 symbols) is the second step, the way the K6 sends it.
- The image caps a key-up at 10 s today. Live voice needs a longer cap for this one use (60 s
  is the suggestion), which is an image change for the port's image owner.
- Coexistence: a 70 cm key-up a few centimetres from the 2.4 GHz antenna may desense the
  eSCO link. Measure at bias 0 first, then the low-power byte.

## Steps

1. **No Bluetooth, no flash (RAM module, now).** `c/common/cvsd.c` (encoder and decoder, host
   tests) and `mod/hsenc.c`: a known speech-like test signal is CVSD-coded, decoded, and fed to
   the slim encoder on the Mini; the frames go out on the cable. CI runs it in the pi32v2
   simulator and compares the frames with the same code built for the PC (bit-exact, as the
   K6's M0 bits equalled the PC's). On the radio it measures the time per superframe. Then
   the same module sends the frames on 440.850 (pa 0, AG7EW in Morse) for the Pluto to decode.
   **State 2026-12-08:** built (43,312 B of code with the codebook, 46 KB of the arena left,
   3,336 B of encoder state); in the simulator its superframes equal the PC's bit for bit
   (`system-hsenc`). CVSD on the PC: 300 Hz and 1 kHz tones at -10 dBFS come back at 41 and
   36 dB SNR, 2.5 kHz at 15 dB (slope overload, as CVSD at 64 kbit/s does).
   **On the radio (12-08):** the same 99 superframes as the PC, bit for bit. Per 10 ms block
   CVSD decoding takes 3.3 ms and the encoder 5.0 ms on average (11.7 ms together in the busiest
   block): too slow for live speech beside Bluetooth at the clock the image runs today, 48 MHz
   (the bootloader's, measured by the Bluetooth thread; the instruction counts had suggested
   about 24 MHz, so the core takes about two cycles an instruction here). Two levers: (a) the image raises the CPU clock (the
   Bluetooth controller needs the PLL set anyway; JieLi's apps run this chip at 96 MHz and up),
   4x or more; (b) the CVSD decoder's filter loses its folded-tap lookup and ring index (about
   78,000 instructions a block now; a straight double-length history and a full tap table
   should cut it by half or more). With (a) alone the chain is near 20 % of the CPU.
2. **Image 8 (the Bluetooth thread's step B, a flash):** the dual-mode controller and the
   crypto in the image, the classic entry points exported to modules.
3. **Headset host (RAM module):** classic HCI, L2CAP, SDP, RFCOMM, HFP AG, eSCO + CVSD.
   Tested first with no hands against hamlet's own adapter playing a headset (PipeWire's HFP
   hands-free role, a known clip into the audio link), then Jeff's headset paired once.
   **State 2026-12-08:** written ahead of image 8 as `mod/bt/hfp_ag.c` (calls in `hfp_ag.h`):
   9.0 KB of code with CVSD on pi32v2 (`-Os`), 6.1 KB of state (4 KB of it the decoded-sample
   ring). It reaches the controller only through a table of its entry points, which the module
   fills from the image (level 5's `bt_sym`) and the PC test fills with a scripted headset:
   `mod/host/hfp_host.c` runs inquiry (the strongest audio device), paging, Just Works pairing,
   encryption, SDP both ways (answers cut by continuation), RFCOMM as initiator and as
   responder with credits, the AT exchange to the service level connection, `AT+BVRA` opening
   and closing eSCO, and CVSD packets decoding to the same samples as `bt/cvsd.c` alone.
   Controller facts it relies on, read from the library's own code: ACL goes out in a buffer
   from `lmp_private_get_tx_packet_buffer(len + 4)` (the 4 HCI header bytes included) through
   `lmp_hci_send_packet`; received ACL is handed back with `lmp_hci_private_free_acl_packet`;
   JieLi's stack accepts a headset's voice link with `(addr, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFF, 0,
   2, 0x03C8)` and asks for one with voice setting 96 (CVSD) or 99 (mSBC);
   `lmp_private_send_esco_packet` ignores its first argument.
   **On image 8 (level 5):** `mod/hshost.c` is the radio module: it resolves the 26 controller
   calls by name (`bt_sym`; a missing one ends it with `hs host need NAME`), starts the host on
   the first pass of `bt_run`, gives every received ACL buffer back with
   `lmp_hci_private_free_acl_packet`, shows the state on the screen (FINDING, READY, TALK...),
   opens the voice link on the headset's button or the radio's PTT, and says each second of voice
   as `hs pcm sec=N n=N rms=N peak=N lost=N` (12,360 B of code, 6,296 B of statics). The
   no-hands test is the runner's `bt.hf` step (`tools/bench_hfp.py`): hamlet's adapter plays the
   headset, pairs Just Works, brings up HFP, presses talk and writes two tones with a gap into
   the voice link; it passes on the module's own lines. Live sotto (step 4) wants the module to
   raise the CPU clock to 96 MHz first (`mod/clk.c` has JieLi's recipe).
   **First runs on the radio (12-08):** the classic address of our making
   (`C2:46:4D:49:4E:02`) works; the host and the controller use one clock (`api->ms`: the
   poll's own argument counts from `bt_run`, mixing them ended the first run at once). With
   `-D HAG_TRACE` the third run paired (Just Works, about 1.1 s), encrypted, opened SDP, RFCOMM
   and the service level connection (every AT command OK), and `AT+BVRA=1` brought up eSCO:
   the radio decoded 7,920-7,980 samples a second with none lost, but silence (rms 1), and
   hamlet heard little back. The fault is somewhere between hamlet's USB voice path and the
   radio's eSCO buffers; `-D HAG_TONE` sends a 1 kHz tone from the radio instead of silence,
   and `bench_hfp.py` now reports what it heard each second (rms and the 1 kHz and 400 Hz
   levels) and the packet sizes it got, writing in the same size. When the headset closes
   RFCOMM the host answers first and leaves the link to it for 2 s (`HAG_BYE_MS`) before ending
   it. The trace masks address bytes, and `hs bond` names no address.
   **Audio both ways (12-08 10:50Z, image 8 from fb05aca, `-D HAG_TRACE -D HAG_TONE`):** the
   cure was on hamlet's side: its adapter delivers SCO in 48-byte packets, and writing in that
   size (not the 255-byte MTU) carries the voice. The radio heard hamlet's 1 kHz, the gap and
   400 Hz (rms about 6,500 for a 0.3 full-scale tone, the gap 0); hamlet heard the radio's
   1 kHz (rms about 5,300; the level dips in some seconds, likely slipped packets on hamlet's
   way in). eSCO packets on the radio are 60 bytes. Still open: the link ends by time-out
   (why=08) 8-12 s after the voice link closes, also when the module ends it; and in 1 run of 4
   the Mini's watchdog fired during pairing (not seen again since image 8's breadcrumb build).
4. **Headset mic on the air:** steps 1 and 3 together, headset button as PTT, frames to the
   Pluto, then FuSotto.
   **First build (`mod/hssotto.c`, 12-08):** `mod/hshost.c` with `HS_APP` hooks, plus the CPU
   at 96 MHz while Bluetooth runs (JieLi's clock code as `mod/clk.c`, set before `bt_run` and
   put back to 48 MHz after it; the Bluetooth thread read the controller as indifferent to the
   system clock: its baseband runs from the crystal and the BT PLL, and JieLi's own apps raise
   the clock during eSCO). The BK4829's bus is timed by the image once at 48 MHz, so the module
   checks it at 96 first (the ID, then register 0x38 written and read back 300 times and put
   back); if that fails the clock drops to 48 MHz around each over. Each talk is coded live by
   the slim sotto 1200 encoder (a superframe every 40 ms, up to 20 s), and when it ends the
   superframes go out as link packets: six to a packet (`'S'`, the first superframe's number,
   the count, then 36 bytes), up to five packets an over at 2400 baud, each twice, through the
   image's transmit gate. AG7EW in Morse ends only the over that empties the queue, and any
   over sent 9 minutes after the first one since the last ID (`-D HS_ID_MS`; every over carried
   it before, which Jeff found too much on 12-08, a 2.9 s tail on each 5-packet over). When the
   last over went without it (refused, a busy channel) or the module is stopped with overs out,
   an over of the call sign alone follows ("hs id only"); the data at 3 kHz deviation (gain
   0x00C0). 60,208 B of code, 9,744 B of statics, about 20 KB of the arena left. The bench run:
   `bench_hfp.py --clip` writes a speech clip into the voice link, `pluto_bench.py tnc --heard`
   records each packet the Pluto reads, and `tools/bench_hs_air.py check` compares those with
   the radio's own `hs air` lines and writes both as sotto 1200 bitstreams for the decoder.
   **First run on the air (12-08 11:17Z, job mini-hssotto-a802a20-a, image 8 fb05aca):** the
   whole chain works. 96 MHz set before Bluetooth (loops 97 a ms), the BK4829's bus clean at
   it (ID 4829, 300 of 300 writes read back). Hamlet's adapter played 9 s of a demo voice (251_m)
   into the voice link; the radio heard it at rms 900-2,800 a second and coded 213 superframes
   (8.5 s), slim 2.5 ms a 10 ms block on average, 4.2 ms at most, at 96 MHz. After the stop,
   8 overs (7 of 5 packets, 1 of 1) in 62 s at power step 104, battery 740-742 idle / 735-740
   keyed. The Pluto read all 36 packets, every one identical to what the radio sent (carrier
   -2 to +33 Hz, data deviation median 2.3 kHz, p95 2.8 kHz). Two fixes from it: the radio's
   `hs air seq=` was one under the link's own number (fixed; the checker now also matches by
   content), and a bench run ends after its talk is sent (`-D HS_TALKS=1`; `-D HS_RESET_END=1`
   ends by the watchdog's reset, a sure way back after JieLi's clock set-up). Store and forward
   for now: at 2400 baud with each packet twice an over carries 1.2 s of speech in about 8 s, so
   sending while talking needs fewer copies, a faster gear or longer packets.
   **Rerun 2026-12-08 11:33Z** (`-D HS_TALKS=1 -D HS_RESET_END=1`): the module ended by itself
   after its 8 overs (36 packets, seq 1-36), reset on purpose, and the image came back in 7.6 s
   (id and battery answered); the Pluto read 36 of 36, the air check passed and both bitstreams
   decode to the same 8.52 s. The headset link still ends with reason 08 about 10 s after our
   disconnect (rc 0).
5. **Smaller (review, 2026-12-08).** `mod/slim_small.h` fetches the codebook stages by name and
   computes the DCT rows from their 21 magnitudes, so the 5 KB stage-3 codebook and the 800-byte
   `fx_dct` stay out of a module (bit-exact: CI codes the test talker both ways, and the
   simulator runs `hsenc.c` with it against the plain PC twin); `hshost.c` resolves the
   controller's functions from one string table. hssotto 60,168 -> 53,888 B of code, hshost
   12,536 -> 11,960 B, hsenc 43,312 -> 37,616 B. `hfp_ag.c`: a long RFCOMM test command
   overflowed a 16-byte buffer (its first 14 bytes now come back), multiplexer messages longer
   than their frame are dropped, and a link's unsent AT answers no longer go to the next link.

6. **A real headset (2026-12-08, 7:28 AM PT).** Jeff's Wegear HS1 (Bluetooth 5.4, two
   devices) in pairing mode beside the Mini: the Mini's inquiry found it (RSSI -49), paged it,
   and bonding, encryption, SDP, RFCOMM and the service level connection were up 8 s later
   (`AT+BRSF=671`: voice recognition, remote volume, codec negotiation, eSCO S4); the link held
   until the module ended (4 min 49 s). Its button sent nothing to the Mini (his phone, also
   connected, may have taken it, or it waits for the gateway), so the radio's PTT is the way in:
   it opens the voice link itself (`hag_talk`, `+BVRA: 1`, the same talk/stop events as the
   button's). Bench check of that path: `-D HS_AUTO_TALK=N` (the PTT held `HS_AUTO_TALK_S` seconds
   once, N seconds after the connection is up) with `bench_hfp.py headset --radio-opens`. Each
   inquiry answer now prints `hag inq rssi.cod=` (RSSI and class of device, no address). An
   earlier 25-minute run heard nothing: the headset's pairing window and the run did not meet.

7. **Sotto heard on the air, played into the headset (Jeff, 2026-12-08).** `mod/hsplay.c`: the
   host (`hshost.c`) with `hfp_ag.c`'s `HAG_PLAY`, the link's receiver on 440.850, and the
   fixed-point sotto 1200 decoder (as the K6's pager plays it, `-DFX_MP_ROWGEN`: the
   minimum-phase rows from `fx_cos512`, 8 KB less, the same output). It gathers hssotto's packets
   ('S', first, count, superframes) into a talk; once no new one has come for 8 s (2 s after a
   short last packet) it opens the voice link without `+BVRA` (the gateway may open audio
   whenever the service level connection is up) and decodes the talk in 20 ms halves into it,
   behind 300 ms of silence; a superframe not heard is concealed. `hfp_ag.c` sends one packet of
   the module's audio for each packet the headset sends (CVSD), silence when none waits. Lines:
   `hs rx first= n= rssi=`, `hs play sf= got=`, `hs play end sf= dec=MEAN/MAX us under= hash=`
   (FNV-1a of the samples; `mod/host/hsplay_host` gives the same hash for the same superframes,
   pinned in CI, and the same samples as the codec's own v3.7 decoder, `sotto_dec_fx -1200half`).
   Its own module, not hssotto's: the decoder's codebooks and tables are 28 KB, and with the
   encoder beside them the code would be 82 KB, past a module's 64 KB. hsplay is 60,392 B of
   code. Bench test with no hands: `bench_hs_play.py send` puts a talk's superframes on the
   Pluto's KISS port (`pluto_bench.py tnc`), `bench_hfp.py headset --listen` is the headset,
   `bench_hs_play.py compare` checks what hamlet heard against the PC's decode.
   **Talk-ready beep.** On Jeff's HS1 (12-08, 12:27 PM PT) the headset's first voice packet came
   0.80 s after the voice link was up, as with hamlet's adapter (0.8-0.9 s), so the first 0.8 s
   after PTT never reaches the encoder whatever the headset. `hfp_ag.c` now sends a 1 kHz beep
   (`HAG_BEEP_MS`, 120 ms, 0 for none) into the earpiece with the first packets of a talk: speak
   after the beep.
8. **Pitch through a headset (2026-12-08).** Jeff heard poor pitch on his own talks. Cause,
   measured offline on 16 voices through a 300-3400 Hz band-pass and our CVSD round trip: the
   headset takes a low voice's first harmonics away, the first formant (350-450 Hz) wins the slim
   encoder's pitch search, and men are coded at three to five times their pitch (4.5 % of voiced
   frames, 0.3 % on clean input; CVSD itself adds almost nothing). `mod/slim_mini.h` builds the
   encoder with sotto's `SLIM_SUBH` (sotto PRs #209 and #210): a short lag with peaks between its
   harmonics as strong as the harmonics pays for it. Those frames drop to 1.4 % and headset-path
   PESQ goes 2.413 -> 2.541; clean 35-voice PESQ 2.714 -> 2.705. The PC twin's test talker hash
   is now `7ff21b0d` (was `0d746bb0`), and hsplay's decode of it `B857FAC7` (was `BC9227E8`).
   On the Mini (96 MHz) the first version timed 2.8 ms mean, 5.9 ms peak a 10 ms block (job
   mini-hssubh-0656322-a, 4.9 ms peak without); #210's version is cheaper still.
9. **Capturing the headset's voice (2026-12-09).** Jeff's HS1 run that evening, with `SLIM_SUBH`
   in, still had poor pitch by ear, and no raw input from a real headset existed to test
   encoders on. `mod/hspcm.c` (hshost + `hfp_ag.c`'s `HAG_RAW`, 15 KB of code, nothing on the air)
   keeps each voice link's CVSD bytes from its first packet, one byte a sample, in the module's
   RAM (68 KB: about 8.5 s), and after the link closes sends them up the cable as base64 lines
   (`hs raw K OFFSET ...`, about 2 minutes for 8 s at 9600 baud; screen `SEND NN` / `WAIT`; a
   talk while lines are owed is not kept). `hfp_ag.c`'s CVSD decoder starts afresh on each voice
   link, so `mod/host/hspcm_host` gives back exactly the samples the radio's encoder had, and
   codes them as hssotto does (CI: the test talker's air bytes decode to `hsenc_host`'s samples
   and superframes). On hamlet, `tools/bench_hs_pcm.py gather --log MODULE.log --out DIR --host
   hspcm_host` writes `talkK.cvsd/.raw/.wav/.bit` and numbers only. The files are the operator's
   voice: they stay on hamlet.

10. **A faster link (2026-12-09).** Jeff's evening run sent a 7.4 s talk in 79 s: each packet
    took 1.22 s of air for 0.24 s of speech (sent twice; 64 bytes of preamble, 4 of sync and 28 of
    header, call sign and check around 36 of speech; 0.17 s of loading and gaps a copy; 2400
    baud), and every over adds a second of clear-channel wait and lead and ~3 s of Morse on the
    last. First three cuts, as build flags, defaults unchanged: 4800 baud (`LINK_BAUD`, measured
    both ways 12-08), each packet once (`LINK_COPIES=1`, 0 bad packets of ~290 that evening; the
    decoder conceals a miss), and a shorter preamble after an over's first packet
    (`LINK_PRE_NEXT=24`: 24 bytes ahead of the chip's own 20, not 44). The Pluto's receiver takes
    packets with no extra preamble, but the Mini's does not: with the gap a sender leaves while it
    loads the next packet (150 ms of bare carrier), 0 extra bytes got 1 packet of 13 and 12 or 24
    got 13 of 13 (jobs mini-hsplayfast-08ba765-c..g, one run each at about -77 dBm); 24 keeps a
    margin until 12 passes weaker-signal runs. `link_many_now` then fits 18 packets in the image's 10 s
    (`LINK_MANY_PKTS=24`), and hssotto holds its `hs air` lines through the over
    (`HS_AIR_IN_OVER=0`, `HS_AIR_HELD=64`: a 100 ms line between packets would push the call sign
    past the 10 s). hsplay holds its `hs rx` lines until the channel has been quiet 300 ms
    (`HS_RX_LATE_MS`). The Pluto's modem matches (`pluto_bench.py tnc --copies 1 --pre-next 24
    --gap-ms 150 --over-pkts 20`). Fourth cut: `LINK_WIDE=1` sends minilink.h's `ML_WIDE` packets, the data in
    bytes 4..61 and no call sign in the packet (the over's Morse IDs, at the end of what is sent and
    every 9 minutes, 97.119), so hssotto puts nine superframes in each instead of six (each over's
    first packet stays a plain one with AG7EW in it, so an over cut short still carries an ident);
    hsplay takes either, and the Pluto's tnc sends them with `--wide` (`bench_hs_play.py send --pkt-sf 9`).
    Next: longer key-ups (the image's 10 s).

11. **The voice as live SSB** (`mod/hsssb.c`, 12-24): the host and the 96 MHz clock as hssotto's, with
    `mod/ssblive_core.h` in the encoder's place. Each 64 samples of the voice link become 64 writes
    to the BK4829 in the Bluetooth loop (0.45 ms a block) and wait in a ring; timer 3's interrupt
    sends them, 8,000 a second (`mod/ssbtalk_core.h`, tested on the PC by `mod/host/ssbtalk_host.c`).
    The transmitter keys at the first voice, about 0.9 s after the voice link, and the air runs
    0.3 to 0.4 s behind the voice. A talk past 6.9 s goes on in another over (the image keys down
    at 10 s); AG7EW goes out as CW inside the SSB at the talk's end. The interrupt runs only
    while nothing else uses the chip's bus. On the radio (jobs mini-hsssb-b to -f, hamlet's
    adapter as the headset, 9 s talks): with the interrupt under the controller's own (priority 1)
    one write in 27 came more than 20 us late, up to 113 us; over them (priority 5) none, the voice
    link lost no packet, and the ring never fell under 0.29 s. The simulator has no timer 3 and no
    controller, so only the parts above run off the radio.
    Scored on the air (job mini-hsssb-i, 12-24 14:45Z, the capture whole): STOI 0.786, ESTOI 0.680,
    the same as the live module without the Bluetooth host (0.784, 0.676). That is the stored speech
    clip, sent as the second talk after the voice link had closed; speech from a real headset is not
    scored yet. Earlier captures that night lost 15 to 25 % of their samples; `pluto_bench.py rx` now
    keeps the samples in RAM and filters them after (120 s took 120.1), so a decode must wait for
    that step to end, about 100 s more, not for the capture's length.

## Open questions

- Whether hamlet's adapter carries SCO audio over USB well enough for the no-hands test (some
  adapters don't); a second Mini or a cheap HFP headset on the bench is the fallback.
- Jeff's headset with two phones paired: multipoint headsets take a third AG only when a slot
  is free; it may need one phone's Bluetooth off during tests.
- The sign of JieLi's CVSD bits: its decoder steps up on a 0 bit. A flipped sign only inverts
  the waveform, which neither the ear nor sotto hears; the host test checks both encoders agree.
