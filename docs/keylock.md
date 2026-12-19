# The global keypad lock

Jeff, 2026-12-15: a keypad lock in the base firmware of every blowfang radio, not a module.
2026-12-16: "let's make a global unlock by holding the asterisk button for three seconds, and we
can plan a per-model change to this default."

## The default (every radio)

- Hold `*` on its own for 3 s: the keypad locks. Hold it 3 s again: it unlocks.
- The gesture works on every screen of the base image and while a RAM module runs, so no module
  can trap the radio behind a lock.
- While locked, every keypad key is dropped, side keys included (on the K6 side key 1 reruns the
  last module, which may transmit). A key pressed while locked shows how to unlock.
- PTT and the power switch or knob are not keypad keys and always work.
- A module's key checks read "no key" while locked.
- The keys of the gesture never reach the screen under it: from the moment the lock flips until
  every key is up, everything is dropped, the last release too.
- A chord (`*` with another key) never locks or unlocks.
- The lock lives in RAM: every boot starts unlocked, so a power cycle is always a way out.
- The flip prints `K6 KEYLOCK locked` or `unlocked` (each radio its own prefix) on the cable.

## The shared part

`c/common/keylock.h` and `keylock.c` (MIT): a state machine with no clock or keypad of its own.
The base image calls `keylock_poll(&k, now_ms, lock_key_down, other_key_down)` on every keypad
scan and acts on the bits it returns:

- `KEYLOCK_LOCKED`: the keypad is locked
- `KEYLOCK_DROP`: drop this scan's key events
- `KEYLOCK_FLIP`: the lock flipped on this call (show it)

`keylock_init(&k, hold_ms)` is the per-model hook for the hold time (0 takes `KEYLOCK_HOLD_MS`,
3000). Which key is the lock key, which keys pass while locked, and how the lock shows are the
radio adapter's choices. Host test: `tests/test_k6_keylock.py` (on `c/common/keylock_host.c`).

## Per-model plan

Each radio gets the lock in its next base flash; none of them needs a flash for the lock alone.

| Radio | Base image | Lock key | Hold | Passes while locked | Status |
| --- | --- | --- | --- | --- | --- |
| UV-K6 | `radios/k6/fw` (Rust, calls the C core) | `*` | 3 s | nothing (PTT is no key) | built in this change |
| UV-21 Pro | `radios/uv21/base` (C) | `*` | 3 s | nothing | next base flash |
| UV-32 | `radios/uv32/base` (C) | `*` | 3 s | nothing | next base flash |
| UV-5R Mini | `radios/uv5rmini/system` (C) | `*` (STAR) | 3 s | nothing | system image 11 (with SSB stage 2b): the PTTs pass; `BFSY 11 keylock locked/unlocked` on the cable; `LOCKED *3S` on the home screen |
| RT-950 Pro | `radios/rt950` SURF image (C) | `*` | 3 s | nothing | next SURF image |
| MD-UV380 | `firmware/uv380-openrtx` (OpenRTX, C) | `*` | 3 s | nothing | next image |

Notes per radio, for the thread that builds each one:

- **UV-K6**: `radios/k6/fw/src/app/keylock.rs` is the adapter. Its keypad scan reports one key at
  a time (the first it reaches), so a chord shows as one key; that is enough to keep a chord
  from locking. A module's `key_down` and `key_poll` read "no key" while locked, and only then
  run the full scan (about 60 us, only while a key is down) that times the unlock. Locking from
  inside a module is not offered: a K6 module's key check is its way out, so the first press
  ends it. The note is drawn over the top row for 2 s in the voice + EXPLORE image (and the
  pager screen of the others).
- **UV-21 Pro**: `base/keys.c` already queues press, single, long, repeat and release events the
  same way as the K6; the gate goes between the scan and the queue. SURF's short `*` (SQL and
  monitor cycling, port 20) is untouched, since a 3 s hold fires no single `*`.
- **UV-32**: `base/keys.c` reads one key at a time and calls more than one "nothing", so
  `other_down` is that case. Its matrix is from the WaveX notes, not yet confirmed key by key on
  our radio: check `*` on the bring-up image's key watch first.
- **UV-5R Mini**: our system image scans in `system/main.c` (`key_scan`, `key_down`,
  `key_up`); the module API's key calls get the same "no key" gate as the K6. The stock N39
  firmware's own auto-lock (`LOCKED: HOLD *`) is not ours and stays as it is.
- **RT-950 Pro**: the SURF glue maps the keypad onto SURF's key codes (`src/rt_api.h`); the gate
  goes in the glue, before `surf2.c` sees a key. In SURF's TUNE editor `*` types the decimal
  point: a short press, so the 3 s hold doesn't collide.
- **MD-UV380**: OpenRTX has a keyboard driver and UI of its own; the gate goes in our UI glue
  where it reads the keyboard. Check first whether OpenRTX's own lock is in our build, and if so
  map it to this gesture rather than carrying two locks.

Possible per-model changes to the default (none chosen yet, each Jeff's call):

- a shorter or longer hold on a radio whose `*` is hard to reach or easy to lean on
- another lock key on a radio whose `*` has a held meaning of its own
- letting the side keys through on a radio where they only change volume or the light
- an auto-lock after some idle time: chosen, see below

## Auto-lock (K6 level 18)

Jeff, 2026-12-18 (PigAlarm road test): "the device should automatically lock the keypad again
ten seconds later if no menu key is pressed". 2026-12-19: on/off and the seconds belong in the
settings, headed AUTO LOCK, and "regardless of the Key Lock settings, holding * should always
toggle the Key Lock".

- The shared state machine has it: `keylock_auto(k, now_ms, ms)` arms it, and `keylock_poll`
  locks once no key has been down for `ms` while unlocked (bits `KEYLOCK_FLIP | KEYLOCK_AUTO`).
  `ms` 0 turns it off. The hold gesture works the same with it on or off.
- K6: the seconds sit in Aura's settings record, byte 4 (`key_auto_lock`, Aura's keyAutoLock,
  which no pager image used): 0 never chosen = the default 10 s, 255 off, else seconds (5-120).
  The SETTINGS module's AUTO LOCK line offers OFF, 5, 10, 15, 30 and 60 s (module API
  `setting(KM_SET_LOCK, s, save)`, level 18). The serial line reads `K6 KEYLOCK locked auto`.
- Under a RAM module the lock now runs in the module's key checks whether locked or not, so
  the hold locks there too and the auto-lock counts the module's keys.
- Boot starts unlocked; with the auto-lock on, the keypad locks after the first idle stretch.
- Mini (system image 14): the same auto-lock, its seconds in the Mini's preferences record
  (slot 0's second sector of the settings flash, `system/store.c` `store_prefs`), default 10 s,
  set by the Mini's SETTINGS app through the module call `setting(PREF_LOCK, ...)`
  (`c/common/prefs.h`; the menu is `c/common/prefs_menu.h`, shared with the K6's SETTINGS).
- Mini (system image 15): a key the lock drops still wakes a dark screen: it stops the idle
  clock's SAVER app, and modules see it as `MM_KEY_LOCKED` (never to act on). The lock stays.
