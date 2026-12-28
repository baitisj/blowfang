#!/bin/sh
# Build Aura (the open Rust firmware for the Baofeng UV-K6 / K61 family) with the sotto voice
# pager patched in: images in firmware/k6-aura/out/, ready for Aura's tools/flash.py.
#
#   sh firmware/k6-aura/build.sh      ->  out/aura-pager-only.bin (and size reports)
#
# The images read sotto's codebook from the radio's SPI flash (docs/k6-spi-codebook.md), so
# they carry no 30 KB table. A radio needs out/aura-pager-cbi.bin flashed once first, to write
# the codebook there. TABLE=1 (the default) also builds the -table images, which carry it.
#
# Steps: build sotto's receive library with tools/k6_build.sh (clang + ld.lld; or set
# SOTTO_K6_LIB to a prebuilt libsotto_k6.a), cargo build --release in radios/k6/fw/ (Aura at
# AURA_REV with blowfang's changes, radios/k6/fw/README.md), then the flash and RAM report
# against the KD32F328's 120 KB / 17,720 bytes for the application. AURA_BASELINE=1 also clones
# stock Aura at AURA_REV into firmware/k6-aura/build/aura-stock and reports its size.
#
# Needs: rustup with stable + thumbv6m-none-eabi, clang and ld.lld 15 or newer for the C
# library, and llvm-objcopy / llvm-size (or cargo-binutils). radios/k6/fw/ is GPL-3.0 like
# Aura; sotto's C library it links is MIT.
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
AURA_REPO=${AURA_REPO:-https://github.com/sophiel-meow/bf-k61-firmware-aura}
AURA_REV=edf3b98c3528f909b0e0f4dda80142a70c194ff0     # master, 2026-11-02
WORK="$ROOT/radios/k6/fw"
OUT="$HERE/out"

mkdir -p "$HERE/build" "$OUT"

SIZE=${SIZE:-llvm-size}
command -v "$SIZE" >/dev/null 2>&1 || SIZE="rust-size"
NM=${NM:-llvm-nm}
command -v "$NM" >/dev/null 2>&1 || NM="rust-nm"
ELF="$WORK/target/thumbv6m-none-eabi/release/aura"

# flash: everything loaded (vector table, text, rodata, the .data image); RAM: .data + .bss + .uninit
fit() {
  "$SIZE" -A "$1" | awk '
    $1 == ".vector_table" || $1 == ".text" || $1 == ".rodata" || $1 == ".gnu.sgstubs" || $1 == ".k6_id" { flash += $2 }
    $1 == ".data" { flash += $2; ram += $2 }
    $1 == ".bss" || $1 == ".uninit" { ram += $2 }
    $1 == ".ram0" { ram0 += $2 }
    END { printf "flash %d of 122880 bytes (%d free); static RAM %d of 20440 (%d left for the stack); RAM0 %d of 3840\n",
            flash, 122880 - flash, ram, 20440 - ram, ram0
          if (ram0 > 3840) { print "RAM0 OVERFLOW: hal::ram0 holds 3840 bytes (0x20000100-0x20000FFF)"; exit 1 }
          if (20440 - ram < 12288) print "warning: under 12 KB of stack left (on the radio Aura had used 8.3 KB of it when playback started; the decoder needs 3.5 KB more)"
          if (flash > 122880) { print "DOES NOT FIT in the 120 KB application flash"; exit 1 } }'
}
# where the flash goes: demangled symbols grouped by Rust module path (C symbols by name)
breakdown() {
  "$NM" --print-size --size-sort --demangle --radix=d "$1" | awk '
    $3 ~ /^[tTrRdD]$/ {
      size = $2 + 0; name = $4; for (i = 5; i <= NF; i++) name = name " " $i
      gsub(/^[<_]+/, "", name); g = name
      if (index(name, "::")) { n = split(name, p, "::"); g = p[1] "::" p[2]; if (p[1] == "aura" && n > 3) g = g "::" p[3] }
      else g = "(C) " name
      sum[g] += size; total += size
    }
    END { for (g in sum) printf "%8d  %s\n", sum[g], g; printf "%8d  TOTAL (symbols with sizes)\n", total }' \
    | sort -rn | head -45
}

# The build ID every pager image reports (serial `K6 BOOT build=` at power-on and in each
# `K6 CFG`; its commit on the VOICE MSG screen): sotto's commit, -dirty if tracked files are
# changed, and the UTC build time. CI passes the PR head as SOTTO_SHA; SOTTO_BUILD overrides all.
if [ -z "$SOTTO_BUILD" ]; then
  if [ -n "$SOTTO_SHA" ]; then
    SHA=$(printf %.7s "$SOTTO_SHA")
  else
    SHA=$(git -C "$ROOT" rev-parse --short=7 HEAD 2>/dev/null || echo nogit)
    [ -n "$(git -C "$ROOT" status --porcelain --untracked-files=no 2>/dev/null)" ] && SHA="$SHA-dirty"
  fi
  SOTTO_BUILD="$SHA-$(date -u +%Y%m%dT%H%MZ)"
fi
export SOTTO_BUILD
echo "$SOTTO_BUILD" > "$OUT/build-id.txt"
echo "build ID $SOTTO_BUILD"

# Optional baseline: stock Aura at the pinned upstream commit (AURA_BASELINE=1 to compare)
if [ "${AURA_BASELINE:-0}" = 1 ]; then
  STOCK="$HERE/build/aura-stock"
  rm -rf "$STOCK"
  git clone -q "$AURA_REPO" "$STOCK"
  git -C "$STOCK" checkout -q "$AURA_REV"
  (cd "$STOCK" && cargo build --release)
  STOCK_ELF="$STOCK/target/thumbv6m-none-eabi/release/aura"
  { echo "== stock Aura $AURA_REV"; fit "$STOCK_ELF"; breakdown "$STOCK_ELF"; } | tee "$OUT/size-aura-stock.txt"
fi

if [ -n "$SOTTO_K6_LIB" ]; then
  LIB=$SOTTO_K6_LIB
else
  K6_CB=spi sh "$ROOT/tools/k6_build.sh"
  LIB="$ROOT/c/k6/build-cbs/libsotto_k6.a"
fi
mkdir -p "$WORK/lib"
cp "$LIB" "$WORK/lib/libsotto_k6.a"

# Link with the flash region opened up, so an overflow still links and shows where the bytes go.
# The layout doesn't depend on the region's length (same origin), so the fit check is the same
# test the linker makes, and no image is written unless it passes.
export K6_FLASH_LEN=1024K  # build.rs expands memory.x in OUT_DIR without touching memory.x.in

# variant NAME TITLE [cargo args]: build, report to out/size-NAME.txt, write out/NAME.bin if it fits
# hal::txdog (the crash and stuck key-up backstop, docs/k6-modules.md, Security) is on in every
# image that can transmit: the `txdog` feature. The lean images never transmit and have no room.
variant() {
  name=$1; title=$2; shift 2
  (cd "$WORK" && cargo build --release "$@")
  { echo "== $title"; fit "$ELF"; breakdown "$ELF"; "$SIZE" -A "$ELF"; } > "$OUT/size-$name.txt" || true
  cat "$OUT/size-$name.txt"
  fit "$ELF" > /dev/null || return 1
  cp "$ELF" "$OUT/$name.elf"
  if command -v llvm-objcopy >/dev/null 2>&1; then
    llvm-objcopy -O binary "$ELF" "$OUT/$name.bin"
  else
    (cd "$WORK" && cargo objcopy --release "$@" -- -O binary "$OUT/$name.bin")
  fi
  ls -l "$OUT/$name.bin"
  (cd "$OUT" && sha256sum "$name.bin" | tee "$name.bin.sha256")
  # stack frames, largest first (the K6's stack ran out at playback)
  if command -v llvm-objdump >/dev/null 2>&1; then
    llvm-objdump -d -C --no-show-raw-insn "$ELF" > "$OUT/dis.tmp"
    python3 "$ROOT/tools/k6_frames.py" 40 < "$OUT/dis.tmp" > "$OUT/frames-$name.txt" &&
      { echo "== stack frames, $title"; cat "$OUT/frames-$name.txt"; python3 "$ROOT/tools/k6_frames.py" --sizes "$ELF" | tee -a "$OUT/frames-$name.txt"; }
    # the running stack: the deepest chain of direct calls under main (the coded 4FSK session's
    # receiver, or a playback's decoder), against the stack the statics leave. The hiss image
    # kept 244 B to spare when the shared block grew to 11,776 B (2026-11-08); modules and
    # interrupts add to it through pointers this doesn't follow
    python3 "$ROOT/tools/k6_frames.py" --deep < "$OUT/dis.tmp" > "$OUT/deep-$name.txt"
    rm -f "$OUT/dis.tmp"
    "$SIZE" -A "$ELF" | awk -v f="$OUT/deep-$name.txt" '
      $1 == ".data" || $1 == ".bss" || $1 == ".uninit" { ram += $2 }
      END { getline l < f; split(l, w, " "); deep = w[2] + 0
            printf "running stack: deepest direct calls %d of %d B free (%d to spare)\n", deep, 20440 - ram, 20440 - ram - deep
            if (20440 - ram - deep < 200) print "warning: under 200 B of stack to spare under the deepest call (modules and interrupts need more)" }' \
      | tee -a "$OUT/size-$name.txt"
    # Aura's boot runs main and place_app (the App built on the stack, then moved to its
    # static) at once: their frames must fit the free stack with room for the calls under them
    # and an interrupt, or the boot writes over the top of .bss (aura-pager-vlri at 148 B to
    # spare lost sp_vlr.c's cached CRC that way, 2026-11-07)
    "$SIZE" -A "$ELF" | awk -v f="$OUT/frames-$name.txt" '
      $1 == ".data" || $1 == ".bss" || $1 == ".uninit" { ram += $2 }
      END { while ((getline l < f) > 0) { split(l, w, " "); if (w[2] == "aura::__cortex_m_rt_main" || w[2] == "aura::place_app") boot += w[1] }
            printf "boot stack: main + place_app %d of %d B free (%d to spare)\n", boot, 20440 - ram, 20440 - ram - boot
            if (20440 - ram - boot < 384) print "warning: under 384 B of stack to spare at boot: the boot may overwrite the top of .bss" }' \
      | tee -a "$OUT/size-$name.txt"
  fi
}

# lib NAME: link the library tools/k6_build.sh wrote to c/k6/NAME; the codebook image of each
# SPI build goes to out/sotto-cb.bin, and they must all be the same (v3.7 and sotto 1200 share it);
# likewise sotto 600 / 400's, out/sotto-vlr.bin
lib() {
  cp "$ROOT/c/k6/$1/libsotto_k6.a" "$WORK/lib/libsotto_k6.a"
  for img in sotto-cb.bin sotto-vlr.bin; do
    [ -f "$ROOT/c/k6/$1/$img" ] || continue
    if [ -f "$OUT/$img" ]; then cmp "$ROOT/c/k6/$1/$img" "$OUT/$img"
    else cp "$ROOT/c/k6/$1/$img" "$OUT/$img"; fi
  done
}
rm -f "$OUT/sotto-cb.bin" "$OUT/sotto-vlr.bin"
[ -z "$SOTTO_K6_LIB" ] && lib build-cbs

# Full Aura with VOICE MSG in its launcher: too big at edf3b98, so this is a report only
# (FULL=0 skips it). The image to flash is the pager-only one.
if [ "${FULL:-1}" = 1 ]; then
  variant aura-pager "Aura + pager (all of Aura)" || echo "(all of Aura + pager doesn't fit: report only)"
fi
# sotto's codebook in the K6's SPI flash (c/common/sp_cb.h, docs/k6-spi-codebook.md), the default:
#   aura-pager-only    v3.7 without the 30 KB table: reads the codebook at SPI flash 0x100000
#   aura-pager-lr      sotto 1200 without the table (LR=0 skips it)
#   aura-pager-cbi     v3.7 with the table linked: at power-on it writes out/sotto-cb.bin to the
#                      SPI flash if it isn't there yet (once), then plays from the flash and
#                      times 1000 reads (serial `K6 CB ...` lines). Flash this one first, once
#                      per radio (INSTALL=0 skips it; sotto 1200 with the table and the
#                      installer is 0.8 KB too big)
#   aura-pager-vlr     sotto 1200, 600 and 400 (magic 0xA9, 0xAC, 0xAD; docs/sotto-vlr.md), both
#                      codebooks in SPI flash: v3.7's at 0x100000 and sotto 600 / 400's 21 KB at
#                      0x108000 (VLR=0 skips it and the next)
#   aura-pager-vlri    the same with sotto 600 / 400's codebooks linked: at power-on it writes
#                      out/sotto-vlr.bin to the SPI flash if it isn't there yet (once; serial
#                      `K6 VLR r=2`, then r=1). Flash it once per radio, after aura-pager-cbi
#   aura-pager-vlr-rom sotto 1200, 600 and 400 with sotto 600 / 400's 21 KB of codebooks in the
#                      MCU's flash, read in place as ROM: it never writes the SPI flash (serial
#                      `K6 VLR r=1`, no install; it still reads v3.7's codebook at 0x100000 for
#                      sotto 1200). Lean, as vlri
#   aura-pager-only-table, aura-pager-lr-table   the table in the MCU's flash, as before: no
#                      SPI flash needed; lean (no module TX, ARQ reports or calibration
#                      writes), with little flash to spare (TABLE=0 skips them)
variant aura-pager-only "pager-only image (Aura drivers + VOICE MSG), v3.7, codebook in SPI flash" \
  --features pager-only,txdog,spilib
if [ -n "$SOTTO_K6_LIB" ]; then LR=0; INSTALL=0; TABLE=0; VLR=0; EXPLORE=0; fi
if [ "${LR:-1}" = 1 ]; then
  K6_CODEC=1200 K6_CB=spi sh "$ROOT/tools/k6_build.sh"
  lib build-lr-cbs
  variant aura-pager-lr "pager-only image, sotto 1200, codebook in SPI flash" --features pager-only,txdog,spilib
fi
# aura-explore: EXPLORE, the K6 signal explorer (docs/k6-explore-app.md), in a pager-only image
# (VOICE MSG first, EXPLORE after 2 quiet minutes) whose library has no voice decoder
# (K6_VOICE=0, c/k6/sp_novoice.c): the pager's packets, RAM modules (API level 5) and control stay, the voice doesn't play. The
# explorer and its 13 KB of C don't fit beside the decoder (EXPLORE=0 skips it)
if [ "${EXPLORE:-1}" = 1 ]; then
  K6_VOICE=0 K6_CB=spi sh "$ROOT/tools/k6_build.sh"
  lib build-explore
  variant aura-explore "EXPLORE image: the signal explorer, pager packets and modules, no voice" --features explore,txdog,spilib
fi
if [ "${VLR:-1}" = 1 ]; then
  K6_CODEC=vlr K6_CB=spi sh "$ROOT/tools/k6_build.sh"
  lib build-vlr-cbs
  variant aura-pager-vlr "pager-only image, sotto 1200 + 600 + 400, codebooks in SPI flash" --features pager-only,txdog,spilib
  # EXPLORE in this 8 kHz voice image (Jeff 2026-11-09), so nobody switches images
  # (docs/k6-voice-explore.md). It fits with Arm Toolchain for Embedded (CI, K6_ATFE), where an
  # image that outgrows the flash fails the build as the others do; a plain clang build is about
  # 1.5 KB bigger, so there it is a size report only. EXPLORE's sweep, Listen for ID and repeater table code
  # are code pages in SPI flash (c/k6/kp.h): the image keeps what they call (K6_PAGE_IMPORTS),
  # then each page is linked for it, out/page-sweep.bin, page-listen.bin, page-table.bin,
  # page-edit.bin (the station editor)
  PB="$ROOT/c/k6/build-vlr-cbs"
  python3 "$ROOT/tools/k6_pages.py" imports \
    "$PB/kp_sweep.o" \
    "$PB/xscan.o" \
    "$PB/kp_listen.o" \
    "$PB/xlisten.o" \
    "$PB/xdmr.o" \
    "$PB/kp_table.o" \
    "$PB/k6_rt.o" \
    "$PB/kp_edit.o" \
    "$PB/sted.o" \
    -o "$OUT/page-imports.x"
  export K6_PAGE_IMPORTS="$OUT/page-imports.x"
  if [ -n "${K6_ATFE:-}" ]; then
    variant aura-voice-explore "8 kHz voice + EXPLORE image" --features voice-explore,txdog,spilib
  else
    variant aura-voice-explore "8 kHz voice + EXPLORE image (report only without ATfE)" \
      --features voice-explore,txdog,spilib || echo "(8 kHz voice + EXPLORE doesn't fit with this compiler: report only)"
  fi
  unset K6_PAGE_IMPORTS
  # a page that outgrows the decoder pool fails the build
  python3 "$ROOT/tools/k6_pages.py" link --elf "$ELF" --page sweep -o "$OUT/page-sweep.bin" \
    "$PB/kp_sweep.o" \
    "$PB/xscan.o" >> "$OUT/size-aura-voice-explore.txt"
  python3 "$ROOT/tools/k6_pages.py" link --elf "$ELF" --page listen -o "$OUT/page-listen.bin" \
    "$PB/kp_listen.o" \
    "$PB/xlisten.o" \
    "$PB/xdmr.o" >> "$OUT/size-aura-voice-explore.txt"
  python3 "$ROOT/tools/k6_pages.py" link --elf "$ELF" --page table -o "$OUT/page-table.bin" \
    "$PB/kp_table.o" \
    "$PB/k6_rt.o" >> "$OUT/size-aura-voice-explore.txt"
  python3 "$ROOT/tools/k6_pages.py" link --elf "$ELF" --page edit -o "$OUT/page-edit.bin" \
    "$PB/kp_edit.o" \
    "$PB/sted.o" >> "$OUT/size-aura-voice-explore.txt"
  tail -4 "$OUT/size-aura-voice-explore.txt"
  # the boot-trace diagnostic (Cargo feature boottrace, hal::ram0): the same image with boot
  # markers straight to USART1 (`K6 BT n a b`) and the independent watchdog as a net, so a hang
  # resets into the bootloader's window. Never in the bundle (k6_install takes the image by name)
  if [ -n "${K6_ATFE:-}" ]; then
    export K6_PAGE_IMPORTS="$OUT/page-imports.x"
    variant aura-voice-explore-boottrace "8 kHz voice + EXPLORE image, boot trace (diagnostic)" \
      --features voice-explore,txdog,spilib,boottrace || echo "(the boot-trace image doesn't fit)"
    unset K6_PAGE_IMPORTS
  fi
  K6_CODEC=vlr K6_CB=install sh "$ROOT/tools/k6_build.sh"
  lib build-vlr-cbi
  # it holds sotto 600 / 400's 21 KB of codebooks: lean, as the other install image
  variant aura-pager-vlri "pager-only image, sotto 1200 + 600 + 400, installs sotto 600 / 400's codebooks" \
    --features pager-only,lean,first-boot
  K6_CODEC=vlr K6_CB=rom sh "$ROOT/tools/k6_build.sh"
  lib build-vlr-rom
  # vlri without the installer: the same 21 KB of tables, never written anywhere
  variant aura-pager-vlr-rom "pager-only image, sotto 1200 + 600 + 400, sotto 600 / 400's codebooks in MCU flash (no SPI writes)" \
    --features pager-only,lean
fi
# the hiss band image (docs/k6-hiss-port.md): sotto 1200, 600 and 400 at 16 kHz through the K6
# hiss layer, codebooks in SPI flash (HISS=0 skips it)
if [ "${HISS:-1}" = 1 ]; then
  K6_CODEC=vlr K6_CB=spi K6_HISS=1 sh "$ROOT/tools/k6_build.sh"
  lib build-vlrh-cbs
  variant aura-pager-vlrh "pager-only image, sotto 1200 + 600 + 400 with the hiss band (16 kHz), codebooks in SPI flash" \
    --features pager-only,hiss,txdog,spilib
fi
if [ "${INSTALL:-1}" = 1 ]; then
  K6_CB=install sh "$ROOT/tools/k6_build.sh"
  lib build-cbi
  # the install image also holds the 30 KB table: without the PTT calibration transmit (lean)
  # and the first-boot format gate: a new radio meets this image first (tools/k6_install.py)
  variant aura-pager-cbi "pager-only image, v3.7, codebook install (writes it to SPI flash once)" \
    --features pager-only,lean,first-boot
fi
if [ "${TABLE:-1}" = 1 ]; then
  sh "$ROOT/tools/k6_build.sh"
  lib build
  # lean too since the ARQ reports and API level 4 (2026-11-06): with the 30 KB table they
  # didn't fit, and this fallback needs neither
  variant aura-pager-only-table "pager-only image, v3.7, codebook in MCU flash" --features pager-only,lean
  if [ "${LR:-1}" = 1 ]; then
    K6_CODEC=1200 sh "$ROOT/tools/k6_build.sh"
    lib build-lr
    # module API level 2 took it 44 B over: lean, as the install image
    variant aura-pager-lr-table "pager-only image, sotto 1200, codebook in MCU flash" --features pager-only,lean
  fi
fi
[ -f "$OUT/sotto-cb.bin" ] && (cd "$OUT" && sha256sum sotto-cb.bin | tee sotto-cb.bin.sha256)
[ -f "$OUT/sotto-vlr.bin" ] && (cd "$OUT" && sha256sum sotto-vlr.bin | tee sotto-vlr.bin.sha256)

# MODULES=0 stops here (tools/k6_cc/compare.sh: the images only)
[ "${MODULES:-1}" = 1 ] || exit 0
# The RAM modules (docs/k6-modules.md), built from c/k6/mod/<name>.c. Each module sets its
# own API level; the notes say which tool patches it or which doc covers it. Keep the list
# one module per line, in alphabetical order, so PRs that add modules don't collide:
K6_MODULES=$(sed -e 's/#.*//' -e '/^[[:space:]]*$/d' <<'EOF'
acarsfsk       # level 2, can the chip's FSK modem read ACARS framing (FM control), docs/k6-acars.md
acarsfsk_am    # level 2, acarsfsk with the test signal in AM: six front ends
acrprobe       # level 1, does hal::txdog leave the flash prefetch off
afpin          # level 4, the beep pin (PA11) as a one-pin delta-sigma converter on the chip's audio output (receive only, docs/k6-mic-probe.md)
afsweep
aiscap         # level 2, records AIS bursts for sim/k6if/ais.py, docs/k6-ais.md
aiscap_acars   # level 2, aiscap on two ACARS airband channels, receive only
aiscap_census  # level 2, an hour of aiscap_dual: how many ships can the bench hear
aiscap_dual    # level 2, aiscap tuned between the AIS channels: both in one capture
aiscap_fm      # level 2, aiscap on two FM broadcast stations (can RDS reach the K6?)
aiscap_sweep   # level 2, aiscap tuned off the AIS base station in steps: the IF's width
aisclk         # level 2 (screen at 6, LED at 7), the K6's clock from AIS, docs/k6-ais.md
aisships       # level 2 (screen at 6, LED at 7), the ships around the K6 from AIS, both channels
alarm          # level 8 (screen at 6, LED at 7), the BLOWFANG alarm clock: midi at a UTC time, time set by tools/k6_midi.py alarm
aprsclk        # level 2 (screen at 6, LED at 7), docs/k6-aprs-clock.md
aprsclk_440    # level 2, aprsclk on 440.850 for the on-air loopback
aprsdfsk       # level 2 (screen at 6, LED at 7), aprsclk behind the chip's plain FSK receiver as a sampler (REG_58 00e9), 144.390
aprsdfsk_440   # level 2, aprsdfsk on 440.850 for 240 s (the bench)
aprsdfsk_o     # level 2, aprsdfsk tuned to each packet's offset from its opening flags (DF_OFFT), 144.390
aprslad_a      # level 2, the APRS ladder: aprsdfsk_440 with the AFC off, 400 s
aprslad_d      # level 2, the APRS ladder: aprsdfsk_440 with the receiver's de-emphasis off (REG_2B + 0100), 400 s
aprslad_g      # level 2, the APRS ladder: aprsdfsk_440 with the gain frozen at REG_13 03ff, 400 s
aprslad_k      # level 2, the APRS ladder: aprsdfsk_440 tuned again after every packet without a frame (the AFC re-centred), 400 s
aprslad_n      # level 2, the APRS ladder: aprsdfsk_440 with the narrow filter, 400 s
aprslad_o      # level 2, the APRS ladder: aprsdfsk_440 tuned to each packet's offset from its opening flags (q), 400 s
aprslad_w      # level 2, the APRS ladder: aprsdfsk_440 as it is (wide, AFC on, AGC), 400 s
aprsfsk        # level 2 (screen at 6, LED at 7), aprsclk behind the chip's own FSK modem (REG_58 33a3), 144.390
aprsfsk_440    # level 2, aprsfsk on 440.850 for the on-air loopback, every packet's words said
aprsfskb       # level 2, aprsfsk reading the modem's FIFO all the time (FSK_STREAM)
aprsfskb_440   # level 2, aprsfskb on 440.850
aprsfskd_440   # level 2, aprsfskb_440 with the receiver's de-emphasis off
aprsfsks_440   # level 2, aprsfsk_440 going round sixteen modem settings
bandreg        # level 2, patched by tools/k6_hf.py
clkget         # level 8, says the radio's clock (docs/k6-aprs-clock.md)
ctcssprobe     # level 2, docs/k6-explore-app.md
cwkey          # level 3
cwlisten       # level 2
cwlisten_lo    # level 2, cwlisten with a 400-1300 Hz bank
cwprobe        # level 2
dfskcap        # level 2, records the chip's plain FSK receiver on Bell 202 audio (docs/k6-aprs-clock.md)
dfskcap_de     # level 2, dfskcap from 75 s: a de-emphasised packet's words from the Pluto (docs/k6-aprs-clock.md)
dfskcap_acars  # level 2, dfskcap on 131.550 MHz, four front ends: does the plain FSK receiver hear ACARS (receive only, docs/k6-acars.md)
dfskcap_acars6 # level 2, dfskcap_acars on 50.650 MHz for the bench's AM test (receive only, docs/k6-acars.md)
dfskcap_acars6am # level 2, dfskcap_acars6 with the chip in AM at its normal IF: does the tone receiver get the AM audio (receive only, docs/k6-acars.md)
dfskcap_acarsb # level 2, dfskcap_acars on 440.850 MHz in FM with the receiver's clock stepped from 5200 to 6300 baud (receive only, docs/k6-acars.md)
dfskcap_acarsc # level 2, dfskcap_acars on 440.850 MHz in FM with the plain FSK receiver's untried settings, sixteen of them (receive only, docs/k6-acars.md)
dfskcap_acarsd # level 2, dfskcap_acars on 440.850 MHz in FM with the chip's 1200/2400 Hz tone receiver, the pre-key as its sync word, sixteen settings (receive only, docs/k6-acars.md)
dfskcap_acarse # level 2, dfskcap_acarsd with the tone receiver's second round: 4800 to 6348 baud, REG_58's other bits (receive only, docs/k6-acars.md)
dfskcap_dmr    # level 2, dfskcap on 440.925 MHz: does the plain FSK receiver find DMR's sync words by their signs (receive only, docs/k6-dmr.md)
dfskcap_dmr2   # level 2, dfskcap_dmr's second table, an hour: the sync word with the sign the chip drops, filters, AFC (receive only, docs/k6-dmr.md)
dfskcap_dmr3   # level 2, dfskcap_dmr with the receiver's gain stepped down: how weak may DMR be for the chip to find its sync (receive only, docs/k6-dmr.md)
dfskcap_dmr4   # level 2, dfskcap_dmr3 in blocks tuned at every setting, not tuned, and not tuned with the AFC on: does the tuning's restart cost the weak steps (receive only, docs/k6-dmr.md)
dfskcap_dmr5   # level 2, dfskcap_dmr tuned 0.2 to 1.3 kHz off the repeater either way: where does the chip's slicer sit (receive only, docs/k6-dmr.md)
dmairq         # level 2, can a module take DMA channel 1's interrupts through the SRAM vector table (the FM receiver's front end, docs/k6-fm-sotto.md)
dmrcap         # level 2, docs/k6-dmr.md
dmrdet         # level 2, docs/k6-dmr.md
dmrrx          # level 2 (its screen at 6), docs/k6-dmr.md
dogfault       # level 1, bench test of the crash backstop (hal::txdog)
doghang        # level 4, bench test of the permanent watchdog (hal::dog): spins on ms() alone, expect the supervisor's reboot at 13 s, docs/watchdog.md
doghang_dead   # level 4, doghang calling nothing at all: expect the IWDG's reset (about 30 s)
doghang_polite # level 4, doghang calling key_poll every 5 s for a minute: expect it to finish (ret 0)
dogtx          # level 3, bench test of the stuck key-up backstop (hal::txdog)
edtrial        # level 6, the station editor's key trial: the saved stations, the editor's keys, writes nothing (c/k6/sted.c)
fdirq          # level 2, fdtime plus interrupt state and the CPU share interrupts take
fdtime         # level 2, how long the module API's calls take (xdmr's gap between waits)
fdtick         # level 2, SysTick's interrupt off until reboot, then fdirq
fesw           # level 2, the receive front end's band switch as an attenuator: how much the wrong path loses (receive only, docs/k6-fesw.md)
fesw_vhf       # level 2, fesw on fifteen frequencies of the VHF path, 136 to 174 MHz: is the 2 m floor the same everywhere (receive only, docs/k6-fesw.md)
fmprobe        # level 2, the broadcast FM chip (RDA5807M on PA4/PA12): sweep, station shape, settling, LNA ports, expert tuning, verbose RDS and its clock; patched by tools/k6_fmprobe.py, docs/k6-fm-chip.md
fmrds          # level 2 (screen at 6, LED at 7, clock at 8), FM RDS: the broadcast stations' names, programme types and radio text, and the time from their clock groups voted across stations (RDA5807M, receive only); patched by tools/k6_fmrds.py, docs/k6-fm-chip.md
fmsotto        # level 13, FM SOTTO: what the K6 hears on FM, demodulated from the IF in DMA interrupts and coded live as sotto 1200, said as hex (receive only; needs out/fmsotto-cells.bin in a library slot, docs/k6-fm-sotto.md)
fusoslot       # level 13, FUSOTTO SLOT: fusotx with PC-made frames from library slot 15, for a K6 before level 15 (docs/k6-fm-sotto.md)
fusotx         # level 15, FUSOTTO TX: sends what FM SOTTO recorded in the outbox as one FuSotto call (C4FM), AG7EW + CW ID (docs/k6-fm-sotto.md)
fskaprs        # level 2, the chip's FSK modem on AX.25 packets (docs/k6-aprs-clock.md)
fsk24rx        # level 2, the chip's FSK modem on plain FSK at 2400 baud from the pre-equalised IC-7100, 440.850 bench (receive only, docs/k6-fsk24.md)
fsk24rx_sweep  # level 2, fsk24rx in 12 s slots of D/2400, D/1800 (two bandwidths) and D/1200 while the Pluto steps its level down: receive sensitivity (receive only, docs/k6-fsk24.md)
ft8rx          # level 2, the whole FT8 decoder on the K6, from the IF (docs/k6-ft8-wspr.md); in the release set
ft8tx          # level 3
ft8wf
ft8wf_inv
gp0cap
gp0cap_afc
dmashare      # level 2, does the IF capture DMA disturb playback (docs/k6-fd6818-audio.md)
gp0dma
gp0fm
gp0raw
gp0sweep
gp0tone
gw             # level 6 (LED at 7), GROUNDWAVE: hot seat and radio play on 440.850, docs/k6-gw.md
gw_answer      # level 6, GROUNDWAVE's bot answering a radio call (bench and tests)
gw_auto        # level 6, GROUNDWAVE's bot playing hot seat against itself (bench and tests)
gw_call        # level 6, GROUNDWAVE's bot calling over the radio (bench and tests)
hello
hfprobe        # level 2, patched by tools/k6_hf.py
i2scap
i2sprobe       # level 2
ifcal          # level 4
iflive
iflive_ffsk
iflive_fsweep
iflive_g2
iflive_h1200
iflive_h1350
iflive_h1440
iflive_h1500
iflive_h1600
iflive_k6t
iflive_tsweep
keygo          # level 4, a bench job's go button: armed once the upload's carrier is gone, says "keygo go" at the release of a key press (keys nothing, docs/bench-runner.md)
libls          # level 5, the SPI module library's slots with the modules' names (reads only, docs/k6-modules.md)
loram          # level 1, does anything write 0x20000000-0x20000FFF (hal::txdog)
mic64          # level 13, keyed on the bench frequency: its CW ID, then the PA off and the mic ADC on, REG_64 every 20 ms for 105 s (the mic never on the air, docs/k6-mic-probe.md)
micaf          # level 13, cable out: every AF select in receive and keyed with the PA off, scored on the radio for a 1,300 Hz tone in three passes (the mic never on the air, docs/k6-mic-probe.md)
micgain        # level 13, cable out: the mic AGC (REG_19 bit 15) on and off with REG_7D's mic sensitivity 0-31, keyed with the PA off at AF select 4, scored on the radio in four tone passes (the mic never on the air, docs/k6-mic-probe.md)
micdisc        # level 4, the guide's DISC baseband mode (REG_44 bit 0) tried as a way from the mic to the AF pin, every select (keys nothing, docs/k6-mic-probe.md)
mickey         # level 4, keyed on the bench frequency: its CW ID, then the PA off and every AF select read by PA11 with the mic ADC on (the mic never on the air, docs/k6-mic-probe.md)
mickrec        # level 13, cable out: 3.2 s of the mic at AF select 4, keyed with the PA off, as IMA ADPCM for tools/k6_micprobe.py (the mic never on the air, docs/k6-mic-probe.md)
miclvl         # level 4, AF select 4 with the mic ADC and TX DSP on over 48 s of a stepped tone: as is, the mic ADC off, the mic AGC bit flipped (keys nothing, docs/k6-mic-probe.md)
micout         # level 13, mic64 with the programming cable pulled (it takes the mic out): the screen asks for the pull and the replug, the dump only after (the mic never on the air, docs/k6-mic-probe.md)
micsotto       # level 13, cable out: the mic coded live as sotto 1200 (PA11's converter in TIM17's interrupt, keyed with the PA off), played back on the speaker and said as hex after the replug (the mic never on the air; needs out/fmsotto-cells.bin in a library slot, docs/k6-mic-probe.md)
micspi         # level 15, cable out: micsotto with its superframes into the SPI outbox as they come (up to 60 s, any key ends the take; fl_prog keyed with the PA off), the header last so fusotx sends it (docs/k6-mic-probe.md)
micpin         # level 4, AF select 4 with the mic ADC and TX DSP on in receive, read by PA11 in whole captures: quiet, then a tone (the receiver's baseband, not the mic; keys nothing, docs/k6-mic-probe.md)
micprobe       # level 4, the mic ADC switched on in receive: what follows a sound at the mic (AF selects by PA11, GP0, registers; keys nothing, docs/k6-mic-probe.md)
micrec         # level 4, three seconds of that select as IMA ADPCM, for tools/k6_micprobe.py (keys nothing, docs/k6-mic-probe.md)
mictx          # level 13, keyed on the bench frequency: its CW ID, then the PA off: the mic level registers and the receive chain run beside the transmitter, read by fd_read and PA11 (the mic never on the air, docs/k6-mic-probe.md)
midi           # level 2 (screen at 6, LED at 7), songs patched by tools/k6_midi.py, docs/k6-midi.md
morse          # level 6, docs/k6-morse.md
pfprobe        # level 2, prefetch back on from RAM: HSI switch + MEM_MODE + PRFTBE (stage 3)
pfprobe_hsi    # level 2, pfprobe stage 1: SYSCLK to HSI and back only
pfprobe_m2     # level 2, pfprobe stage 4: PRFTBE with MEM_MODE back at 2 (main flash), timed there
pfprobe_pf     # level 2, pfprobe stage 2: also PRFTBE while on HSI
pig16alrx      # level 4, PIG ALARM RX: pig16rx with PigAlarm's alarm hook (slot 25), -Oz, release slot 22
pig16rx        # level 4, PigAlarm's 16-FSK receiver on 145.750 MHz (receive only), docs/pigfsk.md
pocsag         # level 2, POCSAG pager receiver on the chip's plain FSK receiver, DAPNET 439.9875 (text only in 430-450 MHz builds), docs/k6-pocsag.md
pocsag_440     # level 2, pocsag on 440.850 for the bench: three settings of 60 s (receive only, docs/k6-pocsag.md)
pocdump        # level 2, what the plain FSK receiver hands over on POCSAG 1200/2400 (its own clock and a 4800 sampler), 440.850 bench, docs/k6-pocsag.md
pocdump_1200   # level 2, pocsag on 440.850 saying every sampled word of six 1200 baud transmissions, for the host (receive only, docs/k6-pocsag.md)
ram0soak       # level 2, fills the bootloader's idle RAM 0x20000100-0x20000FFF block by block under the IWDG, then resets the radio, docs/k6-sotto-play.md
ram0zero       # level 2, ram0soak filling with zeros (the core clears its buffers there at boot from level 12), docs/k6-ram0.md
ramprobe
rangerx        # level 2, PHY R: the range mode's receiver, coded 600/1200 Hz FFSK on the plain FSK receiver as a sampler, the radio's own frequency (receive only, docs/k6-range.md)
rangerx_b      # level 2, rangerx for the bench: 440.850, 32 s wait, then nine 45 s settings of front-end path and gain (receive only, docs/k6-range.md)
rangerx_d      # level 2, rangerx on 440.850 for 120 s after 32 s, the first six captures' words said for the host (receive only, docs/k6-range.md)
rangetx        # level 3, PHY R sender: six test packets as 600/1200 Hz FFSK from the tone oscillator on 440.850, timed on TIM17, then MCW ID (docs/k6-range.md)
rangetx_lo     # level 3, rangetx with the PA off while keyed: only the chip's leak, for the bench (docs/k6-range.md)
remapsoak      # level 1, 10 s on the SRAM vector table (hal::txdog)
remapspeed     # level 1, does SRAM at address 0 slow code down (hal::txdog)
rtls
rxmap          # level 2, its parameter block patched by tools/k6_rxmap.py
samecap        # level 2, does the chip's plain FSK receiver read NOAA SAME (REG_58 00e5 at 520.83 baud), 440.850 bench, docs/k6-pocsag.md
samecap_nwr    # level 2, samecap on NOAA Weather Radio 162.550 for an hour, receive only, docs/k6-pocsag.md
samedf         # level 2, the plain FSK receiver as a sampler of NOAA SAME audio (4167/4800/6347 a second), 440.850 bench, docs/k6-pocsag.md
samerx         # level 2, NOAA SAME headers read in the radio from the plain FSK receiver as a sampler, 162.550 for 2 h, docs/k6-pocsag.md
samerx_440     # level 2, samerx on 440.850 for the bench: its three sample rates (receive only, docs/k6-pocsag.md)
scan           # level 2, patched by tools/k6_scan.py
scrgrab        # level 17, the screen tap: the core redraws its screen through it, sent as scrgrab lines (c/common/scrgrab.h, tools/screen_grab.py)
settings       # level 10, the radio's settings: the backlight's idle time (hal::light), saved in Aura's settings record
settle         # level 2
sottotrx       # level 21 (16 kHz mic at 22), SOTTO TRX: Sotto 1200 D/2400 transceiver on 440.850, Take 10 gate + Sotto Slim, docs/k6-sottotrx.md
spksweep
stockfont      # level 6, reads the stock fonts from SPI flash itself (READ only), docs/k6-stock-firmware.md
surf           # level 6, docs/k6-surf.md
surfauto       # level 6, docs/k6-surf.md
surfkeys       # level 6, docs/k6-surf.md: Jeff's keys of 2026-11-10 pressed by a script
tonewr         # level 3, what a write does to the tone oscillator's phase: 7 s of scheduled REG_70/71 writes on 440.850, PA off, then MCW ID (docs/k6-range.md)
usbtrx         # level 21, USB TRX: USB VFO with its transmit half, release slot 23, docs/k6-usbvfo.md
usbvfo         # level 6, USB VFO: the upper-sideband receiver (receive only, for older bases), docs/k6-usbvfo.md
vecprobe       # level 1, can Aura catch its own HardFaults (docs/k6-modules.md)
vectab         # level 1, is 0x08000000's vector table the live one (hal::txdog)
voxcap         # level 4, the VOX pin (PA0) sampled at 16 kHz while the speaker plays tones: waveform or only loudness (no radio register written, docs/k6-mic-probe.md)
wsprbcn
wspriq
wsprtx
xdmrlisten     # level 2, EXPLORE's listen + DMR detector as a module (voice images), docs/k6-explore-app.md
xtalstep
ysfrx          # level 2 (sotto_play at 11), FUSOTTO RX: FuSotto calls on 440.850, played with the caller's callsign, release slot 8, docs/k6-sotto-play.md
EOF
)
# They're built the way modem/k6mod.py builds them, for `python -m modem.k6 mod hello.wav out/mod-hello.bin --key-file ...`
# (`--api-level 2` for the level 2 ones) on a machine without clang. A module
# that says #define K6_MODULE_OPT z gets -Oz instead of -Os. Linked at two addresses: the
# same bytes, or it isn't position-independent.
MODF="--target=thumbv6m-none-eabi -mcpu=cortex-m0 -mthumb -mfloat-abi=soft -Os -fropi -ffreestanding
  -fno-builtin -nostdlib -ffunction-sections -fdata-sections -fomit-frame-pointer -Wall -Werror -I$ROOT/c/k6
  -isystem $ROOT/c/k6/mod/libc"
for m in $K6_MODULES; do
  opt=$(sed -n 's/^[[:space:]]*#[[:space:]]*define[[:space:]]*K6_MODULE_OPT[[:space:]]*\([sz]\).*/\1/p' "$ROOT/c/k6/mod/$m.c")
  clang $(echo $MODF | sed "s/ -Os / -O${opt:-s} /") -c "$ROOT/c/k6/mod/$m.c" -o "$HERE/build/$m.o"
  for base in 0 4096; do
    ld.lld -T "$ROOT/c/k6/mod/module.ld" --defsym MODULE_BASE=$base --gc-sections --no-undefined \
      "$HERE/build/$m.o" -o "$HERE/build/$m-$base.elf"
    llvm-objcopy -O binary --only-section=.text "$HERE/build/$m-$base.elf" "$HERE/build/$m-$base.bin"
  done
  cmp "$HERE/build/$m-0.bin" "$HERE/build/$m-4096.bin"
  cp "$HERE/build/$m-0.bin" "$OUT/mod-$m.bin"
  ls -l "$OUT/mod-$m.bin"
  # the shared RAM block (hal::arena in the Aura patch) holds a 16-byte header, the code and an
  # 8-byte tag; the scratch a module asks for comes after them. 11,776 bytes, 14,976 for a module
  # that declares level 12 and 15,408 for level 13 on (modem/k6mod.py arena_bytes: older images
  # refuse those levels)
  lvl=$(sed -n 's/^[[:space:]]*#[[:space:]]*define[[:space:]]*K6_MODULE_LEVEL[[:space:]]*\([0-9]*\).*/\1/p' "$ROOT/c/k6/mod/$m.c" | head -n 1)
  blk=11776
  [ "${lvl:-1}" -ge 12 ] && blk=14976
  [ "${lvl:-1}" -ge 13 ] && blk=15408
  [ "${lvl:-1}" -ge 16 ] && blk=16688
  [ "$(wc -c < "$OUT/mod-$m.bin")" -le $((blk - 24)) ] || { echo "mod-$m.bin: over the $blk-byte module block (level ${lvl:-1})"; exit 1; }
done
# the help card decks (tools/k6_cards.py, docs/manual/cards/): out/cards-core.bin goes into
# library slot 13 with `python -m modem.k6 mod OUT.wav out/cards-core.bin --cards --lz4 --install 13`,
# the modules' deck out/cards-modules.bin into slot 15 the same way (k6_install.py does both)
python3 "$ROOT/tools/k6_cards.py" deck "$ROOT/docs/manual/cards/core.txt" -o "$OUT/cards-core.bin"
python3 "$ROOT/tools/k6_cards.py" deck "$ROOT/docs/manual/cards/modules.txt" -o "$OUT/cards-modules.bin"
# fmsotto's codebook cells (tools/k6_fmsotto.py): out/fmsotto-cells.bin goes into a free library slot
# with `python -m modem.k6 mod OUT.wav out/fmsotto-cells.bin --cards --install 14`
python3 "$ROOT/tools/k6_fmsotto.py" deck "$OUT/fmsotto-cells.bin"
