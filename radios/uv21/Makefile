# blowfang on the Baofeng UV-21 Pro (MIT; README.md has the plan).
#   make -C radios/uv21       build/dumper.bin: the one-page dumper (1 KB at most, checked)
#                             build/bringup.bin: the bring-up image (the 60 KB app area, checked)
#   make -C radios/uv21 base  build/base.bin: the radio's image, the base in C (MIT, base/README.md;
#                             the 60 KB app area at most, checked)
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

# the base in C (base/): every .c there, and the shared C it uses from c/common, one image
BASE_SRC := $(sort $(wildcard base/*.c))
BASE_COMMON := ../../c/common/bk4829.c \
	../../c/common/bk_power.c \
	../../c/common/mic.c
BASE_OBJ := $(patsubst base/%.c,build/base/%.o,$(BASE_SRC)) \
	$(patsubst ../../c/common/%.c,build/base/common_%.o,$(BASE_COMMON)) \
	build/base/uv21_surf.o

build/base:
	mkdir -p build/base

build/base/%.o: base/%.c $(wildcard base/*.h) bringup/board.h ../../c/common/bk4829.h ../../c/common/bk_rx.inc ../../c/common/bk_power.h ../../c/common/mic.h | build/base
	$(CC) $(CFLAGS) -DBK_TX -DBUILD_ID='"$(BUILD_ID)"' -c -o $@ $<

# (BK_TX: the shared bus gates every write with tx.c's bk_tx_gate; c/common/bk4829.c)
build/base/common_%.o: ../../c/common/%.c ../../c/common/%.h | build/base
	$(CC) $(CFLAGS) -DBK_TX -ffunction-sections -fdata-sections -c -o $@ $<

# SURF (surf/, MIT, on c/common/surf_core.inc and bk_rx.inc)
build/base/uv21_surf.o: surf/uv21_surf.c surf/uv21_surf.h ../../c/common/surf_core.inc ../../c/common/bk_rx.inc ../../c/common/surf_rx1.inc | build/base
	$(CC) $(CFLAGS) -ffunction-sections -fdata-sections -c -o $@ $<

# the sotto 1200 receiver and the module check (sotto/, MIT, with c/common/mod_core.c): the same
# archive sotto/build.sh makes from the K6 pager's sources; build.sh says why its flags
SOTTO_LIB := build/sotto/libsotto_uv21.a
$(SOTTO_LIB): \
		sotto/build.sh \
		sotto/uv21_sotto.c \
		sotto/uv21_tts.c \
		sotto/uv21_tts.h \
		sotto/uv21_tts_words.h \
		sotto/loud.h \
		sotto/tts_loud.h \
		$(wildcard \
			../../c/common/mod_*.[ch] \
			../../c/common/sp_*.[ch] \
			../../c/fixed/*.[ch] \
			../../c/k6/sotto_pager.c \
			../../sotto/c/tts/stts_net.[ch] \
			../../sotto/c/tts/voices/micro.stts \
			sotto/tts_voice.py) \
		| build
	sh sotto/build.sh

build/base.elf: $(BASE_OBJ) base/base.ld $(SOTTO_LIB)
	$(LD) -T base/base.ld --gc-sections -o $@ $(BASE_OBJ) $(SOTTO_LIB)

# (base.bin is written under a name of its own, its size checked there, and only then renamed into
# place: tests in parallel workers each run `make base`, one must never read a file another is
# half-writing, and an image past the 60 KB app area must never be left as build/base.bin, newer
# than base.elf, for the next make to take as done: it goes to base.bin.too-big instead. lld and
# clang already write their outputs that way)
build/base.bin: build/base.elf
	@t=$@.$$$$; $(OBJCOPY) -O binary $< $$t && n=$$(wc -c < $$t) && \
	echo "base.bin: $$n bytes, build $(BUILD_ID)" && \
	if [ $$n -le 61440 ]; then mv -f $$t $@; else mv -f $$t $@.too-big; echo "past the 60 KB app area"; exit 1; fi

base: build/base.bin

.PHONY: all base
