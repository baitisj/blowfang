# SPDX-License-Identifier: MIT
# Link probe: our platform layer + jl_shim_probe.c against JieLi's BR23 update.a (Apache-2.0).
#   make JL_UPDATE_A=/path/to/fw-AC63_BT_SDK/cpu/br23/liba/update.a PI32V2_BIN=...
# The link must close with no undefined symbol. Nothing here is flashable.
PI32V2_BIN ?= $(HOME)/tc/pi32v2-llvm-23.1.6-2-linux-x64/bin
JL_UPDATE_A ?= $(HOME)/jieli/update.a
# fw-AC63_BT_SDK fdc018de81629e21e594d677cf05f87d288be0f0 cpu/br23/liba/update.a
JL_UPDATE_SHA256 := 235b14c28fb1be016b09e16cd353c7ee37dec55073bed85a79de0c051bf80fec
CC := $(PI32V2_BIN)/clang
LD := $(PI32V2_BIN)/ld.lld
SIZE := $(PI32V2_BIN)/llvm-size
B := ../build/update
P := ../build/platform
CFLAGS := --target=pi32v2 -Os -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -Wall -Werror

all: $(B)/probe.elf

$(P)/%.o:
	$(MAKE) -C ../platform PI32V2_BIN=$(PI32V2_BIN)

$(B)/jl_shim_probe.o: jl_shim_probe.c jl_shim.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/probe.elf: $(B)/jl_shim_probe.o $(P)/crt0.o $(P)/p33.o $(P)/gpio.o ../platform/mini.ld
	echo "$(JL_UPDATE_SHA256)  $(JL_UPDATE_A)" | sha256sum -c -
	$(LD) -T ../platform/mini.ld --gc-sections $(P)/crt0.o $(P)/p33.o $(P)/gpio.o $(B)/jl_shim_probe.o $(JL_UPDATE_A) -o $@
	$(SIZE) $@

clean:
	rm -rf $(B)

.PHONY: all clean
