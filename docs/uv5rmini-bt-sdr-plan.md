# UV-5R Mini: AC695N Bluetooth transceiver as a 13 cm / 2.4 GHz SDR test plan

*2026-12-11. Follow-up investigation after the AC695N FM receiver SDR work ([uv5rmini-fm-receiver.md](uv5rmini-fm-receiver.md), [uv5rmini-fm-range-plan.md](uv5rmini-fm-range-plan.md)). Derived from JieLi's `fw-AC63_BT_SDK` `btctrler.a` (`analog.c.o`, `RF.c.o`, `btagc.c.o`, `RF_ble.c.o`). Implemented as a standalone, receive-only RAM module in `radios/uv5rmini/mod/btsdrprobe.c` (`BT_MODE` 1 to 4).*

## Hardware clues from `btctrler.a` (`br23` / AC695N)

Unlike the AC695N's FM broadcast block (which reaches 65–194 MHz + 1.25 m by stray PCB coupling to the BK4829 path), the chip's Bluetooth transceiver is a full **quadrature zero-IF / low-IF** front end wired directly to a **2.4 GHz PCB antenna** on the UV-5R Mini. Disassembling `btctrler.a` reveals four direct SDR building blocks:

1. **Raw RX-ADC → RAM DMA engine (`0x1CFCB4` / `0x1CFCB8`):** In `analog.c.o:btrx_dctrim()`, JieLi captures raw Bluetooth RX ADC samples directly into a RAM buffer:
   - `0x1CFCB8` (`BT_ADC_DMA_ADR`): 32-bit RAM destination pointer (`int32_t adc_buf[]`).
   - `0x1CFCB4` (`BT_ADC_DMA_CON`): bits `[31:16]` hold a 16-bit word count (`0x00400000` = 64 words; software polls `reg > 0xFFFF` until done), and bits `[15:0]` select the channel (`0` = **I**, `1` = **Q**). Each 32-bit word packs two signed 16-bit samples (`low16`, `high16`).
   - Unknowns to probe: exact sample rate, maximum burst length, whether any bit in `0x1CFCB4[15:0]` (or `0x1CFC00..0x1CFC28`) selects **interleaved `(I, Q)`** (analogous to `HF_CON1` bit 1 on the FM block), and whether `0x1CFCB4` stays clocked when the LNA + mixer are live on the antenna.
2. **A 128-bank second VCO (`VCO2`) with its own PLL window comparator:**
   - `WLA_CON11[28:22]` (`0x1E192C`) selects a **7-bit VCO2 capacitor bank (`0..127`)**, and `WLA_CON30[2:1]` (`0x1E1978`) is its PLL window comparator (enabled by `WLA_CON10` bit 5 `0x20`, cleared on exit; `0` = locked, `2` = target below bank window, `1` = target above bank window — identical to `WLA_CON30[6:5]` on the FM VCO).
   - JieLi's `bta_pll_bank_scan()` only scans **31 banks** around 2402–2480 MHz in integer-N scan mode (`WLA_CON12[7:0] = f_MHz - 2321`, covering `2321–2576 MHz`).
   - In fractional-N mode (`WLA_CON11 = (bank << 22) | 0x6526`, `WLA_CON12 = (N << 18) | 0x0377`, `WLA_CON13 = frac & 0xFFFFFF`), `f_LO = (N + frac / 2^24) * 24 MHz` (`VCO2 = 2 * f_LO` from the 48 MHz reference, ~1.43 Hz resolution), which can probe well outside `2321–2576 MHz` across all 128 banks.
3. **Direct manual analog control (`WLA_CON20 = 0`):** `RF_analog_init(0)` clears `WLA_CON20 (0x1E1950)` so software controls `WLA_CON0..13` directly without running the BLE/BR-EDR baseband sequencer. Comparing `bt_analog_part_init()` vs. `btrx_dctrim()` shows `btrx_dctrim()` clears `WLA_CON2` bit 24 (`0x01000000`) and `WLA_CON1` bit 19 (`0x00080000`) to mute the LNA for DC calibration, while leaving `WLA_CON2` bit 24 set keeps the RF front end enabled. `close_zeroif()` toggles `0x1CFC24` bit 31 and `0x1CFC50` bit 6 to switch zero-IF / low-IF mode.
4. **Live hardware RSSI / AGC readout (`0x1CFD8C`):** `analog_rx_control()` reads signal power in `[5:0]` and AGC index in `[13:8]` (mapped via `agc_dbm_tlb[33]`), enabling a fast 2.4 GHz / 13 cm spectrum sweep alongside raw ADC snapshots.

## Part 97 legal and bench constraints

