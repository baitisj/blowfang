# SOTTO TRX heard on the Pluto

*2026-12-28. Code: `tools/pluto_sotto/`, `tests/test_pluto_sotto.py`. Not yet run on a Pluto.*

`pluto_sotto` runs on the ADALM-Pluto's own ARM, listens on one channel (440.850 MHz) and decodes
what SOTTO TRX, the K6's voice module (`c/k6/mod/sottotrx.c`), sends: plain FSK at 2400 baud, the
link's 64-byte packets (`c/k6/mod/minilink.h`), sotto 1200 voice. It reads the UV-5R Mini's
`hssotto` too, narrow or wide packets, either byte order, either polarity.

The Pluto has no speaker, so each talk comes back over the USB link as a WAV, with a line that says
who it was, how much of it came, the level, the carrier's error and the deviation.

## Running it

On hamlet, once the build is on the list (below):

```
python3 tools/pluto_bench.py sotto pluto_sotto.armhf OUTDIR
```

- `--seconds 600` is the default; 0 listens until Ctrl-C.
- `--play` plays each talk on hamlet as it ends (paplay or aplay).
- `--gain 30` is the receiver's gain. A K6 close by can drive the converter to its limit; the tool
  says so once, and then a lower gain is right. The Pluto's input stands +2.5 dBm at most: keep
  the stub or a pad on it and the K6 a few metres away (docs/pluto-bench.md).
- `--hz F` listens elsewhere.

OUTDIR gets `<MHz>_<UTC>.wav` and `.sotto` (the superframes) a talk, `talks.jsonl`, `packets.jsonl`
(each packet, good or bad, a bad one with its bytes), `levels.jsonl` (once a second) and
`sotto.json` (the totals, and whether the Pluto kept up). The times count from the start of the SSH
command, so they can be a second or so early.

In a bench job it is the `pluto` step with `sotto` first in its args, at most 1500 s.

## Getting it onto the Pluto

Root on the Pluto could key its transmitter, so only a build whose sha256 is in
`tools/pluto_chan/allowed.sha256` may be copied there, and `sotto` checks that list as `chan` does.
A line goes in only for a build from a reviewed commit. The one from 14cec3f (2026-12-28) is listed; for a later one:

1. Review and merge the code.
2. Build it from that commit: `git submodule update --init sotto && tools/pluto_sotto/build.sh pluto`
   (Ubuntu's gcc-arm-linux-gnueabihf). It prints the sha256. The same compiler gives the same file.
3. Add that sha256 to the list, in a change of its own.

Nothing is flashed: the program sits in the Pluto's RAM while it runs, and is removed after.

## Receive only

- The program has no code that opens a file, a device or a socket. It reads samples from the Pluto's
  own `iio_readdev`, which only receives, through a pipe.
- Before its first sample it lowers its limit of open files to the three it was started with and
  stops being root, so the kernel refuses it every other file and device, the transmitter's too.
- The tool sets the receiver up as `rx` and `chan` do: the TX LO is powered down first, and the RX
  LO, 50 kHz under the channel, is parked afterwards.

## How it works

2.4 MS/s are mixed to 0 Hz and filtered to 160 and then 32 kS/s (`tools/pluto_chan`'s stages, for one
channel). The carrier's error, up to 5 kHz, is measured as it goes and turned out before the
+-6 kHz channel filter. After the discriminator it looks for the last byte of preamble and the
sync, takes the two levels from those 40 known bits and slices the packet.

A talk's superframes are put in order as the K6 does it, copies dropped. It ends 1.2 s after a packet
that was not full, or 2.6 s after a full one once the carrier has gone (the K6 doesn't look at the
carrier, so it would split a talk that lost several packets in a row). The voice is made by sotto's
fixed-point decoder, the K6's own, without the K6's `FX_FAST_SYNTH` shortcut. Superframes that never
came are concealed by the decoder, where the K6 repeats the one before. So a talk with losses can sound
better here than on a K6.

## What was tested, without a Pluto

The signal in the tests is what the module itself sent on the emulated Cortex-M0 (branch k6-sottotrx,
de75beb, with the alignment fix it needs to link): one press of PTT with 7.5 s of speech, 32
packets sent twice and the Morse ident (`tests/data/pluto/`). It is modulated at 3 kHz deviation, and
noise, a carrier error and losses are added.

| test | result |
| --- | --- |
| clean, carrier 700 Hz off | 64 of 64 packets, all 188 superframes to the bit, carrier and deviation read right |
| carrier error of 3 and 4.5 kHz | 64 of 64 at 12 dB |
| two packets lost, both copies | the voice is sample for sample what sotto's own decoder gives for those losses |
| a real K6 (the repository's 2400 baud recording of 2026-11-04) | both packets found, every bit as the bench's demodulator reads it |
| the Pluto's build, under an emulated Cortex-A9 | the same superframes and samples as the build for a PC |

Packets read, one copy each, against the signal over the noise in 12 kHz (256 packets a point, 300 Hz off):

| signal over noise | 6 dB | 7 dB | 8 dB | 9 dB | 10 dB | 11 dB |
| --- | --- | --- | --- | --- | --- | --- |
| packets good | 1 % | 24 % | 71 % | 94 % | 99 % | 100 % |

`tools/pluto_minilink.py`'s demodulator, given the same signals, read 58 of 64 at 12 dB, 16 at 10 dB
and none at 9 dB, so this one hears about 3 dB further down.

**Speed** is an estimate. Under the same emulator it takes 15 % of the time `pluto_chan` takes for 8
channels, and that was measured on the real Pluto at 114 % of real time on both cores. That makes
about a third of one core here, beside `iio_readdev`'s third. The last line of a run says what it
really took.

**Not tested:** the real Pluto (speed, `iio_readdev`'s pipe, giving up root there), SOTTO TRX over the
air from a real K6, and what a strong K6 close by does to the receiver.
