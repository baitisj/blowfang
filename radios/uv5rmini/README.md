# blowfang on the Baofeng UV-5R Mini

Target: the UV-5R Mini whose hold-8 power-on screen shows `5RMINI NRFB`, with stock Firmware
`V0.05` and Hardware `V1.7` (sold as the "Mini 5"). Other Minis (`NRF` V0.27, `NRFB` V0.04) keep
their data at other offsets, and **a V0.05 radio accepts a V0.04 image and erases itself**, so
nothing here is for them.

Status (2026-12-06): `fw/` is the GPL-3 UV-5R Mini firmware vendored as it is (below). It is not
built by CI and has not been flashed. The bench runner can map the Mini's cable and back up its
codeplug and calibration over the cable (`serial.identify --assign uv5rmini=PORT`, then
`kplug.read` with `--model "UV-5R Mini"`; docs/bench-runner.md).

## The radio

From public reverse engineering (Open-UV5R-Mini's notes, used as facts only because that repository
has no licence; MM9PDY's documentation; CHIRP's UV5RMini driver). Each line is still to be checked
on our own radio:

- **MCU: JieLi AC695N** (BR23 family, JieLi's own pi32v2 instruction set, with BLE on chip). It
  is not ARM, so none of the K6 / UV-21 Rust or ATfE builds apply. Our C (the SURF core, the module
  ABI) has to be compiled with a pi32v2 compiler.
- Internal 1 MB flash inside the package, mapped at 0x01E00000. The app runs at 0x01E00100. An
  external SPI NOR holds the channels, the settings and the calibration (0xF000-0xF27F).
- **RF: a BK4819-family chip**, bit-banged 3-wire SPI. One V0.05 NRFB radio reported ID 0x4829,
  the same chip as our UV-21 Pro.
- Firmware files are JieLi `.ufw` containers (chip `AC695N`, JieLi's ENC cipher). Baofeng doesn't
  publish the Mini's stock firmware. A hash-checked third-party copy of stock V0.05 exists; it
  stays on hamlet in `~/blowfang-work/private/`, never in this repository.
- Programming cable: the Baofeng K1 USB cable (CH340). The battery's USB-C port only charges.

## The rule that matters most

**The cable update mode lives in the app, not in a boot ROM.** Stock enters it when PTT-A and the
`=` side key are held at power-on (`UPDATE...`, 9600 baud, JieLi's `uart_update` protocol; the
loader it receives rewrites internal flash 0x4000-0x7C000). An image that crashes or hangs before
it gets to its own update path can only be recovered with the case open and wires soldered to the
USB pads, which this project avoids at all costs. So every image built here must:

1. check PTT-A + `=` first, before the RF chip, the screen, Bluetooth or anything else starts,
   and go straight to the update path when they are held;
2. keep transmit off while PTT-A + `=` is held at power-on (with PTT-A held, a normally started
   radio can transmit);
3. stay inside the app area (internal 0x4000-0x7C000) and never write uboot, the VM / settings
   areas, the voice prompts or the calibration;
4. refuse to start on a board whose RF ID or version string it doesn't expect, falling back to
   update mode.

## What the backup can and can't cover (no case opening)

| What | By cable? |
| --- | --- |
| Codeplug (0x0000+0x8040, 0x9000+0x40, 0xA000+0x1C0) | yes, `kplug.read` (ident `color`, `R` reads only) |
| Calibration 0xF000-0xF27F (external NOR) | yes, `kplug.read --extra 0xF000:0xF280` |
| Stock firmware (internal flash) | no. Use the hash-checked stock V0.05 file |
| Voice prompts / factory data (internal 0x7C000-0x94000), chip key (0xFF000) | no. Cable updates don't touch them |

## fw/: the vendored firmware

[jakegarrett13-afk/UV-5R_MINI_RADIO_MOD](https://github.com/jakegarrett13-afk/UV-5R_MINI_RADIO_MOD)
at commit `743e0c1` (build N39, 2026-11-21), GPL-3.0 ([fw/LICENSE](fw/LICENSE)). It is a C port of
the UV-5RM custom firmware's apps (bf-5rh-firmware-open, the base of our UV-21 port) and has run on
an NRFB V0.05 radio. Copied: `fw/native/` as `fw/src/`, `tools/` as `fw/tools/`, the README as
`fw/UPSTREAM-README.md`. Not copied: the prebuilt `.ufw`, which carries Baofeng's bootloader and
resources.

Upstream builds inside JieLi's AC695N soundbox SDK 3.1.0 with JieLi's Windows pi32v2 toolchain,
and packages against an image made from stock firmware. The SDK's licence isn't confirmed, so the
plan is to keep the radio code and move the build to the open
[pi32v2-llvm](https://github.com/jvitkauskas/pi32v2-llvm) (Apache-2.0 with LLVM exceptions) and
JieLi's Apache-2.0 BR23 libraries, with our own update stage. Stock-derived bytes are only ever
combined on hamlet, from Jeff's own stock file.

## platform/: the open AC695N layer (MIT)

Our own start-up (`crt0.S`, from the MIT-0 example in
[pi32v2-isa](https://github.com/jvitkauskas/pi32v2-isa)), linker script (`mini.ld`: code at
0x01E00100, RAM 0x1000-0x2BF00, nothing touched above the interrupt vectors at 0x2BF00 or the
update hand-over record at 0x2FF88), register header (`ac695n.h`, addresses from JieLi's
Apache-2.0 `br23.h` and the public Mini notes), P33 access with the watchdog clear, and GPIO with
the PTT-A + `=` chord read.

`bringup.c` is an **emulator-only** image: it has no cable update stage, so it must never be
packaged or flashed. CI (`.github/workflows/uv5rmini.yml`) builds it with the pinned pi32v2-llvm
and runs it in pi32v2-isa's simulator (MIT-0, `tools/llvm/sim.py`) with `emu_bringup.py`, a
small model of the Mini's GPIO ports and P33 interface. It checks the first watchdog clear comes
within 200 instructions and then at least every 20,000, that PB10 (power hold) goes high, and
that the update chord is seen when held and not otherwise.

### The update stage: JieLi's own parts, under Apache-2.0

JieLi's [fw-AC63_BT_SDK](https://github.com/Jieli-Tech/fw-AC63_BT_SDK) (Apache-2.0, commit
`fdc018d`) has, for BR23 (the AC695N's family): `apps/common/update/uart_update.c` (the cable
update protocol, source), `cpu/br23/liba/update.a` (the closed library that stores the loader and
hands over, the part the public notes found inside stock's update mode), and
`cpu/br23/tools/ota*.bin` loaders. So the update stage can be JieLi's own code linked unchanged,
not a re-implementation. `uart_update.c` sits on the SDK's task layer (`system.a`), so the next
step is the smallest shim that runs it on bare metal, tested against a host model of the flasher
before anything is flashed.

What `update.a` (BR23, 288 KB archive) needs from the image, from `llvm-nm` (82 symbols): a
task layer (`task_create`, `task_kill`, `os_sem_*`, `os_taskq_*`, `os_time_dly`), a heap
(`malloc`, `zalloc`, `free`), the internal flash (`norflash_read/write/ioctl`,
`norflash_origin_read`, `norflash_update_close/verify`, `norflash_loader_start`,
`sfc_read/write/erase`, `boot_info_get_sfc_base_addr`), the settings store's update hooks
(`vm_backup_for_update`, `vm_defrag_for_update`, `vm_update_recover`, `support_vm_data_keep`),
pins (`gpio_set_*`, `gpio_output_channle`, `gpio_uart_rx_input`), `request_irq`, `clk_get`,
`wdt_clear`/`clr_wdt`, `p33_soft_reset`, `get_chip_id`, `CRC16`, `UPDATA_BEG` (the record at
0x2FF80), logging, and the Bluetooth update hooks (stubbed: no Bluetooth updates). Its own UART
driver (`uart_hw_init`, `uart_update_write`, `uart_update_set_baud`) is inside the library. The
loader's place is free for us: we keep no JieLi settings store, so the VM hooks report an empty
store, and the hand-over record tells the boot code where the loader is. GPL-3 code may link these (Apache-2.0 is GPL-3 compatible); an image
that contains them is not fully open source.

## Plan

1. Back up the codeplug and calibration over the cable (runner), and keep the stock V0.05 file on
   hamlet after checking its SHA-256.
2. Open build: pi32v2-llvm, linker script for 0x01E00100, the update check first, CI on a
   pinned toolchain (done: `platform/`, emulator-only), then the update stage from JieLi's
   Apache-2.0 parts, tested in the simulator against a flasher model.
3. Port 1: boot, the update check, screen and keys, RF ID read, receive only. Flash on Jeff's go.
4. SURF on `c/common/surf_core.inc`, CW wake on 440.850, then signed RAM modules over the cable.
5. **Bluetooth keyboard (Jeff, 2026-12-06: a porting goal).** The radio as a BLE central and
   HID-over-GATT host for a BLE keyboard, for text entry (messages, callsigns, Glissando-style
   text sends). The parts exist under Apache-2.0 for BR23: the link layer with central
   connections in `btctrler.a` (`ll_hci_create_conn`), and the GATT client
   (`gatt_client_discover_*`) and pairing (`sm_*`, about 50 entry points) in `btstack.a`, with
   `le_gatt_client.c` in the SDK as the central example. JieLi's own HID examples are the
   keyboard side, so the host side (find the HID service 0x1812, subscribe to the boot or report
   input, decode key reports) is ours. Classic-Bluetooth-only keyboards are out of scope at first:
   `btstack.a`'s classic HID is the device role. Bluetooth costs RAM and flash (Open-UV5R-Mini's
   BLE build adds about 25 KB of code) and needs the update stage working first.
6. **Wireless KISS TNC over BLE serial (Jeff, 2026-12-06: planned, before the headset audio).** Prefer BLE
   serial over classic SPP: it rides the same BLE stack as the keyboard (step 5), so it adds only
   a GATT service of a few KB. Open-UV5R-Mini's measured data point: JieLi's BLE controller with
   no OS is about 25 KB after link-time optimisation, about 40 KB of code with its glue. Follow the
   KISS-over-BLE spec ([hessu/aprs-specs](https://github.com/hessu/aprs-specs) `BLE-KISS-API.md`, what the aprs.fi app expects) and offer a
   Nordic-UART-style service too (APRSwift lists those). BLE also reaches iPhones, which have no
   SPP. Classic SPP alone needs the whole BR/EDR controller and RFCOMM (Gemini's estimate: over
   100 KB); with step 7's HFP already in, RFCOMM is there and SPP costs a few KB more. The KISS
   layer: port Tyler's MIT K6 TNC module from
   [tcarwash/flux_radio](https://github.com/tcarwash/flux_radio) (`c/k6/mod/fluxtnc.c`,
   `flux_kiss_mux.h`: KISS framing, the mode-aware SET_HARDWARE control plane, guarded APRS 1200
   transmit), with its cable UART swapped for the BLE pipe.
7. **Bluetooth headset mic into sotto (Jeff, 2026-12-06: digital input only, not the FM path).**
   The radio as an HFP Audio Gateway (the phone's side of a call) takes the headset's mic over
   eSCO (16 kHz mSBC or 8 kHz CVSD), resamples to 8 kHz and feeds the sotto encoder; the frames
   go out as FuSotto through the BK4819's FSK modem, as the K6 already does. JieLi's Apache-2.0
   BR23 libraries carry the AG role (`btstack.a`: `hfp_ag_buf_init`, `setup_hfp_ag_esco_link`)
   and the codecs (`media.a`). Gemini's estimate (not measured): 180-275 KB flash, 67-112 KB RAM,
   18-40 MHz, probably with JieLi's task layer (`system.a`). Watch: eSCO interrupts against the
   modem's symbol timing, RAM beside SURF, and a pairing menu.
