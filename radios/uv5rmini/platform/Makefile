# SPDX-License-Identifier: MIT
# The Mini platform layer (MIT, our own code) and its emulator-only bring-up image.
#   make PI32V2_BIN=/path/to/pi32v2-llvm/bin
PI32V2_BIN ?= $(HOME)/tc/pi32v2-llvm-23.1.6-2-linux-x64/bin
CC := $(PI32V2_BIN)/clang
LD := $(PI32V2_BIN)/ld.lld
SIZE := $(PI32V2_BIN)/llvm-size
B := ../build/platform
CFLAGS := --target=pi32v2 -Os -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -Wall -Werror
OBJ := \
	$(B)/crt0.o \
	$(B)/p33.o \
	$(B)/gpio.o \
	$(B)/bringup.o

all: $(B)/bringup.elf

$(B)/%.o: %.c ac695n.h platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/%.o: %.S
	@mkdir -p $(B)
	$(CC) --target=pi32v2 -c $< -o $@

$(B)/bringup.elf: $(OBJ) mini.ld
	$(LD) -T mini.ld --gc-sections $(OBJ) -o $@
	$(SIZE) $@

clean:
	rm -rf $(B)

.PHONY: all clean
