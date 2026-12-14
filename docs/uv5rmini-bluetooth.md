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

Source set `radios/uv5rmini/mod/bt/` (MIT, ours), one translation unit: `mod/ble.c` includes
the parts in this order, so builds that don't use a part are the same bytes as before it existed.

| File | What |
| --- | --- |
| `bt_rt.c` | libc pieces, silent logs, the controller's build choices, its entry points, `esc_run`/`esc_out`; in step B a thin wrapper over the image's level-5 calls |
| `bt_irq.c` | interrupt gates, vectors, `irq_save`/`irq_restore`, the module's own clock |
| `bt_os.c` | the controller's RTOS calls: task queue, timers, heap, HCI transport, the event ring and its spare slot |
| `bt_att.c` | link state, the sending list (shared by both links, each packet tagged with its handle), L2CAP, link-layer taps |
| `bt_aes.c` | AES-128 and LE legacy pairing's c1, s1, ah (with `BT_KBD`) |
| `bt_kbd.c`, `bt_kbd.h` | the keyboard host (with `BT_KBD`): scan, connect, pairing, bond in RAM, HID boot keyboard |
| `bt_serial.c` | BLE-KISS and the 440 link behind it (`BLE_LINK`) |
| `bt_host.c` | the ATT server, HCI events in (the keyboard's first), advertising watch, traces |
| `bt.h` | the hooks a module of its own gives the layer (`BT_APP`) |

A module picks what it carries when it is built: `-D BT_SERIAL` (the default when nothing is
chosen), `-D BT_KBD`, or both. The keyboard chat module builds with `BT_KBD` alone, so it doesn't
advertise as BLOWFANG MINI unless asked.

**The set-up module, stage one** (Jeff 2026-12-08: serial and keyboard first, audio in its own
thread) is `ble.c` itself built with `-D BT_KBD -D BT_SERIAL`: it advertises the BLE-KISS service
as before and at the same time looks for a keyboard, pairs, and shows on the screen the
keyboard's state, the passkey to type (`TYPE THIS` / `123456 ENT`), the serial link's state and
the last ten characters typed. `-D BT_KBD` alone is the keyboard test without advertising.
Sizes with JieLi's controller (pinned toolchain): keyboard alone 45,872 B, keyboard and serial
60,760 B (the 64 KB cap is near: step B frees it), against 45,032 B for serial alone. The chat module
with the keyboard (PR #395 composed this way, tried 2026-12-08) came to 60,432 B of code.

**A module of its own** (the chat module): JieLi's controller is a task that never returns and
the module's work runs inside its wait, so the layer owns `mm_main` and the loop. The module's
source file defines `BT_APP` (and `BT_KBD`), `#include "ble.c"`, and gives three hooks
(`bt/bt.h`): `bt_app_start(api)` once the controller is up, `bt_app_poll(now_ms)` every pass of
the loop (1 to 20 ms apart; nonzero ends the module with rc = value - 1), `bt_app_end()` once
before the controller stops. The layer calls `api->poll` itself and leaves the keys and the
screen to the module; `BLE_SECONDS` defaults to 0 (no time limit) there.

**Keyboard API** (`bt/bt_kbd.h`, agreed with the keyboard chat thread):

```c
typedef struct { uint8_t usage, mods, down; char ch; } bt_key_t;
enum { BT_KBD_OFF, BT_KBD_SCAN, BT_KBD_CONNECT, BT_KBD_PAIR, BT_KBD_PASSKEY, BT_KBD_READY, BT_KBD_LOST };
typedef struct { uint8_t state, bonded; int8_t rssi; uint8_t why; uint32_t passkey; char name[17]; } bt_kbd_status_t;
int  bt_kbd_open(uint32_t repeat_ms);
int  bt_kbd_poll(bt_key_t *k);          /* 1 = an event, 0 = none; safe before READY and when closed */
void bt_kbd_status(bt_kbd_status_t *s); /* the caller draws the passkey in BT_KBD_PASSKEY */
void bt_kbd_leds(uint8_t leds);
void bt_kbd_close(void);
```

How it finds the keyboard: an advertiser that is connectable, discoverable (flags) and has the
HID service 0x1812 or the keyboard look 0x03C1 in its advertisement or scan response, and not
another look (a mouse has the service too, its look 0x03C2); once bonded, only the bonded
keyboard, its private addresses resolved with its IRK. Pairing: LE legacy, the radio
DisplayOnly, bonding and MITM asked, so a keyboard (IO KeyboardOnly) gets a passkey that the
user types on it followed by Enter; the keyboard hands over LTK, EDIV, Rand and IRK. Then the
HID service, Protocol Mode set to boot, notifications on Boot Keyboard Input (or on every
notifying Report without one), 8-byte reports into key events, Caps Lock kept on the radio and
sent to the keyboard's light. Reconnects by itself (encryption with the bond's LTK, no pairing).
On the cable, short lines only at a state change: `kbd st=N why=XX` (`passkey NNNNNN` when it
waits for one), and `kbd st= bonded= why= adv= reports= keys= ...` plus `kbd typed ...` when no
link is up and at the end. `mod/host/kbd_host.c` checks it on the PC: the specification's
sample values for AES, c1, s1 and ah, then a keyboard played with its own side of the pairing
worked out (scan, passkey, keys, GATT, reports, rollover, a lost link, back from a private
address). The simulator runs both builds round the stand-in controller (`--ble --ble-kbd`).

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

Second review (2026-12-08, the keyboard layer, chat and the headset host; fixed, each with a
host test where one could catch it):

- **A bonded keyboard could not come back after 40 s.** The pairing timer kept the last pairing
  packet's time, so on a reconnect it fired on the first pass while encryption was starting and
  sent Pairing Failed. The encryption now stamps its own time; the SMP and ATT timers, the
  pending pairing request and the pending DHKey are cleared when a link goes.
- **The P-256 key's first half was a constant.** The key is made when the keyboard is opened,
  before any LE Rand answer, and the random pool gave out AES(0, 0) first. The pool now stirs
  in four reads of the chip's random register (JL_RAND, 0x1E3B00, which JieLi's `rand32()` and
  micro-ecc's default RNG read) before anything comes out.
- **Chat ignored Caps Lock.** It took a key's character from its own table; it now takes the
  layer's (which knows Caps Lock), and the character tables leave chatimg and chatkbd.
- **Image 8 drops classic events longer than 72 bytes** (`t_send`: an extended inquiry result,
  a remote name) where `mini_mod.h` says they arrive cut to 72. The headset host does not ask
  for either today; to fix with the next image.

## Steps

- **A (no flash):** done 2026-12-08 up to the keyboard host on the PC and in the simulator,
  and on the radio against hamlet's BlueZ as a stand-in keyboard (job mini-kbd-fix-1c1e979-a:
  paired by passkey in 1.8 s, the line typed and read back, Caps Lock lit and put out); next,
  Jeff's own keyboard. Split `ble.c` into `mod/bt/` with no behaviour change (the simulator's
  `--ble` and `--ble-link` cases and the host-side ATT test must still pass), fix bugs 1-5, add
  `bt_setup.c`; then the keyboard host, tested with no hands against hamlet's BlueZ acting as a
  boot keyboard, then Jeff's real keyboard.
