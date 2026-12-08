# UV-5R Mini: one shared Bluetooth module, and what goes into the base image

Jeff's ask (2026-12-08): with more and more of the Mini's work riding on Bluetooth, make one
separate RAM module that sets up Bluetooth serial, a BLE keyboard and BLE audio, decide which
common parts belong in the base firmware image, and have it reviewed with Gemini.

This is the design. Sizes marked **measured** were linked with the pinned pi32v2-llvm and
fw-AC63_BT_SDK `fdc018d` (CI's versions) from main `31da132`; the rest are labelled as
estimates.

## Where Bluetooth is today

- `radios/uv5rmini/mod/ble.c` (1,976 lines) is the only Bluetooth code: JieLi's LE controller
  (`btctrler.a`, Apache-2.0 bitcode, LTO-trimmed per module) behind our own shim (task queue,
  timers, heap, interrupts, clock), and our own small host (HCI, L2CAP, an ATT server with the
  BLE-KISS service, the 440.850 link behind it with `-D BLE_LINK`). Peripheral only.
- **Measured** module sizes: plain `ble` 44,528 B; `blelink3` (`--level 4 -D BLE_LINK`)
  50,152 B of code, 12,192 B of statics, 27,768 B of the 88 KB arena left.
- A module's code may not pass 64 KB (`tools/mini_mod.py`: the image head holds the length in
  16 bits). A 50 KB module takes about 3.5 minutes to upload at 9600 baud.
- Image 7's own RAM ends at `0x2A8C` (data + bss, **measured**); the arena starts at
  `0x10000`. So about **54 KB of RAM under the arena is unused**, plus about 7.5 KB between the
  arena's end and the stacks.

## What the three uses need

**Measured** cost of the controller roles (same `ble.c`, only the controller's build constants
changed; LTO keeps what they reach):

| Controller build | Module code | Change |
| --- | --- | --- |
| today: advertiser + one peripheral link | 44,528 B | |
| + central, scanner, initiator, two links (`le_roles 0x1f`, `le_hw_nums 2`) | 49,016 B | +4.5 KB |
| + LE encryption | 52,256 B | +3.2 KB |
| + CIS / BIS feature bits | 52,256 B | +0 (only reached through HCI commands our host never sends) |

- **Bluetooth serial** (BLE-KISS today, a Nordic-UART-style service later): what `ble.c` has.
- **BLE keyboard** (the Mini as central and HID-over-GATT host): scanning, connecting, LE
  legacy pairing (Just Works, or a passkey the Mini shows and the user types on the keyboard),
  an ATT client (find service 0x1812, set Protocol Mode 0x2A4E to boot, subscribe to Boot
  Keyboard Input 0x2A22; Report 0x2A4D as fallback), and 8-byte boot reports turned into key
  events. The controller already has what it needs (`ll_hci_scan_*`, `ll_hci_create_conn`,
  `ll_hci_encryption` for the AES that pairing uses, `ll_hci_get_le_rand`,
  `ll_hci_start_encryption`). Estimated host cost 6-10 KB. LE Secure Connections is not needed
  for most keyboards; if one demands it, `crypto_toolbox_Osize.a` in the same SDK carries
  micro-ecc (P-256).
- **BLE audio**: see the audio section below; it is the one part that is not a module-sized job.

Serial + keyboard + the 440 link in one module comes to an estimated 64-68 KB of code: at or over
the 64 KB limit. That limit, the upload time and the unused RAM decide the split.

## The split

