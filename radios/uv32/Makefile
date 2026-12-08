# blowfang on the Baofeng UV-32 (MIT; README.md has the plan).
#   make -C radios/uv32       build/dumper.bin: the one-page dumper (1 KB at most, checked)
#                             build/bringup.bin: the bring-up image (the 120 KB app area, checked)
#   make -C radios/uv32 base  build/base.bin: the base in C, SURF on the shared receive core
#                             (base/, emulator only so far; the 120 KB app area, checked)
# clang and lld, as the UV-21 Pro's dumper and the K6 modules use; the UV-32 is a Cortex-M0.
# SPDX-License-Identifier: MIT
CC = clang --target=thumbv6m-none-eabi
CFLAGS = -mcpu=cortex-m0 -mthumb -Oz -fomit-frame-pointer -ffreestanding -fno-builtin -nostdlib -Wall -Wextra -Werror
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
	@n=$$(wc -c < $@); echo "bringup.bin: $$n bytes, build $(BUILD_ID)"; test $$n -le 122880

# the base in C (base/): every .c there, and the shared bus and gate from c/common, one image.
# uv21_surf.c is not built on its own: base/surf.c includes it with this radio's layout, and
# base/text.c draws the UV-21 base's glyphs.
BASE_SRC := $(sort $(wildcard base/*.c))
BASE_OBJ := $(patsubst base/%.c,build/base/%.o,$(BASE_SRC)) build/base/common_bk4829.o
BASE_DEPS := $(wildcard base/*.h) bringup/board.h \
	$(wildcard ../../c/common/*.inc) ../../c/common/bk4829.h \
	../uv21/surf/uv21_surf.c ../uv21/surf/uv21_surf.h \
	../uv21/base/mono_glyphs.h

build/base:
	mkdir -p build/base

build/base/%.o: base/%.c $(BASE_DEPS) | build/base
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -DBUILD_ID='"$(BUILD_ID)"' -c -o $@ $<

build/base/common_%.o: ../../c/common/%.c ../../c/common/%.h | build/base
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -c -o $@ $<

build/base.elf: $(BASE_OBJ) base/base.ld
	$(LD) -T base/base.ld --gc-sections -o $@ $(BASE_OBJ)

build/base.bin: build/base.elf
	$(OBJCOPY) -O binary $< $@.tmp
	@n=$$(wc -c < $@.tmp); echo "base.bin: $$n bytes, build $(BUILD_ID)"; test $$n -le 122880
	mv $@.tmp $@

base: build/base.bin

.PHONY: all base