- **B (image 8, level 5, a flash):** the base-image rows above, the controller and shim moved
  in, controller RAM in the unused 54 KB, `bt_rt` becomes the wrapper. Module source stays the
  same; modules lose 35-43 KB and about two minutes of upload. The headset thread's ask
  (2026-12-08, agreed): build the image's controller dual-mode (classic + LE, master eSCO,
  inquiry) with crypto_toolbox's P-192 for SSP, and export the classic `lmp_hci_*` and
  `lmp_private_*esco*` calls beside the LE ones; its measurement: 89.8 KB code + 7.4 KB statics
  plus ACL pools, which fits the 176 KB trial area (image 7 is 16 KB) and the 54 KB of RAM. Its
  HFP host and the sotto encoder stay modules. Also in step B: raise the system clock. The
  headset thread measured about 20-24 MIPS under image 7 (the bootloader's clock, likely
  24 MHz), where headset CVSD plus the slim sotto encoder take 83% of real time; JieLi's own
  apps run BR23 at 96 MHz or more. Check `tick.c`, the UART divisor and the display's waits
  when the clock moves. `ble.c` already tells the controller `bt_pll_para(24 MHz, 96 MHz)`, so
  its busy-waits run long at today's real clock.
  **Built (2026-12-08, not yet flashed):** `system/bt.c` puts JieLi's dual-mode controller
  (btctrler.a with crypto_toolbox_Osize.a and system.a's lbuf) and our shim (`mod/bt/bt_rt.c`,
  `bt_irq.c`, `bt_os.c` under `BT_IMAGE`) into the image: 116 KB of code, 46 KB of RAM under the
  arena (controller heap 24 KB, classic ACL pools 3 x 512 each way). Module level 5
  (`mod/mini_mod.h`): `api->bt->run(host)` runs the controller with the module as host until
  `api->bt->end(rc)`; `host->in` gets events (copied, up to 72 bytes) and ACL data in the
  controller's own buffer, which the host frees (`ll_hci_private_free_dma_rx` for LE,
  `lmp_hci_private_free_acl_packet` for classic); `api->bt->acl` sends LE ACL;
  `api->bt->sym(name)` gives a controller function by name (42 of them, the headset host's and
  the LE layer's). The image feeds the watchdog while the controller runs; the host calls
  `api->poll` about every 100 ms. Old modules (levels 1-4) keep their own controller copy and
  still run. `mod/btimg.c` is the first radio check (LE advertising, classic discoverable and
  an inquiry, counts only); the simulator checks the call table (`system-btsym`) and cannot run
  the controller (its classic code has three instruction forms with no model, listed as unrun).
  The core's checksum of a 118 KB image takes about 6.7 million instructions at each start.
  **Clock:** a module can raise it with JieLi's clock code (`mod/clk.c`, cpu.a clock.c.o):
  measured on the radio (job mini-clk-7a20f12-a) loops 49 / 98 / 122 / 49 per ms at 48 / 96 /
  120 / 48 MHz, so the bootloader leaves the CPU at 48 MHz; the cable UART's clock stays
  48 MHz at every step (JieLi's `clock_get_uart_freq` is a fixed 48 MHz). `clk_early_init`
  raises the core's voltage level, which outlives a watchdog reset: the battery reading drops
  about 6 counts afterwards. The image itself stays at 48 MHz for now; a module that needs the
  speed (the headset chain) raises it and puts it back.
- **Jeff's K250 (2026-12-08, his hands, jobs mini-k250-*):** the keyboard connects, answers
  the pairing request with IO KeyboardOnly and AuthReq 0x1D (bonding, MITM, Secure Connections,
  keypress), opens its passkey entry only once it has our confirm, sends a keypress
  notification for each digit and "completed" on Enter, and then never sends its own confirm,
  even with ours sent a second time. Our request asks for legacy pairing (AuthReq 0x05), which
  the stand-in completes in under 2 s. Reading: the K250 completes only LE Secure Connections.
  Next: Secure Connections pairing (P-256 key exchange, f4/f5/f6) in `bt_kbd.c`, tested on the
  stand-in, then the K250 again. Found on the way: the keyboard-only build ended at once with
  `BLE_SECONDS=0` (fixed), and the host dropped the keyboard's L2CAP that came in pieces
  without a word (now put together, `kbd frag`); every pairing packet is said (`kbd smp`).
- **C:** audio route 1, the CIS probe, and whatever Jeff picks.

## 13 cm CW transmitter (mod/bttx.c)

The Bluetooth radio keyed as an amateur CW transmitter on 2405.000 MHz (Jeff 2026-12-12: 2405.000
only, the lowest power step, the Pluto receiving to check it, AG7EW in Morse first and last on
the same carrier, a short cap on every transmission). A `BT_APP` module on `ble.c`'s layer.

- **Carrier:** the link layer's own single-carrier sender, `ble_enter_dut_tx_mode` (ll_vendor.c.o,
  then RF_ble.c.o `le_hw_send_single_carrier`). Its parameter is {channel 0-39, payload 0xF0 =
  carrier, length, flag}. It calls `bt_set_single_carrier`, which sets the modem's carrier bits
  and puts one PLL word a MHz from 2400 to 2480 in the `rf` record's table. It then opens a
  hardware slot and starts it sending. Key-up is the layer's close, `__ble_ops[3]`.
- **Frequency:** LE channels sit on even MHz, so the module copies the table entry for 2405 MHz
  over the test channel's (channel 1 = 2404 MHz). On the radio the carrier came out at 2405 MHz
  -0.8 kHz (-0.33 ppm). Nothing was left on 2404.
- **Power:** step 0 from `bt_max_pwr_set`, JieLi's lowest, about -15.7 dBm. The Pluto (gain 40,
  same room) saw it 24 dB over its floor.
