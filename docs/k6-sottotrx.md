# K6 Sotto 1200 TRX (`sottotrx`)

`c/k6/mod/sottotrx.c` + `c/k6/mod/sottogate.h` is a Sotto 1200 digital voice transceiver RAM
module for the Baofeng UV-K6 (API level 21; uses level 22's 16 kHz GP0 mic capture when available,
falling back to level 20's 8 kHz capture).

## Air Protocol & Radio Interop

- **Frequency:** Fixed `440.850 MHz` simplex (`ST_HOME_HZ`, overrideable at compile time).
- **Modem:** Direct 2-FSK at **2400 baud (`PHY D`)** — `REG_58=0x00E9`, `REG_72=0x60CB`, RX 300 Hz
  HPF bypassed (`REG_2B |= 0x0400`), sync `0x076B 0x3E36`.
- **Packets:** `minilink.h` 64-byte PN9-whitened CRC-16 frames carrying `'S'` Sotto 1200
  superframe chunks (`first_u16`, `count_u8`, `count * 6` bytes), wire-compatible with the UV-5R
  Mini `hsduplex` / `hssotto` link and the UV-21 Pro BK4829 FSK modem:
  - **TX** sends `ML_DATA` (up to 6 superframes + `AG7EW` callsign, 2x copies by default) with a
    64-byte `0x55` preamble (`44` FIFO bytes + `20` chip bytes) so BK4829 receivers lock onto
    packet 0 reliably. Every RF over finishes with `AG7EW` in MCW.
  - **RX** accepts both `ML_DATA` (1..6 sf) and `ML_WIDE` (1..9 sf) across all four byte-order /
    polarity combinations (`st_ml_open`).

## Transmit Path (Store-and-Forward + Take 10 Gate + Sotto Slim)

Why store-and-forward rather than live streaming on `D/2400`:
1. One `ML_DATA` packet with its 64-byte preamble (`112` FIFO bytes + `20` chip bytes) takes
   ~`373 ms` on the air at 2400 baud (`~746 ms` at 2x copies) to carry `240 ms` of speech, so live
   streaming at 2400 baud cannot outrun real-time speech.
2. Recording with the PA forced OFF (`tx_pa(0)`) avoids FD6818 SPI bus contention between the
   `TIM15` mic ISR and FSK FIFO writes, avoids RF-into-mic coupling, and lets the Take 10 talk gate
   trim leading and trailing dead air before transmitting.

Sequence when PTT is held:
1. Checks `api->tx_hz(ST_HOME_HZ)` band lock and erases sector 0 of the SPI outbox at `KM_OB_LO`
   (`0x190000`, 4 KB = up to 25.6 s; never touches USB TRX's saved talk-gate records at `0x19FE60`).
2. Keys with PA OFF, saves and sets `REG_18 |= 0xF807` (GP0 PGA) and `REG_7D` mic gain `0`, and
   opens the base GP0 mic (`KM_MIC_OPEN_16K` at level 22, falling back to `KM_MIC_OPEN` at level 21).
3. Settles for `150 ms` (seeding the adaptive room floor over the final `50 ms`), then runs
   `sottogate.h` (USB TRX's Take 4 pre-emphasis + Take 10 two-stage adaptive-floor talk gate +
   peak-riding AGC, initialized from `0x19FE60` if saved by USB TRX) and encodes live with
   **Sotto Slim** (`SLIM_JOINT=0`, `SLIM_RFFT=1`, `SLIM_SUBH=0`, reading the SPI shape codebook at
   `0x100020` and the slot-14 IVF cell deck `out/fmsotto-cells.bin`).
4. On PTT release, closes the mic, restores `REG_18`/`REG_7D`, waits for a clear channel
   (`< -90 dBm` for `400 ms`), bursts the packets on `D/2400`, and signs `AG7EW` in MCW.

## Receive & Synthesis (`FX_FAST_SYNTH` / Hiss Band)

- Reassembles incoming `'S'` packets in scratch RAM (up to `400` superframes = `16 s`), conceals
  dropped slots by repeating the previous superframe, and calls
  `api->sotto_play(sf, n, KM_SOTTO_1200, KM_PLAY_RERUN, from)`.
- Playback runs in the base firmware, which already compiles with `-DFX_FAST_SYNTH` (`28.1/37.4 MHz`
  on K6 M0) and automatically adds the 16 kHz hiss band (`FX_HISS_FB`, `42.2/59.4 MHz`) when run
  on an `aura-pager-vlrh` base image.

## Keys

- `PTT`: record + encode (PA off), burst-TX on release
- `*` (short press < 1 s): cycle Take 10 talk-gate preset `1` (70/200/+6), `2` (80/250/+5, home),
  `3` (110/none/+8), `O` (off); hold 3 s locks keypad
- `A/B`: toggle `2X` / `1X` packet copies
- `MENU`: print status on serial (`st 440.850 g<preset> x<copies>`)
- `EXIT`: exit cleanly and restore all 12 FD6818 registers

## Build & Tests

```sh
python3 -m pytest -v tests/test_k6_sottotrx.py
```

`sottotrx` is built by `firmware/k6-aura/build.sh` as `firmware/k6-aura/out/mod-sottotrx.bin` and
requires the SPI codebook (`0x100000`) and slot-14 cell deck (`out/fmsotto-cells.bin`).
