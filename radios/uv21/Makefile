# blowfang on the Baofeng UV-21 Pro (MIT; README.md has the plan).
#   make -C radios/uv21       build/dumper.bin: the one-page dumper (1 KB at most, checked)
#                             build/bringup.bin: the bring-up image (the 60 KB app area, checked)
#   make -C radios/uv21 port  build/port.bin: the firmware port in fw/ (Rust, GPL-3; cargo and the
#                             thumbv7em-none-eabi target, which fw/rust-toolchain.toml names)
#   make -C radios/uv21 base  build/base.bin: the base in C that replaces fw/ stage by stage (MIT,
#                             base/README.md; the 60 KB app area at most, checked)
# clang and lld, as the K6 modules use.
# SPDX-License-Identifier: MIT
CC = clang --target=thumbv7em-none-eabi
CFLAGS = -mcpu=cortex-m4 -mthumb -Oz -ffreestanding -fno-builtin -nostdlib -Wall -Wextra -Werror
LD = ld.lld
OBJCOPY = llvm-objcopy

# the commit the bring-up image says it was built from (its banner; -dirty for local changes)
BUILD_ID := $(shell git rev-parse --short=10 HEAD 2>/dev/null || echo local)$(shell git diff --quiet HEAD -- . 2>/dev/null || echo -dirty)

all: build/dumper.bin build/bringup.bin

build:
	mkdir -p build

build/dumper.o: dumper/dumper.c | build
	$(CC) $(CFLAGS) -c -o $@ $<

build/dumper.elf: build/dumper.o dumper/dumper.ld
	$(LD) -T dumper/dumper.ld -o $@ build/dumper.o

build/dumper.bin: build/dumper.elf
	$(OBJCOPY) -O binary $< $@
	@n=$$(wc -c < $@); echo "dumper.bin: $$n bytes"; test $$n -le 1024

build/bringup.o: bringup/bringup.c bringup/board.h | build
	$(CC) $(CFLAGS) -DBUILD_ID='"$(BUILD_ID)"' -c -o $@ $<

build/bringup.elf: build/bringup.o bringup/bringup.ld
	$(LD) -T bringup/bringup.ld -o $@ build/bringup.o

build/bringup.bin: build/bringup.elf
	$(OBJCOPY) -O binary $< $@
	@n=$$(wc -c < $@); echo "bringup.bin: $$n bytes, build $(BUILD_ID)"; test $$n -le 61440

# cargo decides what to rebuild, so this always asks it
# (port.bin and port.elf are written under a name of their own and renamed into place: tests in
# parallel workers each run `make port`, and one must never read a file another is half-writing)
PORT_ELF := fw/target/thumbv7em-none-eabi/release/bf5rh-fw
port: | build
	cd fw && cargo build --release
	$(OBJCOPY) -O binary $(PORT_ELF) build/port.bin.$$$$ && mv -f build/port.bin.$$$$ build/port.bin
	cp $(PORT_ELF) build/port.elf.$$$$ && mv -f build/port.elf.$$$$ build/port.elf
	@n=$$(wc -c < build/port.bin); echo "port.bin: $$n bytes"; test $$n -le 61440

# the base in C (base/): every .c there, and the shared C it uses from c/common, one image
BASE_SRC := $(sort $(wildcard base/*.c))
BASE_COMMON := ../../c/common/bk4829.c
BASE_OBJ := $(patsubst base/%.c,build/base/%.o,$(BASE_SRC)) \
	$(patsubst ../../c/common/%.c,build/base/common_%.o,$(BASE_COMMON)) \
	build/base/uv21_surf.o

build/base:
	mkdir -p build/base

build/base/%.o: base/%.c $(wildcard base/*.h) bringup/board.h ../../c/common/bk4829.h | build/base
	$(CC) $(CFLAGS) -DBUILD_ID='"$(BUILD_ID)"' -c -o $@ $<

build/base/common_%.o: ../../c/common/%.c ../../c/common/%.h | build/base
	$(CC) $(CFLAGS) -c -o $@ $<

# SURF (surf/, MIT, on c/common/surf_core.inc), the same C the Rust port links
build/base/uv21_surf.o: surf/uv21_surf.c surf/uv21_surf.h ../../c/common/surf_core.inc | build/base
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -c -o $@ $<

# the sotto 1200 receiver and the module check (sotto/, MIT, with c/common/mod_core.c): the same
# archive the Rust port links; build.sh says why its flags
SOTTO_LIB := build/sotto/libsotto_uv21.a
$(SOTTO_LIB): sotto/build.sh sotto/uv21_sotto.c $(wildcard ../../c/common/mod_*.[ch] ../../c/common/sp_*.[ch] ../../c/fixed/*.[ch] ../../c/k6/sotto_pager.c) | build
	sh sotto/build.sh

build/base.elf: $(BASE_OBJ) base/base.ld $(SOTTO_LIB)
	$(LD) -T base/base.ld --gc-sections -o $@ $(BASE_OBJ) $(SOTTO_LIB)

build/base.bin: build/base.elf
	$(OBJCOPY) -O binary $< $@
	@n=$$(wc -c < $@); echo "base.bin: $$n bytes, build $(BUILD_ID)"; test $$n -le 61440

base: build/base.bin

.PHONY: all port base