- **Burst carrier:** with flag 0 the slot sends 37-byte packets every 625 us. Flag 1 (FORMAT
  bit 13, as the direct test sets it) never lets the slot go idle. The layer's close then waits
  for idle forever (`ble_disable_wait_enable`), and run mini-bttx-d ended by the watchdog.
- **Tried and failed:** the LE direct test mode (HCI 0x201E with payload 0xF0, controller mode 5).
  It set the modem's carrier bits and sent nothing. Its hardware block is set up after the link
  layer's, and the two share interrupts 38/39 and the base registers 0x1CFC84/0x1CFCBC. The
  module keeps it as `-D BX_LL=0`.
- **Adverts on 2405 MHz** (`-D BX_ADV_MS=10000`, Jeff 12-12 8:50 PM PT): in the carrier's
  place, the layer's own non-connectable adverts ("BLOWFANG MINI", 100 ms, step 0) for that
  long, between the two Morse IDs, with the entries around the three advertising channels'
  moved to 2405's (as btrx moves its receiver), and the table as found put back after. The
  Pluto reads them with `pluto_ble.py rx --hz 2405000000 --channel 37` (runner step `pluto.ble`,
  `--hz` anywhere in 2400-2483.5 MHz, receive only); a channel's whitening matches a third of them.
- **I/Q from the CPU** (`-D BX_IQ=1`, run mini-bttxiq-a, Jeff 12-12 10:55 PM PT "I/Q ... transmit"):
  JieLi's `bt_set_single_carrier` (analog.c.o) makes the carrier by writing a DC value into the
  TX baseband's I/Q word, 0x1CFC08 bits 9:0 = I and 19:10 = Q (10-bit two's complement, 0x300
  each). The module writes that word itself during carrier time, 4 s a segment ("bx iq N"), and
  the Pluto read each one (2405 MHz, gain 40, 2 s, measure + peaks):
  - 0, JieLi's value: carrier +2.3 kHz, -54 dBFS.
  - 1, I = Q = 0: **no carrier** (floor, as with the Mini silent).
  - 2, (I, Q) turned through a 16-step circle at about 32,000 writes a second ("bx iq rate 128575
    in 3980 ms"), +1 step each write: the line moves to **2.1 kHz below** the carrier (+0.2 kHz).
  - 3, the same turned the other way: the line moves to **2.1 kHz above** (+4.45 kHz).
  - 4, I = 256, Q = 0: carrier back (-55 dBFS; the level barely follows the size, so the
    PA or a limiter sits after the word).

  The transmitter takes complex baseband from the CPU: a single sideband from a turning vector,
  so AM, SSB and narrow FM are within reach at a few tens of kS/s, written by the CPU. The
  carrier is still the slot's 625 us packet bursts (flag 0); a continuous carrier is open.

## 13 cm receiver (mod/btrx.c)

The same link layer listening on 2405.000 MHz (PR 477's receive plan; Jeff's OK 2026-12-12 13:54Z
for the Pluto's CW marker there). A `BT_APP` module on `ble.c`'s layer that sends nothing.

- **Tuning:** the layer scans (passive, window = interval) on the three advertising channels. The
  module copies the PLL table entries around `BR_MHZ` over those around 2402, 2426 and 2480 MHz
  (`BR_SPAN` = 3 each side, from a copy of the table as found, again every pass in case the layer
  rebuilds it), so every channel listens on 2405. The receiver does not take its channel's own
  entry: with only that one copied (run mini-btpkt-a) it still heard a nearby advertiser on the
  real channels about 5 times a second. With the neighbours copied too that advertiser went quiet
  and came back the moment `BR_UNPATCH_S` put the table back (run mini-btpkt-b): the receiver moved.
- **Tuning map** (run mini-btmap-a, `-D BR_STEPS=1`, receive only, nearby advertisers on the real
  channels, 30 s a step, about 145 adverts each): copying a channel's own entries back changes
  nothing; moving word 1 by +150 kHz keeps every advert, by +300, -300 or +700 kHz loses them all
  (word 1 = integer << 20 | fraction, 2^20 per 24 MHz: entry "2402" holds 100 x 24 + 2.5 MHz).
  Moving one entry by 2 MHz loses them only for the entry **2 MHz below** the channel: the
  receiver's LO comes from entry f - 2 (a 2 MHz low IF), and copying 2405's neighbourhood
  over a channel puts entry 2403 there, as a real 2405 channel would read.
  Scanning needs the LE scan role: `-D BT_LE_ROLES` in `bt/bt_rt.c` (default `2 | 4`, the module
  `2 | 4 | 8`).
- **Level:** the layer's own reading, `ble_analog_get_rssi(frame)` (analog_ble.c.o): 21 - gain -
  `agc_dbm_tlb[agc]`, from the slot's RSSI2 word at frame + 316. The frame is the block base
  (0x1CFC84) + 36 + 28 x the slot count (RF_ble.c.o `le_hw_init`); + 308 is the LE direct test's
  layout and reads constant. The level latches only on a packet the layer synchronised to: with no
  packets it stood at -40/-41 dBm on the real channels and on 2405 alike (run mini-btrx-c).
- **Packets:** the HCI advertising reports (`BT_APP_EVENT` in `bt/bt_host.c`), counted each second,
  the ones named `BR_NAME` (AG7EW) apart with their RSSI. The Pluto sends them with
  `pluto_bench.py adv` (non-connectable adverts, 1 Mb/s GFSK, each channel's whitening, MCW ID
  first and last); outside 70 cm it needs an OK that names packets (`"packets": True`). The
  Pluto's TX analog filter must be open for them (`ADV_TX_BW`, 2 MHz): at the bench's usual 200 kHz
  none of the Pluto's packets were decoded (runs mini-btpkt-a/b). `--invert` mirrors the
  packets' spectrum, to check which way round a receiver takes them.
- **Receive works (12-13):** the Pluto's packets need gain -10 to reach the Mini on this bench (0
  at -15 and -20, run mini-btpkt37hi-a/b). On the real channel 37 (2402 MHz, table untouched,
  `--channels 37`) the Mini took 6,311 and 6,405 of them in 98 s (about 65 a second), with soft
  and with hard edges alike. On **2405 MHz with the table retuned** it took 264 in 98 s (run
  mini-btpkthi-b, whitening for 37/38/39 in turn, so a third of them match the channel it scans)
  and heard no other device until the table went back; mirrored packets gave none.
- **Tuning sweep** (`-D BR_SWEEP=1`, run mini-btpkthi-c, Pluto on 2405.000 at -10): the copies'
  word 1 stepped -1000..+1000 kHz in 125 kHz steps, 5 s each ("br shift" lines). Adverts a
  second: -125 kHz 6, 0 kHz 8, +125 kHz 3, +250 kHz 0.4, none elsewhere. The copied entries
  tune the receiver right to within about 100 kHz: the table's +0.5 MHz in word 1 ("2402" holds
  2402.5 MHz) is in every entry and is not an error to correct.
