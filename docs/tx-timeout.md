# The transmit timeout, on every radio

Jeff, 2026-12-24: "transmission length should be checked as a timeout timer in the Preference
module for all radios". One preference, `PREF_TOT` (`c/common/prefs.h`), says how long one
key-up may last. The SETTINGS app shows it as TX TIMEOUT: 15, 30, 45, 60, 90 or 120 seconds.
It has no "off", and nothing goes past 2 minutes (a WSPR frame is 110.6 s).

- The value is in 15 s steps, 1-8: the unit of Aura's own timeout byte on the K6, so its
  settings record needs no new place.
- The base image enforces it in its transmit call, not the module, so every module is held to
  it. Modules read it with `setting(PREF_TOT, -1, 0)` (`KM_SET_TOT` on the K6).
- An image without it answers -1, and SETTINGS leaves the row out.
- A module that hangs while keyed is still ended by the watchdog.

| Radio | Limit before | With the preference | Status |
| --- | --- | --- | --- |
| UV-5R Mini | 10 s, fixed | default 30 s; a longer ask is cut at the timeout | on the radio since 2026-12-25 (system image 16): `mod/totprobe.c`, asking 130 s, was cut at 30.03 s |
| UV-K6 | 2 min, fixed | default 2 min (WSPR); set lower, a longer ask is refused before it keys, so no over loses the CW ID at its end | on the radio since 2026-12-25 (PR #612's base, c55aa22): `c/k6/mod/totk6.c` at 15 s had its 20 s ask refused, and its 6 s ask cut at 6.000 s (5.98 s of carrier on the Pluto, then nothing); an SSB over through the player, asked 7 s, was cut at 7 s and the module carried on (run k6-usbtrx-tot-a) |
| MD-UV380 | 3 min, fixed (`TOT_MS` in `firmware/uv380-openrtx/uv380-blowfang.patch`) | takes the preference when its image gets the shared preferences | planned |
| RT-950 Pro | the SURF image does not transmit | with its first transmitter | planned |
| UV-21 Pro | the base does not transmit | with its first transmitter | planned |
| UV-32 | the base does not transmit | with its first transmitter | planned |

For a radio that gets it next: include `c/common/prefs.h`, keep the byte in the radio's own
settings record (0xFF or out of range reads as the default), check `pref_ok(PREF_TOT, v)`, hold
the transmit call to `v * PREF_TOT_UNIT_S` seconds, and add the row (`PM_TOT`, `PM_TOT_S` in
`c/common/prefs_menu.h`) to its SETTINGS.
