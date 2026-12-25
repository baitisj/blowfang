# Sotto-Micro on the UV-21 Pro: an 8 KB neural voice in a $25 handheld

Jeff, 2026-12-25: "Now that we have an actual neural codec working, let's revisit this thread and
see if we can get Micro on a HT."

Sotto-Micro is the smallest SottoTTS voice (8 KB of int8 weights, trained on hamlet: PR #606,
`docs/k6-sotto-tts.md` on the `sotto-tts` branch). It turns phoneme ids into sotto's raw frame
parameters (pitch, energy, voicing, a 20-band envelope) every 20 ms, and sotto's own synthesiser
makes the speech. The UV-21 Pro's base now carries it: a long press of **VFO/MR** (or `um t` on the
cable) makes the radio say SURF's frequency, "four four zero point eight five megahertz", through
its speaker.

## What runs on the radio

- `sotto/c/tts/stts_net.c` (the codec submodule, MIT): the network in integers only, no floats, no
  64-bit signed divide. Against the reference that produced the training scores
  (`tools/sotto_tts/model.py infer_stts_np`), 99.1 % of Micro's output values are identical and
  the rest differ by at most 13 steps of 1/256; the durations are identical in all 6,597 frames of
  the 45-sentence set. Word error rate on that set (Parakeet / Whisper): C port 0.118 / 0.228,
  reference 0.104 / 0.227.
- `radios/uv21/sotto/uv21_tts.c`: the glue, in the 12 KB arena (nothing in `.bss`, so SURF's
  stack keeps its room), and `uv21_tts_freq_ids`, which spells a frequency from the words in
  `uv21_tts_words.h`. Those ids come from sotto's own front end (`tts/stts_frontend.py`,
  `radios/uv21/sotto/tts_words.py`), so the radio needs no text front end.
- `sotto_dec_synth_raw` (sotto's fixed-point decoder, the one the radio already links for sotto
  1200, `FX_FAST_SYNTH`): the synthesiser.
- `radios/uv21/sotto/uv21_sotto.c uv21_say`: the PWM player (TMR1 CH4 by DMA, a two-frame ring)
  and the loudness compressor the sotto receiver uses.

## Where the voice lives

The base image had 12,888 B left of the 60 KB app area; the whole voice is 7,974 B, and with the
network and glue the image overflowed by 2.7 KB. So the voice is split (`stts_init_parts`,
`radios/uv21/sotto/tts_voice.py`):

| Part | What | Bytes | Where |
|---|---|---|---|
| header + part B | frame blocks, duration, position, head | 3,886 | the image |
| part A | embedding, projection, token blocks | 4,080 | SPI flash 0x1F8000 (one 4 KB sector) |

Part A is needed only while the token stack runs (`stts_start`): it is read into the arena region
that becomes the decoder's pool right after. The image carries part A's CRC-32, so a stale or
missing copy is refused (`tt start frames=-5`, and "NO VOICE IN SPI FLASH" on the screen).

The sector is written once by the `ttsspi` RAM module (`radios/uv21/mod/ttsspi.c`, the cbspi
module's pattern): `TT_OP=0` checks it (reads only), `TT_OP=1` erases that one sector, programs
part A and reads it back. Nothing outside 0x1F8000-0x1F8FFF is ever erased or programmed, and the
base's own SPI driver stays read-only. The sector sits just past the codebook's window
(0x1F0000-0x1F7FFF), in the area that was blank in the dump.

Image: 60,284 of 61,440 B (2026-12-25).

## Checks

`tests/test_uv21_tts.py`:

- the emulated radio (`sim/uv21/board.py`, which now models the PWM player's DMA) speaks exactly
  what the same code built for the PC (`radios/uv21/sotto/tts_host.c`) speaks: the same 155
  frames, the same sample hash; it writes no SPI flash, never keys, and SURF comes back;
- without part A it says nothing;
- a long VFO/MR speaks SURF's frequency with "SOTTO-MICRO SAYS" and the frequency on the screen;
- on the Cortex-M4 cycle bench (`bench_uv21.py tts`, the same timing model as sotto 1200's) the
  samples are the same again, the worst 20 ms frame takes 35 % of the 120 MHz budget (80 % at the
  no-prefetch bound), the start (token stack) takes 48 ms, and the stack peaks at 1,112 B;
- `ttsspi`'s copy of part A is the submodule's voice, and both module builds fit.

Two speech recognisers (Parakeet and Whisper) both transcribe the emulated radio's PWM output as
"440.85 MHz" and "146.52 MHz".

## On the bench

1. `ttsspi` from the job's sources: `TT_OP=0` (may fail: nothing there yet), `TT_OP=1`, `TT_OP=0`.
2. The keyed CI image (`kdh.probe --wait-boot-s`, `kdh.flash` of the `uv21-base` artifact).
3. `uv21.tts 440850000` (the runner step: `um t`, the "tt" lines, the hash to compare with
   `tts_host`).
4. Jeff's ear: a long VFO/MR, cable out.