- **Earlier, before the level was found:** with the 2 MHz filter, the Mini heard none of
  them on 2405 at gains -30, -20 and -10, as sent or mirrored (runs mini-btpkt-c, mini-btpkthi-a),
  and none on the real channel 37 (2402.000 MHz, table untouched, runs mini-btpkt37-a as sent and
  -b mirrored) while it took a nearby advertiser's ~950 adverts in the same 200 s. So the fault is on the Pluto's side first.
  `adv` now ramps each packet's edges (4 extra preamble-pattern bits each side, a 2 us raised
  cosine; `--hard-edges` for the old bursts, Gemini's review 12-12), and `--check S` has the
  Pluto's own RX (LO on `--hz`) read S seconds of its packets back with `pluto_ble.py`'s decoder,
  as sent and mirrored ("adv check: ... packets right as sent ... right mirrored"): that decoder
  reads real advertisers, so a pass proves the waveform on air.
- Others' devices: btrx says them by a 16-bit fold of the address, with a count, RSSI and
  length, never their address or name (only ours is named).
- **Tried and failed:** the modem's RSSI word 0x1CFD8C stays frozen under the layer (run
  mini-bt2405-e). The RX DMA tap (0x1CFCB4/B8, btsdrprobe's) returns the same numbers with the
  Pluto's 2405 MHz CW marker on and off while the layer scans (runs mini-btrx-d, mini-bt2405-g), and
  btsdrprobe's manual receive path (WLA20 = 0) never saw the marker either: the tap is not the
  antenna's signal in either set-up. A CW carrier carries no access address, so the layer never
  syncs to it and its level reading does not move.
- **Raw tap with a decodable signal** (run mini-btpkthi-d, `-D BR_GRAB_MS=1000`, Pluto packets
  on 2405 at -10 while the Mini decoded about 110 a second): 512-word grabs in modes 0 and 1
  stayed flat DC (mode 0 about +93, mode 1 about -33, sd 3-6 counts) with a whole-grab shift of a
  few to 23 counts in three of thirteen grabs inside the Pluto's minute. No waveform: the tap is
  not the antenna's I/Q while the layer receives.
- **Register hunt** (`-D BR_REGS_MS=500`): the modem block 0x1CFC00-0x1CFDFC and the RF analog
  words 0x1E1900-0x1E19FC read on a timer, each word said when it changes ("brr"), to find any
  level that follows the antenna (for a level-per-MHz band scope).
  Run mini-btpkthi-e (Pluto packets on 2405 at -10 for 60 s, ~80 decoded a second): nothing
  follows the Pluto's level. 0x1CFC18 changes with each synchronised packet (a signed value near
  0 for the Pluto's, about -120 for other devices': likely the frequency-offset estimate);
  0x1CFC30/38 (~0x53, dips to 0x4B) and 0x1CFD8C/90 (0x531B, dips to 0x521C) move together a few
  times a minute with no Pluto pattern; 0x1CFD98/9C step through a table. The LE receiver runs at
  a fixed gain.
