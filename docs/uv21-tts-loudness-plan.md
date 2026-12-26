# UV-21 Pro Sotto-Micro TTS Loudness Plan

*2026-12-26. Built on `blowfang@3d296e4` (PR #632 `REG_30 = 0` + PR #634 `tts_cut.h`), cross-checked against decrypted Baofeng AT32F421 stock firmware (`5RH_NRF_V0.13_231121.BF`, `amoxu/Baofeng-UV-5RM-5RH-RE`), Baofeng's public K6 C source (`cnt7/BAOFENG-UV-K6-Firmware`), and Tyler's `tcarwash/flux_radio` (`2f5ac7f`).*

---

## 1. Ground Truth from Stock Firmware & `flux_radio`

### Stock Baofeng Spoken-Menu Path (Disassembled `5RH_NRF` + K6 `VoiceBroadcast.c`)

When playing a spoken menu prompt (SPI `0x000CFF80` / `0x000D0000`), stock Baofeng firmware does **not** use any hidden hardware gain register or alternate audio routing mux:

1. **RF chip (`5RH_NRF` `0x08008162 → 0x08009bb8`, K6 `DevFD6818.c:878`):** Calls `Rfic_RxTxOnOffSetup(RFIC_IDLE)` → writes **`REG_30 = 0x0000`**, waits 30 ms, enables the speaker amplifier (`PB2` on UV-21 / `PB7` on 5RH — binary GPIO on/off), and restores `REG_30 = 0xBFF1` after. **PR #632 already matches stock here.**
2. **Why RX / MON / Beeps are still far louder than `PA11` PWM:**
   - **Beeps don't use `PA11` PWM.** `Beep.c` drives the RF chip's internal tone generator (`REG_30 = 0x0302`, `REG_70–72`) out `AF_OUT` through a **`2.2 kΩ`** series resistor into `VOICE_IN`.
   - **`PA11` PWM (`3.3 Vpp` max) is padded by `~31.4 kΩ`** (`4.7 kΩ / 3.9 nF` → `4.7 kΩ / 22 nF` → `22 kΩ / 1 µF` into `VOICE_IN`, schematic `BF_K6_Plus_Open_V1.1`, `docs/k6-receiver.md`). That is a hard analog voltage ceiling on `PA11`.
   - **`blowfang`'s RX audio (`REG_48`) is ~10 dB hotter than stock:** `radios/uv21/base/bk.c:62` initializes `REG_48 = 0xB3FF` (**gain 63/63, max**), whereas stock (`5RH_NRF` `0x08009d40`, `DevFD6818.c:1060`) writes `0x8000 | (volData << 4) | DAC_GAIN` using the calibration byte (`volData` default 25, max 31 — ~38/63). Because `REG_48` is pegged at 63/63, turning the volume knob up for TTS makes RX/MON blast ~10 dB louder than stock.
3. **Two small hardware details in stock that `uv21_sotto.c` leaves on the table:**
   - **`PA11` drive strength (`GPIOA_ODRVR`):** Stock `5RH_NRF` (`0x08007fb4 → 0x08006300`) sets `GPIOA_ODRVR[23:22] = 0b10` (stronger drive) on `PA11`; `uv21_sotto.c` leaves `GPIOA_ODRVR` (`0x48000008`) at reset `0b00`.
   - **PWM rail headroom:** Stock maps 12-bit IMA-ADPCM `[-2048..+2047]` to `[0..2047]` out of `T_PR = 2200` (5RH, 93% rail) or `2000` (K6, 100% rail). `tts_cut.h` caps at `TC_PEAK = 29000` (`-1.1 dBFS` = 88.5%). Raising `TC_PEAK` to `32400` (`-0.1 dBFS`) gives an immediate free **+1.0 dB**.

### Audit of `tcarwash/flux_radio` (`2f5ac7f`)

- No extra PWM or speaker loudness tricks beyond `blowfang`. Its UV-21 overlay (`radios/uv21-reference/lean-overlay.py`) builds with `sotto=False`, `apply-action-beep.py` uses the RF chip's internal tone generator (`REG_70–72`), and its K6 `pwm_audio` / `spksweep` / `midi` share the exact same 48 kHz `TIM1_CH4` path.
- `docs/k6-receiver.md` documents `spksweep`'s measured speaker response (`250 Hz: -20 dB`, `400 Hz: -7 dB`, `630 Hz–4 kHz: ±3 dB` with a `4–7 dB` dip at `1.6–2 kHz`).

---

## 2. Why `tts_cut.h` Still Leaves +3.4 to +6.2 dB on the Table

Under the fixed `3.3 Vpp` / `31.4 kΩ` hardware ceiling, perceived loudness is **active RMS per peak volt** (minimizing crest factor cleanly).

Simulated on PR #634's exact `radios/uv21/mod/voicecut_clip.h` (`"four four zero"`), modeling both the `1.54 kHz` RC pole (`4.7 kΩ / 22 nF`) and a `450 Hz` speaker acoustic roll-off:

- Sotto's `FX_FAST_SYNTH` uses a **zero-phase cosine wavetable**, so all harmonics peak simultaneously at `θ = 0` on every pitch pulse — giving raw Sotto-Micro a **14.1 dB crest factor** (`-14.8 dBFS` active RMS).
- `tts_cut.h`'s zero-attack, **64 ms-release** (`env >> 9`) peak detector clamps gain down for 64 ms on every 1-sample glottal spike, leaving PR #634 at **`-9.6 dBFS` active RMS** (`-13.1 dB` post-RC+speaker).
- **Pre-emphasis to undo the `1.54 kHz` RC pole does NOT help loudness:** simulating `1 - 0.45 z⁻¹` / `1 - 0.65 z⁻¹` *reduced* post-RC+speaker RMS by `-0.4` to `-0.9 dB` because boosted sibilants hit the peak ceiling and force the limiter to pull vowels down. **Skip pre-emphasis.**

### What Does Work (Verified in Exact Q15 Integer Math on `voicecut_clip.h`)

1. **4-stage 1st-order All-Pass Phase Rotator (`c = 0.55`, `C_Q15 = 18022`):**
   - Classic AM/SSB broadcast voice-processor stage: flat `0 dB` magnitude response, **zero clipping, zero harmonic distortion, zero timbre change**.
   - Disperses the coherent phase-0 glottal spikes so crest factor drops by `1.5 dB` *before* the compressor sees the signal.
2. **Full-rail ceiling (`TC_PEAK = 32400`, `-0.1 dBFS`) + faster release (`env >> 7`, 16 ms instead of 64 ms; `gmax = 2896`, 21 dB):**
   - Adds **+3.4 dB** post-RC+speaker RMS over PR #634 with **zero clipping**.
3. **Optional gentle cubic soft-clip (`y = 1.5·(z - z³/3)` at `1.3×`–`1.6×` drive) *after* 300 Hz HPF + 4× all-pass:**
   - PR #628 sounded distorted because it clipped the raw bass-heavy, spiky zero-phase waveform (heavy bass-to-formant IM distortion). Soft-clipping *after* bass cut + phase rotation hits far fewer peaks and avoids bass IM, adding another **+2.3 to +2.8 dB** (`+5.7` to `+6.2 dB` total over PR #634).

| Step | Chain (exact Q15/Q14 integer arithmetic) | Peak (dBFS) | Active PWM RMS | Crest (dB) | Post-RC + Spk RMS | vs. PR #634 |
|---|---|---:|---:|---:|---:|---:|
| 1 (`NOW`) | PR #634 `tts_cut.h` (`300HP + pk=29000 + >>9 + 18dB`) | -1.1 | -9.6 | 8.6 | -13.1 | 0.0 dB |
| 2 (`ROTATE`) | `300HP + 4×AllPass(0.55) + pk=32400 + >>9 + 18dB` **(0 clip)** | -0.1 | -7.2 | 7.1 | -10.5 | **+2.6 dB** |
| 3 (`FAST`) | Step 2 + `16 ms` release (`>>7`) + `21 dB` max **(0 clip)** | -0.1 | -6.3 | 6.2 | -9.7 | **+3.4 dB** |
| 4 (`SOFT13`) | Step 3 + gentle cubic soft-clip (`1.3×`, `drive_q8 = 333`) | -0.1 | -3.7 | 3.6 | -7.4 | **+5.7 dB** |
| 5 (`SOFT16`) | Step 3 + gentle cubic soft-clip (`1.6×`, `drive_q8 = 410`) | -0.1 | -3.1 | 3.0 | -6.9 | **+6.2 dB** |

*(All intermediate values verified strictly within `int32_t`: max all-pass state = `22,209`, `18022 * 44418 < 2^30`, `z * z < 2^30`.)*

---

## 3. Concrete Action Plan for Claude

### Step A — RAM A/B Listening Module (`radios/uv21/mod/voicecut2.c`, no reflash)

Clone `radios/uv21/mod/voicecut.c` (same `voicecut_clip.h`, same `REG_30 = 0` / PTT-armed harness, zero flash writes) to A/B the 5 steps above so Jeff can pick the loudest clean step by ear.

Reference exact integer C kernel (100% 32-bit outside the existing Butterworth biquad):

```c
#define AP_C_Q15 18022  /* round(0.55 * 32768) */

typedef struct {
  int32_t x1, x2, y1, y2;        /* 300 Hz Butterworth HPF (tts_cut.h) */
  int32_t apx[4], apy[4];        /* 4-stage 1st-order all-pass phase rotator */
  int32_t env;                   /* peak follower */
} tts_loud_t;

static inline int32_t tts_loud_step(tts_loud_t *c, int32_t x,
                                    int use_ap, int32_t peak, int rel_shift,
                                    int32_t gmax_q8, int32_t clip_drive_q8) {
  /* 1. 300 Hz 2nd-order Butterworth HPF (same as tts_cut.h) */
  int64_t acc = (int64_t)13868 * x - (int64_t)27737 * c->x1 + (int64_t)13868 * c->x2
                + (int64_t)27348 * c->y1 - (int64_t)11741 * c->y2;
  int32_t v = (int32_t)(acc >> 14);
  c->x2 = c->x1, c->x1 = x, c->y2 = c->y1, c->y1 = v;

  /* 2. 4-stage all-pass phase rotator: y[n] = c*(y[n-1] - x[n]) + x[n-1] */
  if (use_ap) {
    for (int k = 0; k < 4; k++) {
      int32_t ny = ((AP_C_Q15 * (c->apy[k] - v)) >> 15) + c->apx[k];
      c->apx[k] = v;
      c->apy[k] = ny;
      v = ny;
    }
  }

  /* 3. Post-HPF makeup + peak-riding AGC */
  v = (v * 317) >> 8;
  int32_t a = v < 0 ? -v : v;
  int32_t e = c->env - (c->env >> rel_shift);
  if (a > e) e = a;
  c->env = e;
  int32_t thr = (peak * 256) / gmax_q8;
  int32_t g = e > thr ? (peak * 256) / e : gmax_q8;
  v = (v * g) >> 8;

  /* 4. Optional post-rotator cubic soft-clip: y = 1.5 * (z - z^3 / 3) */
  if (clip_drive_q8) {
    int32_t z = (v * clip_drive_q8) >> 8;
    if (z > 32767) z = 32767;
    else if (z < -32767) z = -32767;
    int32_t z2 = (z * z) >> 15;
    int32_t z3 = (z2 * z) >> 15;
    int32_t sc = (3 * z - z3) >> 1;   /* in [-32767, +32767] */
    v = (sc * peak) >> 15;
  }
  return v;
}
```

- Run on bench with Jeff listening, cable out, same PTT trigger as `voicecut`.
- Once Jeff picks a step (expected: Step 3 if strict zero-clipping, or Step 4 for maximum punch), fold only that chosen step into `radios/uv21/sotto/tts_cut.h` (~120 B flash, 40 B stack — `uv21_tts_hash` stays untouched because it hashes before `tts_cut`).

### Step B — Match Stock `PA11` Drive Strength (`radios/uv21/sotto/uv21_sotto.c`)

In `pwm_start()` / `pwm_stop()` (saving and restoring `GPIOA_ODRVR` alongside `GPIOA_CFGR` and `GPIOA_MUXH`):

```c
#define GPIOA_ODRVR REG(0x48000008u)
/* in pwm_start: */
GPIOA_ODRVR = (GPIOA_ODRVR & ~(3u << 22)) | (2u << 22); /* stronger drive, matches stock 5RH */
/* in pwm_stop: */
GPIOA_ODRVR = (GPIOA_ODRVR & ~(3u << 22)) | (odrvr0 & (3u << 22));
```

### Step C — Re-balance RX Audio (`REG_48`) Toward Stock (`radios/uv21/base/bk.c` & `main.c`)

- Currently `bk.c:62` writes `{0x48, 0xB3FF}` (63/63 max gain) and never applies `cal.audio[3]` on receive (only in `bk_rf_off()`!).
- Stock `5RH_NRF` (`0x08009d40`) and K6 `DevFD6818.c:1060` write `0x8000 | ((volData & 0x3F) << 4) | 15` (with `volData = cal.factory ? cal.audio[3] : 25`, or ~38/63 `0xB26F` as measured on stock UV-21).
- Apply stock's `REG_48` volume word after `nor_read_calibration()` (or make it an A/B check alongside Step A) so RX/MON static and Sotto-Micro TTS sit at matched loudness on the same physical volume knob position.
- Note: check `tests/test_uv21_base.py` if `init_b` is asserted write-for-write; applying the calibrated `REG_48` in `main.c` after `nor_read_calibration()` (or updating the expected `REG_48` test) keeps boot parity clean.
