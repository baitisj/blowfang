# RT-950 Pro: Dual-BK4829 Mic-to-ADC & Zero-Cable Loopback Plan

**Purpose:** Step-by-step bench bring-up plan for digitizing live microphone audio into the AT32F403A MCU's ADC on the Radtel RT-950 Pro with **zero hardware mods**, plus a **zero-cable internal electrical loopback** (`DAC1 -> PC12 -> idle BK4829 -> PA2`) for hands-free closed-loop DSP testing on hamlet.

**License / Clean-Room Boundary:** Only hardware pin/register facts (from Blowfang's own BK4819/BK4829 findings in [k6-mic-probe.md](k6-mic-probe.md), `radios/rt950/port/jm_glue.c`, and public hardware pinouts) are referenced here. All firmware code written for Blowfang must be freshly implemented under Blowfang's license (`GPL-3.0-or-later` inside `radios/rt950/port/` on top of jaymart1983's base firmware, `MIT` in `c/common/` and `radios/rt950/src/`). Never copy code from PolyForm-Noncommercial repositories.

---

## 1. Hardware Signal Path & Critical Board Quirks

There is **no direct mic-to-MCU ADC trace** on the RT-950 Pro (`PA1` is the battery/supply voltage divider, not mic audio — resolving open question 4 in [rt950-plan.md](rt950-plan.md)).

Instead, the two BK4829 transceivers share both the **microphone input line** and the **`EARO` (AF output) bus**, and `EARO` is wired directly into **`PA2` (`ADC1` channel 2)** on the AT32F403A MCU (originally placed there for RX APRS capture). Because the radio has **two** BK4829 chips, the **idle** chip can run as a zero-RF microphone codec (`REG_30 = 0x0306`, the same internal mic-ADC-to-AF-DAC bridge verified on the UV-K6 in [k6-mic-probe.md](k6-mic-probe.md)) while the **active** chip transmits RF:

```
Internal / Accessory Mic  (or DAC1 on PA4 via PC12 = 1 for zero-cable loopback)
  -> PE1 (0 = internal mic, 1 = accessory speaker-mic)
  -> PB8 MUST be LOW for internal mic (PB8 HIGH hardware-mutes the internal mic!)
  -> Idle BK4829 MIC_IN (both BK4829s share the mic line)
  -> Idle BK4829 Mic ADC + TX DSP + AF DAC  [REG_30 = 0x0306 — NO PLL/VCO/PA/RX]
  -> Shared EARO (AF_OUT) bus               [TX BK4829 holds REG_47 AF_OUT = Mute]
  -> AT32F403A PA2 (ADC1_IN2, low-impedance buffered AF -> 6–8 kHz DMA capture)
```

### Critical RT-950 Board Constraints (from `radios/rt950/port/jm_glue.c`)

1. **Chip-to-band assignment:**
   - **Chip 0 (`PE8`)** owns **VHF (`64–300 MHz`, RX path `PB0`)**.
   - **Chip 1 (`PE15`)** owns **UHF (`>= 300 MHz`, RX path `PE12`)** and HF (`PE13`).
   - Therefore, for **70 cm bench testing (`440.850 MHz`)**, **Chip 1 is the transmitter** (`AF_OUT = Mute`) and **Chip 0 is the idle mic codec** (`REG_30 = 0x0306`, `AF_OUT = Normal`).
2. **Zero SPI bus contention during TX:**
   - Both BK4829s share bit-banged SPI (`PE10` CLK, `PE11` DATA). Once Chip 0 is configured into `REG_30 = 0x0306`, **never touch Chip 0 SPI while keyed** — the entire SPI bus stays dedicated to Chip 1's `REG_40` carrier-frequency stream (`6–8 kHz`), while `ADC1` DMA reads `PA2` in the background and `DAC2` (`PA5`) drives the PA envelope.
3. **`PB8` internal-mic mute quirk:**
   - Driving `PB8` (speaker amp enable 0) HIGH silences the internal electret mic. Drive **`PB8 = 0`** (and keep the second speaker amp off) whenever capturing the internal mic, including during remote/USB-triggered tests.
4. **Zero-RF guarantee in codec mode:**
   - `REG_30 = 0x0306` enables **only** AF DAC (bit 9), bit 8, MIC ADC (bit 2), and TX DSP (bit 1). The VCO, PLL, PA, and RX front end remain powered down, and all TX path selects (`PE7`, `PB1`, `PE14`) stay low.

---

## 2. Step-by-Step Bring-Up Plan (for Claude)

Steps 1–3 are **strictly zero-RF / receive-only** and can be tested safely under `radios/rt950/port/rx-only.patch` before ever enabling TX. Telemetry goes out over `UART4` (`PC10` TX, `115200` baud, already set up in `radios/rt950/port/jm_glue.c`).

### Step 1 — Verify `EARO -> PA2 (ADC1_IN2)` on RX Audio (Zero TX)

Goal: confirm the AT32F403A `ADC1` CH2 capture path works cleanly on known RF receive audio before testing the codec bridge.

1. Configure `PA2` as analog input and initialize `ADC1` channel 2 with a fast sample time (`28.5` cycles ≈ `4.1 µs` at a 10 MHz ADC clock — `EARO` is a low-impedance buffered AF output).
2. Trigger conversions at `6 kHz` or `8 kHz` (`TIM4`/`TIM6` + circular DMA ping-pong, or a short polled burst for the first smoke test).
3. Tune **Chip 1** to `440.850 MHz` with Pluto transmitting a `1 kHz` FM tone; set Chip 1 `REG_47` = Normal AF out, **Chip 0** `REG_47` = Mute, speaker muted.
4. Log `PA2` mean, min, max, RMS, and `1 kHz` Goertzel amplitude over `UART4`.

*Pass criterion:* Clean `1 kHz` tone centered near mid-scale (`~2048` of `4095`); drops to noise floor when Chip 1 writes `REG_47 = AF_MUTE`.

---

### Step 2 — Bonus Zero-Cable Electrical Loopback (`DAC1 -> PC12 -> Idle BK4829 -> PA2`, Zero RF)

Goal: verify the idle BK4829 `REG_30 = 0x0306` mic codec end-to-end **deterministically with zero cables, zero speaker/mic acoustic setup, and zero RF**, and characterize the exact analog+codec transfer function.

Why this works: `PC12` is the RT-950 Pro's APRS TX audio switch (already whitelisted in `RX_PINS` at `radios/rt950/port/jm_glue.c:235`), which routes the MCU's **`DAC1` (`PA4`)** directly onto the shared BK4829 microphone line (the same board path measured in [rt950-characteristics.md](rt950-characteristics.md)). Driving `PC12 = 1` lets the MCU inject precision tones, sweeps, two-tone pairs, or prerecorded voice clips from `DAC1` straight into the idle BK4829's mic ADC -> AF DAC -> `EARO` -> `PA2` (`ADC1_IN2`).

**Setup:**
1. Put **Chip 1** in standby (`REG_30 = 0x0000`, `REG_47 = AF_MUTE`), keep TX selects (`PE7`, `PB1`, `PE14`) low and `DAC2` (`PA5`) at `0 V`.
2. Configure **Chip 0** (`PE8`) as the zero-RF codec:
   - Wake Chip 0 (ensure its LDO is on and settled, `>= 15 ms`).
   - Clear `REG_30 = 0x0000`, `REG_70 = 0x0000`, `REG_51 = 0x0000` (all tones/subtones off).
   - Set `REG_47` = Normal AF out (unmuted onto shared `EARO`).
   - Set `REG_48 = 0xB2BF` (clean stock AF gain; also test `0xB3FF` for `+8 dB`).
   - Set `REG_7D = 0x3F` (max mic sensitivity, `+31.5 dB`; step down if `DAC1` clips).
   - Write **`REG_30 = 0x0306`**.
3. Drive `PB8 = 0` (internal mic unmuted / speaker amp 0 off) and amp 1 off.
4. Drive **`PC12 = 1`** and synthesize a `1 kHz` sine (or swept tone `200 Hz–3.5 kHz`) on `DAC1` (`PA4`).
5. Capture `PA2` (`ADC1_IN2`) continuously while toggling:
   - Control A: `PC12 = 1`, `REG_30 = 0x0306` -> tone present on `PA2`.
   - Control B: `PC12 = 0` -> tone drops to room-mic floor.
   - Control C: `REG_30 = 0x0000` -> `PA2` drops flat.

**Measurements to record:**
- Tone amplitude, THD/purity, DC midpoint, and noise floor on `PA2`.
- Frequency response `200 Hz–3.5 kHz` (confirm whether the BK4829's `300–3000 Hz` TX voice filter is active on this loopback, and test whether `REG_2B` or `REG_47<0>` widens/flattens it).
- End-to-end group delay (`DAC1` -> `PA2`) in samples.
- Confirm on the bench Pluto that **zero RF** is emitted during the entire loopback test.

**Ongoing bench value:** Once working, this zero-cable loopback lets hamlet run **100% automated, hands-free closed-loop tests** of the full RT-950 live voice chain (`DAC1` synthetic speech / two-tone pairs -> `PC12` -> Chip 0 codec -> `PA2` `ADC1` -> `c/common/ssb_polar.c` + APC-CESSB -> Chip 1 `REG_40` + `DAC2` TX -> Pluto IQ) without needing anyone to talk into the radio or play audio from an external speaker!

---

### Step 3 — Live Acoustic Microphone Capture (`PC12 = 0`, `PE1 = 0`, `PB8 = 0`, Zero RF)

Goal: confirm live acoustic voice capture from the internal electret mic (and optionally an accessory mic) with clean SNR and headroom.

1. Stop `DAC1` and drive **`PC12 = 0`** (disconnect `DAC1` from the mic line).
2. Set **`PE1 = 0`** (internal mic; `PE1 = 1` selects accessory speaker-mic) and verify **`PB8 = 0`**.
3. Keep Chip 0 in `REG_30 = 0x0306` (`AF_OUT = Normal`) and Chip 1 `AF_OUT = Mute`.
4. Play a `1 kHz` acoustic tone from the bench IC-7100 speaker (or speak into the radio):
   - Sweep `REG_7D` (`0, 16, 32, 48, 63`) and `REG_48` (`0xB2BF` vs. `0xB3FF`).
   - Test `REG_19` bit 15 (`0` vs. `1`) to check whether the BK4829's mic AGC engages on this path (on the K6 it stayed out of the loop; [k6-mic-probe.md](k6-mic-probe.md)).
   - Toggle `PB8 = 1` vs. `0` once to confirm the expected internal-mic mute behavior on Jeff's hardware revision (`RT950Pro-Ver1.00`).
5. Dump 2–3 s of raw `8 kHz` PCM over `UART4` and inspect on host (SNR, voice clarity, clipping margin, absence of SPI/LCD digital whine).

*Pass criterion:* Clean, intelligible speech and strong `1 kHz` acoustic tone on `PA2` with `>= 20 dB` voice-to-floor SNR and `< 1%` clipping at normal speaking volume.

---

### Step 4 — Full-Duplex Coexistence (`Chip 0` Mic Codec + `Chip 1` 70 cm Polar SSB TX)

Only after Steps 1–3 pass (requires TX-enabled build, 70 cm `440.850 MHz`, AG7EW ident, low PA power first):

1. Start **Chip 0** in `REG_30 = 0x0306` (`AF_OUT = Normal`), `PB8 = 0`, `PE1 = 0` (or `PC12 = 1` for automated zero-cable loopback voice/two-tone input!).
2. Start `ADC1` CH2 (`PA2`) circular DMA at `6–8 kHz`.
3. Key **Chip 1** on `440.850 MHz` with `REG_47 = AF_MUTE`, `REG_40` direct carrier frequency modulation, and `DAC2` (`PA5`) PA envelope — **making zero SPI calls to Chip 0 while keyed**.
4. **Coexistence sanity check first:** transmit a steady low-power carrier on Chip 1 while recording `PA2` from Chip 0 (quiet room) to check for RF-into-mic pickup, PA supply ripple on `EARO`, or SPI-clock bleed.
5. **Live polar SSB TX:** feed `PA2` DMA half-buffers straight into Blowfang's clean-room MIT polar modulator (`c/common/ssb_polar.c`, [rt950-polar-sim.md](rt950-polar-sim.md)) plus online APC-CESSB, bench-measured PA AM-AM LUT, and discrete inverse-RC lead DPD — starting with Step 2's zero-cable `DAC1 -> PC12` two-tone and speech loopback before moving to live acoustic speech.