- **Live RSSI** (`-D BR_RT=1`; `-D BR_AGC=1` also runs JieLi's classic `btagc_init` as the scan
  starts): 0x1CFD8C is the word `bredr_analog_get_realtime_rssi` reads ([5:0] gain, [13:8] AGC
  index); each second's "br s=" line adds its spread (" rt=gmin-gmax/amin-amax word kN"). With
  Runs mini-btpkt37hi-c/-d (2402 MHz table untouched, Pluto on channel 37 at -10 then -20, ~440
  of its packets decoded a second): the word is **live**, not frozen: read ~230,000 times a second
  its gain spans 20-55 and its AGC index 19-27 every second, quiet or not (the one read a second
  of earlier runs always met 0x531B). `btagc_init` changed nothing (0x1CFD80-94 already held its
  values). The spread alone does not follow the Pluto; each second's mean (" g10= a10=") and the
  AGC index's share per step 18-29 (" h=" per mille).
  Run mini-btpkt37hi-e: the word sits at AGC index 19 and gain ~27 for 99.9% of reads with no
  Pluto, and 98.8% with it; the other 1.1% (indices 20-23 and 27, during packets) are the same at
  -10 and -20 (10 dB apart at the Pluto's own receiver). **No level follows the antenna** under the
  LE layer: its receiver runs at one gain and steps only briefly on a packet. A level-per-MHz band
  scope has nothing to read here; what the receiver does give is a count of packets it
  synchronises to (and 0x1CFC18, likely each packet's frequency offset).
- **Raw tap, set-up step by step** (`-D BR_PREPV=1 -D BR_GRAB_STATS=1`, run mini-btpkt37hi-f, 2402
  untouched, Pluto on channel 37 at -10 for 60 s, grabs every 250 ms): of `btrx_dctrim`'s four
  set-up steps the DMA writes **only with 0x1CFC7C bit 4**; the other three change nothing quiet.
  With bit 1 of the same word as well (variants 3/7/11/15), grabs during the Pluto's packets spread
  to -65..145 against -44..104 quiet (mean absolute deviation 3.7 against 3.1): the first sign of
  the antenna in the tap, small. Without bit 1, fewer words are written while packets come in.
  `-D BR_PREPV_FIX=3 -D BR_GRAB_TRIG=45` keeps that variant and says in hex only the grabs that move.
  Run mini-btlvl-a (that variant, 2402 untouched, Pluto packets on channel 37 at -10): a grab
  that meets a packet moves as a whole, its mean from about 94 to 122 counts and its spread from
  3.5 to about 7, with no waveform in it (no tone at an IF, no bit pattern; one steady spur in
  every grab). The tap shows that a signal is there and nothing of its shape: a narrow path near
  zero frequency, or a level. (Every grab tripped the trigger on its one zero sample, and the hex
  load slowed the module until the watchdog ended it after "br end".)
- **The raw tap is complex I/Q at 6 MS/s** (run mini-btcw-a, 12-13: the Pluto's CW carrier on
  2402.000 MHz at -10, the table's 2402 entry copied over the advertising channels, its word 1
  stepped -1000..+1000 kHz with `-D BR_SWEEP=1`, 256-word grabs in hex every second, set-up variant
  3): each word is one complex sample, **I in bits 15-0 and Q in bits 31-16** (both signed, equal
  means), at **6.000 MS/s** (fitted from the carrier's move). The carrier sat at +1.5 MHz (fs/4)
  with the table untouched and moved exactly 1 kHz down for each 1 kHz the entry moved up, about
  19 dB over the median bin of a 256-point FFT; with the Pluto off it was gone. Modes 0 and 1 both
  carry it (mode 1 with less noise). The rows above that found "no waveform" read each word's two
  halves as one real stream, and every "brw" line had lost 10 of its 32 words (a cable line holds
  206 characters): `BR_HEX_PER` (16) now fits a line.
- **Spectra on the radio** (`-D BR_SPEC=1`): each 512-word grab (mode `BR_SPEC_MODE`, 1) goes
  through SURF's I/Q pan arithmetic (`iqpan_core.h`: mean out, Hann, scale, 512-point FFT, 11.7 kHz a
  bin); each bin's dB is averaged and said every `BR_SPEC_S` seconds (4) and at each sweep step:
  "brf N s= khz= n= base=" then 8 lines of 64 hex bytes, half a dB each over base (eighths of a dB),
  -3 MHz first. `-D BR_SWEEP_LIST=2` steps the entry -1500..+4500 kHz in 250s, so a carrier on
  BR_MHZ crosses the whole 6 MHz.
  Run mini-btcw-b (grabs every 100 ms): the spectra came out (carrier 25 dB over the floor), but
  the layer's scan **stopped for good when the Pluto came on** (no more adverts or controller
  posts), so the table steps never reached the radio and the carrier stayed at +1.5 MHz. Grabs
  that often break the scan.
  Run mini-btcw-c (grabs every second, 2-3 a spectrum): the scan carried on and the carrier
  followed every step from IF -2.75 to +2.75 MHz at 20-26 dB over the floor: **about 5.5 MHz is
  usable per tuning**. Its mirror (the image, at minus the IF) is only 0-3 dB weaker within
  about +-1.5 MHz of the middle and 10-20 dB weaker out at +-2 to +-2.75 MHz. The quiet floor
  rises about 5 dB from -0.75 to +1.5 MHz. A band scope has to tell images apart, for example
  by keeping, for each frequency, the lower reading from two tunings 1-2 MHz apart.
- **First band scope** (`-D BR_SCOPE=1 -D BR_SPEC=1 -D BR_SPEC_S=3 -D BR_GRAB_MS=1000`): nothing
  sent by the Mini; the entry copied over the advertising channels steps 2402-2480 MHz by 2 MHz,
  3 s each ("br scope i mhz F"), one spectrum a step, so each MHz is seen by about three tunings
  (one sweep ~2 minutes). Run mini-btcw-d (Pluto CW on 2402.000 at -10 for part of it): the
  lowest of each 100 kHz cell's looks is the reading. It drops a spur at a fixed IF that shows in
  every tuning (a spike every 2 MHz at x.5 MHz in the highest look) and most images. The marker
  showed where it was on; the rest of the band read within about 5 dB of the floor (no Wi-Fi hump
  in 2-3 grabs of 85 us a step). The scan stayed alive: adverts came back each time the sweep
  passed 2402. Sensitivity is low: the Pluto at -10, close by, reads about 25 dB over the floor
  at the LE layer's fixed gain.
- **No more gain** (`-D BR_GAIN=1`, run mini-13cm-gain-a, Pluto CW 2402 -10): tap modes 0 and 1
  carry the same I/Q; modes 8-12 are the same samples scaled down about 5 dB a step (the same
  ~25 dB SNR); 2-7 and 13-15 are zeros. The AGC table (`btagc_ram_init`: 0 to 0x1CFD98, then its
  128 words to 0x1CFD9C from the last entry down) already has AGC indices 11-29 at its top gain
  (field [19:16] 0xB, [11:8] 0xF), and the LE receiver sits at index 19. Rewriting the field
  0xB/0xC lost the carrier, 0xD/0xE read the same, 0xF 3 dB worse; `btagc_ram_init` put it back.
  The low sensitivity is the receiver's own.
- **The direct receive path** (`mod/btsdrprobe.c -D BT_MODE=5`, run mini-13cm-man-b, Pluto CW
  2405 -10): with no Bluetooth stack at all, the RF block brought up by hand (the probe's lib
  constants), the LO tuned by fractional-N straight to the frequency wanted, and the receiver in
  RX preset 0, the same tap gives the same 6 MS/s I/Q at **zero IF**: the carrier showed at exactly
  +250 and +750 kHz for the LO 250 and 750 kHz under it, 15-18 dB over the median bin, its mirror
  ~3 dB weaker. Presets 0/4/8/12 read alike; 16 (`rxtrim`'s) 25 dB lower. This is what 13 cm SURF
  reads with (`mod/bt13_rx.h`). Back-to-back grabs (mode 6, the next one started as the last
  ends) hung the radio before the first burst was said, even 2000 nops apart (runs
  mini-13cm-join-a/b/c): not understood yet.
- **JieLi's clock start deafens it** (`mod/b13fmdiag.c`, runs mini-13cm-fmdiag-a to -d, Pluto CW
  2405 -10): the FM receiver's start (`mod/fm_rx.h` `fmrx_init`) run one step at a time, the
  carrier measured after each (two looks with the LO 1.5 MHz either side, 512-point FFT, 4 grabs).
  The carrier stood ~25 dB over the median bin through the LDO, crystal-capacitor and voltage
  steps and was gone for good after `clk_early_init(7, 24 MHz, 48 MHz)`. That call keeps the PLL at
  480 MHz and the system clock where it was; it changes the PLL's reference divider (24/12 instead
  of the boot's 24/2), halves LSB, and rewrites some crystal-oscillator bits in WLA8/WLA9. Writing
  any of those back (alone or together) did not bring the carrier back. Without that call the rest
  of the FM start (`fm_inside_default_config`, PLL_CON1 bit 24, CLK_CON1 bits 23-22, `fm_rf_init`,
  the bank scan, the receiver with n5, a tune) leaves the 2.4 GHz receiver hearing as before, and
  the FM receiver works the same (every half buffer, its power estimate 15 dB up on a 145.750
  carrier at -30). `fm_rx.h` has `FX_EARLY` (default 1); SURF_13CM builds set it 0. Stopping the
  FM receiver and clearing CLK_CON1 bits 23-22 while 13 cm is up deafens it again, so SURF leaves
  the FM receiver running.
- **13 cm in SURF** (`mod/surf.c -D SURF_13CM=1`, run mini-13cm-surf-g, Pluto CW 2405 -10, the
  FM receiver running): SURF's "13cm" band (2400-2450 MHz) read through `mod/bt13_rx.h`, each
  2.225 MHz chunk as two looks with the LO 2.625 MHz apart (their mirrors land on different
  bins), each bin the quieter of the two, the level the loudest bin in the window. With the
  carrier on, SURF's top read 2404.983-2404.992 MHz at -82 to -91 (SURF's dBm guess,
  `B13_DBM_OFF` 150) over a floor of -119, every sweep for the two minutes; with it off the top
  went back to a steady spur at 2400.224 (-94 to -100).
