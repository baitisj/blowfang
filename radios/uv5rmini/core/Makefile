# SPDX-License-Identifier: MIT
# The Mini update core: our start-up, shim and cable glue linked with JieLi's own update library
# and flash, cipher and pin drivers (fw-AC63_BT_SDK, Apache-2.0, LLVM bitcode archives; fetched,
# never committed).
#   make PI32V2_BIN=/path/to/pi32v2-llvm/bin JL_LIBA=/path/to/fw-AC63_BT_SDK/cpu/br23/liba
PI32V2_BIN ?= $(HOME)/tc/pi32v2-llvm-23.1.6-2-linux-x64/bin
JL_LIBA ?= $(HOME)/jieli/liba
# fw-AC63_BT_SDK fdc018de81629e21e594d677cf05f87d288be0f0 cpu/br23/liba
JL_UPDATE_SHA256 := 235b14c28fb1be016b09e16cd353c7ee37dec55073bed85a79de0c051bf80fec
JL_CPU_SHA256 := ab64317f6f697a804b7c672f5215e5e92d37b9926c19e3714e989b8a02101c4c
CC := $(PI32V2_BIN)/clang
LD := $(PI32V2_BIN)/ld.lld
AR := $(PI32V2_BIN)/llvm-ar
SIZE := $(PI32V2_BIN)/llvm-size
NM := $(PI32V2_BIN)/llvm-nm
OBJCOPY := $(PI32V2_BIN)/llvm-objcopy
B := ../build/core
CFLAGS := --target=pi32v2 -Os -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -Wall -Werror
# `make trial`: the trial build (trial.S), the same core linked at TRIAL_BASE inside another
# firmware's app.bin. BASE_BOOT_INFO_INIT is that firmware's boot_info_init, the target of the
# call at its entry (the default is the public N39 image's; tools/mini_image.py checks it).
TRIAL_BASE ?= 0x01E40000
BASE_BOOT_INFO_INIT ?= 0x01E0C900
LDDEFS :=
ifdef TRIAL
B := ../build/core-trial
CFLAGS += -DCORE_TRIAL -DTRIAL_BASE=$(TRIAL_BASE)u
LDDEFS := -DCORE_TRIAL -DTRIAL_BASE=$(TRIAL_BASE) -DBASE_BOOT_INFO_INIT=$(BASE_BOOT_INFO_INIT)
endif
# the only objects taken from cpu.a: the flash driver, the ENC cipher, the pins
JL_CPU_OBJS := \
	vm.c.o \
	encryption.c.o \
	gpio.c.o
OBJ := \
	$(B)/crt0.o \
	$(B)/core_main.o \
	$(B)/jl_boot.o \
	$(B)/jl_shim.o \
	$(B)/uart_poll.o \
	$(B)/uart_update.o \
	$(B)/p33.o \
	$(B)/gpio.o \
	$(B)/lcd.o
ifdef TRIAL
OBJ += \
	$(B)/trial.o \
	$(B)/trial_auto.o
endif

all: $(B)/core.elf $(B)/core.bin

trial:
	$(MAKE) TRIAL=1 all

# the core as it lies in app.bin: code, constants, then the RAM code and data's load image
$(B)/core.bin: $(B)/core.elf
	$(OBJCOPY) -O binary $< $@

$(B)/%.o: %.c jl.h ../platform/ac695n.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/%.o: ../platform/%.c ../platform/ac695n.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/%.o: %.S
	@mkdir -p $(B)
	$(CC) --target=pi32v2 -c $< -o $@

$(B)/core.ld: core.ld Makefile
	@mkdir -p $(B)
	$(CC) -E -P -x c $(LDDEFS) $< -o $@

$(B)/jl/.done: $(JL_LIBA)/cpu.a $(JL_LIBA)/update.a
	@mkdir -p $(B)/jl
	echo "$(JL_UPDATE_SHA256)  $(JL_LIBA)/update.a" | sha256sum -c -
	echo "$(JL_CPU_SHA256)  $(JL_LIBA)/cpu.a" | sha256sum -c -
	cd $(B)/jl && $(AR) x $(abspath $(JL_LIBA)/cpu.a) $(JL_CPU_OBJS)
	touch $@

$(B)/core.elf: $(OBJ) $(B)/jl/.done $(B)/core.ld
	$(LD) -T $(B)/core.ld --gc-sections --orphan-handling=warn --plugin-opt=-pi32v2-large-program -Map=$(B)/core.map \
		$(OBJ) $(addprefix $(B)/jl/,$(JL_CPU_OBJS)) $(JL_LIBA)/update.a -o $@ 2> $(B)/link.log; \
		st=$$?; grep -v -E "\((\.debug_[a-z]+|\.symtab|\.shstrtab|\.strtab)\) is being placed" $(B)/link.log; \
		test $$st -eq 0
	# every section of JieLi's objects must have a place the linker script names
	! grep -v -E "\((\.debug_[a-z]+|\.symtab|\.shstrtab|\.strtab)\) is being placed" $(B)/link.log | grep .
	# no constant but the strings may lie in the flash: the RAM routines read constants while
	# the flash cannot be read (core.ld)
	! grep -E "^ *1e[0-9a-f]{5} .*\(\.rodata" $(B)/core.map | grep -v "(\.rodata\.str"
	$(SIZE) $@
	! $(NM) $@ | grep -E ' [TtDdBb] (uart_isr|dual_bank_update_loop|norflash_update_loop)$$'
	# the linked code looked over for the compiler's known faults (README "Compiler faults");
	# an ELF that shows one is taken away, so that no core is made from it
	PI32V2_BIN=$(PI32V2_BIN) python3 ../tools/pi32_lint.py $@ || { rm -f $@; exit 1; }
ifdef TRIAL
	# trial_after_update runs before crt0: it may name the record and the stamp, nothing else
	! $(PI32V2_BIN)/llvm-objdump -r $(B)/trial_auto.o | grep -E '^[0-9a-f]+ ' | grep -v -E ' (UPDATA_BEG|trial_stamp)(\+0x[0-9a-f]+)?$$'
endif

clean:
	rm -rf $(B)

.PHONY: all trial clean