- **Module is strictly receive-only:** `btsdrprobe.c` never enables the BT TX PA, TX DAC, or single-carrier transmit path. It links **no** JieLi BT/FM libraries (`--jl-lib` is not required), saves/restores `ANA_WLA_CON8` (`11/11` crystal caps), shuts BT RF down via `bt_rf_close()`'s register sequence, and returns cleanly (`0`) without requiring a watchdog reset.
- **Trial 1 and Trial 4 require zero RF transmissions** (purely internal PLL/DMA characterization and passive 2.4 GHz spectrum listening).
- **Trials 2 and 3 (Pluto CW marker) stay strictly inside US FCC Part 97 amateur spectrum:**
  - Use **`2405.000 MHz`** (default `BT_LISTEN_KHZ=2405000u`), which lies inside the US **13 cm Primary Amateur allocation (`2390–2417 MHz`, 47 CFR § 97.301 / § 97.303)**, inside Bluetooth's normal `2402–2480 MHz` front-end passband, and clear of BLE advertising channels (`2402`, `2426`, `2480 MHz`).
  - Because `2405.000 MHz` is outside the bench's standing 70 cm / 2 m / 1.25 m channels, any Pluto transmission **requires an explicit entry in `tools/bench_jeff_ok.py`** (job id, frequency, expiry date, `gain_max <= -30.0`), a whole-bench claim, and **station identification (`AG7EW` CW ID first and last per 47 CFR § 97.119)**.
  - **Never transmit outside US Part 97 amateur bands:** do not transmit on `2450–2483.5 MHz` (non-amateur ISM), `2200–2300 MHz` (S-band), or `2310–2390 MHz` (WCS/SDARS). Any frequency checks outside `2390–2450 MHz` must be receive-only (VCO comparator lock check or passive listening to ambient signals).

## Proposed trials (`radios/uv5rmini/mod/btsdrprobe.c`)

Build with plain `tools/mini_mod.py build radios/uv5rmini/mod/btsdrprobe.c -D BT_MODE=<1..4>` (no `--jl-lib` flags required). Common options: `BT_START_S` (startup delay in seconds for a bench Pluto source, default `0`), `BT_LISTEN_KHZ` (default `2405000u`), `BT_OFF_KHZ` (carrier offset in kHz, default `250`), `BT_RESET_END` (`0` = clean return, `1` = watchdog reset).

### Trial 1 (`BT_MODE=1`): 128-bank VCO2 map + `0x1CFCB4` DMA mechanics & sample rate

**No Pluto transmission required (~10 s run).**

- **Procedure:**
  1. Verify BT PLL window comparator (`WLA_CON30[2:1]`) at `2321`, `2440`, and `2575 MHz` with `WLA_CON10` bit 5 clear vs. set (`bt vc`).
  2. Binary-search all 128 banks (`WLA_CON11[28:22] = 0..127`) in integer-N scan mode (`2321–2576 MHz`, 1 MHz resolution) and log each bank's locked window (`bt vb BANK lo hi cnt vt_lo vt_hi`).
  3. On boundary banks (`0, 1, 15, 16, 48, 80, 112, 127`), binary-search fractional-N mode (`WLA_CON11/12/13`, `f_LO = (N + frac/2^24) * 24 MHz`) across `1800–3000 MHz` (`bt vf BANK lo hi vt_lo vt_hi`) to measure the true physical floor and ceiling of VCO2 beyond `2321–2576 MHz`.
  4. Tune to `2405.000 MHz`, enable `0x1CFCB4`/`0x1CFCB8` RX ADC DMA, and test burst sizes `64, 256, 1024, 4096` words (timing 20 bursts of 1024 words to determine the exact ADC sample rate in kS/s: `bt dma`).
  5. Sweep `0x1CFCB4[15:0]` across values `0..15` and single bits `4..15` (256-word burst with timeout guard), logging min/max/mean/RMS of both `low16` and `high16` halfwords plus their sign-agreement correlation (`bt dm`) to spot candidate simultaneous `(I, Q)` or decimated tap modes.
- **Pass / signal criteria:**
  - `WLA_CON30[2:1]` cleanly reports `2 / 0 / 1` across VCO2's range and maps all 128 banks;
  - `0x1CFCB4` completes DMA bursts into RAM without timing out, giving the exact sample rate and maximum burst length.

### Trial 2 (`BT_MODE=2`): Live-antenna RX enable & Part 97 13 cm carrier detection

**Requires Jeff's `tools/bench_jeff_ok.py` OK for a Part 97 Pluto CW marker at `2405.000 MHz` (`gain <= -30`, CW ID first and last), OR can run passively against ambient 2.4 GHz signals first.**