- **Frequency stability for WSPR** (`mod/fstab.c`, runs mini-13cm-fstab-b and -e, Pluto CW
  2405 -10): the carrier's offset from fs/4, taken from the phase between the two 2048-sample
  halves of each 4096-word grab (x[n] (-j)^n brings fs/4 to DC; ~1340 grabs summed every 2 s,
  +-1465 Hz unambiguous). With the 2.4 GHz receiver already running 150 s, a weak steady line
  there (the Pluto's idle LO, ~2404.99892 MHz) read -1084 Hz, sd 15 Hz, no drift over 150 s
  (-1088 first 30 s, -1085 last 30 s). The moment the Pluto started sending at 2405 the carrier
  came in ~2.3 kHz higher and slid down ~950 Hz over 4 minutes (still ~10 Hz/min at the end):
  the Pluto's own warm-up at 2.4 GHz, since nothing changed on the Mini. So the Mini's 13 cm
  receive drift is under what this bench can see (~0.01 ppm in 2.5 min); a 13 cm WSPR test needs
  a steadier source than a cold Pluto. The tap writes each burst time-reversed (FSTV thread, run
  mini-13cm-vid-n); this estimator works inside one burst and reads the same either way.
- **13 cm USB and LSB** (`mod/b13ssb.c` probe, runs mini-13cm-ssb-a..j; SURF `b13_listen`,
  runs mini-13cm-ssb-h2..h11; Pluto carrier 2405 -10): back-to-back 375-word grabs (every 5th
  word summed) give an unbroken 16 kHz stream. Near the LO it is rank-1 (a carrier 600 Hz off
  and its mirror equal to 0.1 dB, run c; image 0 dB to 46 kHz, 7.5 dB at 1.5 MHz, run d), and a
  1.5 MHz low IF fails on the re-arm jitter (~1 us, run e), so the LO is tuned 4 kHz under the
  sideband's middle for USB (over it for LSB): (-j)^n or j^n, 1 3 3 1 and every other point
  make 8 kHz, then `ssb_point`. The receiver's image then falls 5-8 kHz beyond the dial on the
  far side, not on the other sideband (run g2: carrier 1 kHz over the dial heard on USB only,
  1 kHz under on LSB only, 10 kHz off on neither). Any break in the stream turns the carrier's
  phase (a click, and the other sideband back): the image's key scan (0.54 ms) and `M->poll`
  (which scans the keys too when the module hasn't for 100 ms) each made a late grab. SURF
  reads the key matrix by hand, clears the watchdog itself and polls every 5 s, and does each
  chore after a grab that makes no 8 kHz point; a symmetric FIR and an unrolled sum left 30% of
  a grab's time spare (lates 45 -> 0 every 2 s, runs h5-h9). With the Mini right beside the
  Pluto at -10, the other sideband still sits ~10 dB under the wanted one, where a host model
  of the same arithmetic gives 57 dB even with a full image; at -20 and -30 it is down at the
  noise floor (run h11), so it looks like the receiver overloading on a carrier 1.5 kHz from
  its zero IF. The grabs come at ~15.63 kHz, not 16: the dial reads ~2% of its offset off.
- **I/Q estimator** (`-D BR_EST=1`, run mini-btpkthi-f): the block at 0x1CFDC0 already holds
  `btrx_iqtrim`'s set-up (0x23230120) after JieLi's calibration, and once started it stays busy
  (0x1CFDD8 bit 26) while the layer receives: it needs the trim's own loop-back, not a level here.