The rule that stays (from the Gemini review, and the README's first rule): **the base image must
boot, receive, take cable updates and load modules with Bluetooth absent, never started, or
broken.** Nothing below starts at boot; Bluetooth runs only when a module asks for it.

| Part | Where | Why |
| --- | --- | --- |
| Interrupt gates (icfg bits 8 and 9), the vector table at 0x2BF00, priorities, register/release, everything put back when a module ends | base image | Every module that takes interrupts repeats this today and must restore 64 vectors by hand; the image's own future interrupts would be wiped |
| An interrupt-safe millisecond clock (`system/tick.c` locked, plus a call that touches no SPI, P33 or watchdog) | base image | The 1.4 s clock jump of 2026-12-07; `ble.c` keeps a second clock of its own because of it |
| A "light" poll: watchdog, knob, the cable's stop word; the slow cable answers (screen grab ~10 s, BFID) held back while a Bluetooth link is up | base image | Any of them inside a live link drops it (the 7 receive buffers are not handed back) |
| ADC and P33 access serialized (`adc_sample`, `p33_set`) | base image | `rf_tx_on` reads the battery while the controller may sample the ADC; modules then stop linking `cpu.a:p33.c.o` beside our `platform/p33.c` |
| The crystal's load capacitors (WLA_CON8, 11/11 on our Mini) set at boot | base image | It is the system crystal too (UART, timers); 20 bytes |
| JieLi's LE controller and our shim (task queue, timers, heap pool, HCI transport, start/stop), started on a module's ask | base image, step B | 35-43 KB of code (estimate from the sizes above) that never changes, uploaded with every module today; frees the 64 KB limit; its RAM fits in the 54 KB nobody uses |
| Bond keys (keyboard LTK, EDIV, Rand, IRK) | base image keeps them in RAM across module runs; flash only on Jeff's OK | Re-pairing at every module start is unusable; a flash write is a new kind of risk |
| The host: connection table (one peripheral + one central link), HCI events, L2CAP channels 4/5/6, credit-paced sending, clean disconnect | shared Bluetooth code, `mod/bt/` | Same for serial and keyboard |
| LE legacy pairing (SMP) | shared Bluetooth code | Keyboard now, serial later if wanted |
| Bench traces (`ble isr`, `ble tm`, ATT trace...) | shared, only with `-D BT_DIAG` | ~5-8 KB code and ~5 KB statics (Gemini's estimate) that everyday builds don't need |
| BLE-KISS service, advertising, the 440 link (`mod/link.h`) | per use: `bt_serial` | |
| Scanner, initiator, ATT client, HID decode | per use: `bt_kbd` | |
| Classic Bluetooth (headset audio), if chosen | its own flash image work | Far over a module's size and RAM (below) |

Gemini's review put the controller in the module, to keep the image open-source and immune to the
controller. I don't follow it there: the system image already links JieLi bitcode
(`cpu.a:gpio.c.o`), code that is present but never started cannot hurt boot, and the 64 KB limit
is a hard wall a combined module hits. But the shim has needed several fixes in two days (interrupt gates, event masks, the clock jump, receive buffers), so the
controller moves into the image only after step A has shaken the shim out in module form.

## The module and its API

Source set `radios/uv5rmini/mod/bt/` (MIT, ours):

| File | What |
| --- | --- |
| `bt_rt.c/.h` | the controller glue now in `ble.c` (step A); in step B a thin wrapper over the image's level-5 calls |
| `bt_host.c/.h` | connections, HCI, L2CAP, ATT dispatch (server and client), sending queue |
| `bt_smp.c/.h` | LE legacy pairing, bonds |
| `bt_serial.c/.h` | BLE-KISS (and the link behind it) |
| `bt_kbd.c/.h` | the keyboard host |
| `bt_diag.c/.h` | traces, `-D BT_DIAG` only |

A module picks what it carries when it is built: `-D BT_SERIAL`, `-D BT_KBD` (either or both).
The keyboard chat module builds with `BT_KBD` alone, so it doesn't advertise as BLOWFANG MINI
unless asked.

**`mod/bt_setup.c`** is the separate module Jeff asked for: it brings Bluetooth up with any mix
of serial and keyboard, shows on the screen what is connected and the pairing passkey, forgets
the bond on a key, bridges serial to the 440 link (what `ble.c -D BLE_LINK` does now), passes
keystrokes to the cable, and reports what audio route is available. `ble.c` stays as it is until
`bt_setup` passes the same bench jobs, then becomes a thin wrapper or goes.

**Keyboard API** (`bt_kbd.h`, agreed in outline with the keyboard chat thread; draft in
`/mnt/project-files/uv5rmini/bt/bt_kbd-draft.h` until it lands):

```c
typedef struct { uint8_t usage, mods, down; char ch; } bt_key_t;
enum { BT_KBD_OFF, BT_KBD_SCAN, BT_KBD_CONNECT, BT_KBD_PAIR, BT_KBD_PASSKEY, BT_KBD_READY, BT_KBD_LOST };
typedef struct { uint8_t state; uint32_t passkey; int8_t rssi; char name[17]; } bt_kbd_status_t;
int  bt_kbd_open(uint32_t repeat_ms);
int  bt_kbd_poll(bt_key_t *k);          /* 1 = an event, 0 = none; safe before READY */
void bt_kbd_status(bt_kbd_status_t *s); /* the caller draws the passkey in BT_KBD_PASSKEY */
void bt_kbd_leds(uint8_t leds);
void bt_kbd_close(void);
void bt_run(void);                      /* from the module's loop, at least every 50 ms */
```

The loop rule from the 2026-12-07 drop fix holds for every user: while a link is up, never block
more than about 0.2 s (no long cable lines, no whole-screen redraw at once).

## Audio

Jeff's aim (2026-12-06): Bluetooth audio mainly as **digital input to sotto**, not the FM path.
Three routes, cheapest first:

1. **Sotto over the serial service.** A phone or computer encodes its microphone with our sotto
   encoder (the WASM page already runs it in a browser) and sends 1200 bit/s frames over BLE
   (Web Bluetooth on Android Chrome and desktop Chrome; an app such as Bluefy on an iPhone); the
   Mini sends them as FuSotto. No new controller code, an estimated few hundred bytes in `bt_serial`, fits
   the shared module. No headset.
2. **LE Audio to an LE Audio headset.** Correcting an earlier note (and the Gemini review): the
   BR23 controller library **does** contain isochronous channels (`ll_cis` with central and
   peripheral starts, `ll_bis_slave`, the ISO adaptation layer, `hci_send_iso_data`), and the
   SDK ships `lc3_codec_lib.a`, but no LE Audio app for any chip, and `btstack.a` has none of
   the host profiles (no ASCS, BAP or PACS). Whether the AC695N's radio really runs CIS is
   unknown. A cheap first probe is a RAM module that sends LE Set CIG Parameters and reads the
   answer (no headset needed). Then our own small unicast client + LC3 decode + 16 kHz to 8 kHz.
   Large and uncertain; needs a headset that supports LE Audio.
3. **Classic HFP audio gateway to any headset.** Dual-mode controller + `btstack.a`'s HFP AG,
   RFCOMM, SDP, eSCO with CVSD (or mSBC through `media.a`), which expect JieLi's task layer.
   Estimates (an earlier Gemini pass, unmeasured): 180-275 KB flash, 67-112 KB RAM. Fits the
   system area behind the update core (432 KB) but not behind the trial core (176 KB), and wants
   a real scheduler. An image-sized project.

Recommendation: route 1 inside the shared module; route 2's probe as a side test.

## Bugs found in `ble.c` (Gemini's list, each checked against the code)

1. **Cable answers run inside the controller.** `delay()` and `os_time_dly()` call
   `api->delay_us`, which calls the image's poll, which may answer BFID or run a screen grab
   (~10 s) from inside the controller's own code; the module loop's `poll` does the same.
   Confirmed. Fix: the light poll in the image (step B); in step A, don't poll from the shim and
   avoid grabs while linked.
2. **Timer table raced by interrupts.** `sys_timer_re_run` runs in the receive handler while
   `timers_run` checks and rewrites `due` with interrupts open, so a supervision timer can fire
   right after a packet restarted it. Confirmed (the window is short). Fix: `cli` around each
   timer's check and update.
3. **A module ending with a link up never disconnects.** `ask_end` posts the controller's
   shutdown without an HCI Disconnect, so the far side always ends with a supervision timeout.
   Confirmed. Fix: Disconnect (reason 0x13), wait up to 1 s for Disconnection Complete, then shut
   down. (The `ble why 08` after a central's clean leave in job mini-tnc-04c164a-a is a separate
   case; a lost LL_TERMINATE_IND is Gemini's guess, unproven.)
4. **Events can be dropped.** The controller-to-host ring holds 7 entries of 72 bytes; when it is
   full anything is dropped (counted as `in_drop`), Disconnection Complete included, after which
   the module thinks the link is still up. Confirmed in code. Fix: never drop events 0x05 and
   LE meta 0x01; a larger ring for events.
5. **One global connection.** `conn`, `adv_watch` and the silence check assume one link; a
   keyboard link beside the serial one breaks them. Fix: the connection table in `bt_host`.
6. **`local_irq_disable` masks priorities up to 6 only** (as JieLi's does). If the controller
   asks priority 7 for its handlers, the loop's "locked" sections are not locked against them.
   To check on the radio (the `ble irq` line's `ipm=`).
7. Unverified: battery reads during a key-up racing the controller's ADC use (`rf_tx_on`,
   `link.h`); 440 MHz transmit desensing 2.4 GHz (would explain three overs instead of two).

## Steps

- **A (no flash):** split `ble.c` into `mod/bt/` with no behaviour change (the simulator's
  `--ble` and `--ble-link` cases and the host-side ATT test must still pass), fix bugs 1-5, add
  `bt_setup.c`; then the keyboard host, tested with no hands against hamlet's BlueZ acting as a
  boot keyboard, then Jeff's real keyboard.
- **B (image 8, level 5, a flash):** the base-image rows above, the controller and shim moved
  in, controller RAM in the unused 54 KB, `bt_rt` becomes the wrapper. Module source stays the
  same; modules lose 35-43 KB and about two minutes of upload.
- **C:** audio route 1, the CIS probe, and whatever Jeff picks.