- **Procedure:**
  1. Scan VCO2 banks (fast binary search) to find a locked bank for `BT_LISTEN_KHZ - BT_OFF_KHZ` (`2404.750 MHz`).
  2. Step through 16 candidate analog/modem RX configurations (`WLA_CON2` bit 24 ON/OFF × `WLA_CON1[19:18]` = `10`/`01`/`11`/`00` × `MDM_24` bit 31 zero-IF ON/OFF), capturing 1024 words (2048 signed 16-bit samples) on both `mode = 0` (I) and `mode = 1` (Q) plus reading `0x1CFD8C` RSSI (`bt rx`).
  3. On each configuration, run a pure-`int32` 64-bin DFT over the captured samples to compute peak bin, peak-to-floor SNR (`snr10`), and DC-removed RMS.
  4. On the best configuration, step the LO across three offsets (`-250`, `+250`, `+500 kHz` around `2405.000 MHz`) (`bt off`) to verify the detected spectral peak moves linearly with the LO (confirming genuine over-the-air 13 cm RF reception, not an internal spur).
- **Pass / signal criteria:** Clear RF tone (> 15 dB over noise floor) in `0x1CFCB4` DMA samples whose DFT bin shifts cleanly across the three LO offsets.

### Trial 3 (`BT_MODE=3`): Simultaneous `(I, Q)` tap hunt & streaming duty-cycle check

**Same Part 97 `2405.000 MHz` Pluto CW marker as Trial 2.**

- **Procedure:**
  1. Lock onto `2405.000 MHz` using the best live-RX configuration from Trial 2 (`-D BT_RX_CFG=<0..15>`).
  2. For each `0x1CFCB4[15:0]` value `0..15` and single bits `4..15`, capture at both `-250 kHz` (`2404.750 MHz`, `+250 kHz` baseband) and `+250 kHz` (`2405.250 MHz`, `-250 kHz` baseband) and evaluate a **complex** 64-bin DFT treating `(low16, high16)` as `(I, Q)` (`bt iq`). True interleaved complex `(I, Q)` produces strong positive-vs-negative image rejection (`+f` peak at `-250 kHz` LO offset, `-f` peak at `+250 kHz` LO offset), whereas real single-channel pairs (`I[n], I[n+1]`) are conjugate-symmetric (`+f` == `-f`).
  3. Benchmark 100 back-to-back 1024-word bursts (`bt rate`) to measure sustained capture rate and inter-burst gap (determining whether the BT block is best suited to a fast 2.4 GHz spectrum analyzer / snapshot FFT or continuous real-time demodulation).
- **Pass / signal criteria:** Either an interleaved complex `(I, Q)` mode with > 15 dB sideband rejection, or quantified real-channel snapshot throughput for a 2.4 GHz / 13 cm panadapter.

### Trial 4 (`BT_MODE=4`): Passive 13 cm / 2.4 GHz spectrum sweep

**No Pluto transmission required (~10 s run).**

- **Procedure:**
  1. Run the 128-bank VCO2 scan, enable the live-RX configuration, and step from `BT_SWEEP_LO` (`2390 MHz`) to `BT_SWEEP_HI` (`2485 MHz`) in `BT_SWEEP_STEP` (`1 MHz`) steps.
  2. At each MHz, capture a 256-word `mode = 0` + `mode = 1` burst and read `0x1CFD8C`, logging `bt sw MHZ bank vt rmsI rmsQ rssi_hex`.
- **Pass / signal criteria:** Clean baseline noise floor across 13 cm (`2390–2450 MHz`) and visible ambient Wi-Fi / BLE activity across `2402–2480 MHz`.

## Recommended bench order

1. **Run 1 (`BT_MODE=1`, ~10 s, no TX):** Zero-risk, receive-only run mapping all 128 VCO2 banks (true MHz floor/ceiling) and confirming `0x1CFCB4` DMA burst timing, sample rate, and channel modes.
2. **Run 2 (`BT_MODE=4`, ~10 s, no TX):** Passive 2390–2485 MHz sweep to see ambient 2.4 GHz traffic and confirm live antenna coupling before keying anything.
3. **Run 3 (`BT_MODE=2`, ~15 s, Part 97 `2405.000 MHz` Pluto marker after `bench_jeff_ok.py` OK):** Confirm live-antenna RX analog bits and verify linear LO tracking on a known 13 cm CW signal.
4. **Run 4 (`BT_MODE=3`, ~15 s, same Part 97 `2405.000 MHz` marker):** Check for simultaneous interleaved `(I, Q)` mode in `0x1CFCB4[15:0]` and measure sustained DMA throughput.
