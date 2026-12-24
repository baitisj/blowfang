# SPDX-License-Identifier: MIT
# The BLOWFANG system image for the Mini (main.c, MIT), with the core's cable UART (Apache-2.0)
# and JieLi's pin routines (fw-AC63_BT_SDK cpu.a gpio.c.o, Apache-2.0; fetched, never committed).
#   make PI32V2_BIN=/path/to/pi32v2-llvm/bin JL_LIBA=/path/to/fw-AC63_BT_SDK/cpu/br23/liba
#   make trial ...      the same image linked behind the trial core (0x01E4C000)
# The result, $(B)/system.img, is the image with the head the core checks.
PI32V2_BIN ?= $(HOME)/tc/pi32v2-llvm-23.1.8-5-linux-x64/bin
JL_LIBA ?= $(HOME)/jieli/liba
JL_CPU_SHA256 := ab64317f6f697a804b7c672f5215e5e92d37b9926c19e3714e989b8a02101c4c
JL_BTCTRLER_SHA256 := f63db0097b5d41096b3228ca038898f317694d6d293d1ba48beddfab85778869
JL_CRYPTO_SHA256 := fd52fcc04f5d060fbcdf31dc26f83de4da6df1f7fcad860342312070e4636751
JL_SYSTEM_SHA256 := a25578a49c5ea2d13085227f86467bd8e08572846367adf7ff60c60ba2471e70
RT_BUILTINS := $(PI32V2_BIN)/../lib/clang/23/lib/pi32v2/libclang_rt.builtins.a
CC := $(PI32V2_BIN)/clang
LD := $(PI32V2_BIN)/ld.lld
AR := $(PI32V2_BIN)/llvm-ar
SIZE := $(PI32V2_BIN)/llvm-size
OBJCOPY := $(PI32V2_BIN)/llvm-objcopy
PYTHON ?= python3
B := ../build/system
SYSTEM_BASE := 0x01E0C000
SYSTEM_END := 0x01E78000
ifdef TRIAL
B := ../build/system-trial
SYSTEM_BASE := 0x01E4C000
# behind the trial core the base firmware's app area ends sooner (tools/mini_image.py _pack: the
# area's length less the packer's 0x30-byte tail, from app.bin's 0x01E00100): a bigger image fails here
SYSTEM_END := 0x01E77E1C
endif
CFLAGS := --target=pi32v2 -Os -ffreestanding -fno-builtin -ffunction-sections -fdata-sections -Wall -Werror
# image 14: the image's own C built for size, -Oz, to make room in the trial place (179,740
# bytes): the screens, cable words, store, keys and setup, and bt.c's shim around JieLi's
# controller (-Oz keeps bt_run's helpers out of line: -1,159 B; the controller's own code is
# JieLi's bitcode with its own attributes). The encoder (enc.c, sotto's hot loops) and the
# cable's receive path (uart_poll.c) stay -Os
OZ := \
	$(B)/main.o \
	$(B)/rf.o \
	$(B)/cal.o \
	$(B)/bk_power.o \
	$(B)/keylock.o \
	$(B)/wdog.o \
	$(B)/tick.o \
	$(B)/arena.o \
	$(B)/store.o \
	$(B)/p33.o \
	$(B)/gpio.o \
	$(B)/lcd.o \
	$(B)/bt.o
$(OZ): CFLAGS += -Oz
OBJ := \
	$(B)/crt0.o \
	$(B)/main.o \
	$(B)/rf.o \
	$(B)/cal.o \
	$(B)/bk_power.o \
	$(B)/keylock.o \
	$(B)/wdog.o \
	$(B)/tick.o \
	$(B)/arena.o \
	$(B)/bt.o \
	$(B)/enc.o \
	$(B)/store.o \
	$(B)/uart_poll.o \
	$(B)/p33.o \
	$(B)/gpio.o \
	$(B)/lcd.o

all: $(B)/system.img

trial:
	$(MAKE) TRIAL=1 all

# main.c takes in the shared screen-grab lines and their LZ4 packer (c/common)
COMMON := ../../../c/common
HEADERS := \
	sys.h \
	rf.h \
	cal.h \
	tick.h \
	arena.h \
	../core/jl.h \
	../platform/ac695n.h \
	../platform/platform.h
$(B)/main.o: main.c $(HEADERS) store.h \
	$(COMMON)/keylock.h \
	$(COMMON)/scrgrab.c \
	$(COMMON)/scrgrab.h \
	$(COMMON)/lz4c.c \
	$(COMMON)/lz4c.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the receive-only RF chip driver and the timer
$(B)/rf.o: rf.c $(HEADERS) \
	$(COMMON)/bk_power.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the radio's own numbers: the factory's calibration (the settings flash, read only) and the battery
$(B)/cal.o: cal.c $(HEADERS) ../platform/setflash.h \
	$(COMMON)/bk_power.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the factory's amplifier bias tables, as every radio with this layout reads them (c/common/bk_power.c)
$(B)/bk_power.o: $(COMMON)/bk_power.c $(COMMON)/bk_power.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the global keypad lock (image 11): hold * 3 s, the state machine every radio shares (c/common/keylock.c)
$(B)/keylock.o: $(COMMON)/keylock.c $(COMMON)/keylock.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the permanent watchdog's supervisor (image 13): the one rule every radio shares (c/common/wdog.c)
$(B)/wdog.o: $(COMMON)/wdog.c $(COMMON)/wdog.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/tick.o: tick.c $(HEADERS) $(COMMON)/wdog.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# the RAM arena: the loader, and the shared check of a signed module (c/common/mod_core.c)
$(B)/arena.o: arena.c $(HEADERS) store.h \
	../mod/mini_mod.h \
	../mod/mm_arena.h \
	$(COMMON)/radio_api.h \
	$(COMMON)/mod_core.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

# Bluetooth (image 8): JieLi's dual-mode controller and the modules' own shim (mod/bt/), as
# bitcode, so that the link sees the controller's build choices (config_btctler_*) and drops
# what they switch off
BT_SHIM := \
	../mod/bt/bt_rt.c \
	../mod/bt/bt_irq.c \
	../mod/bt/bt_os.c
$(B)/bt.o: bt.c $(BT_SHIM) ../mod/mini_mod.h ../mod/mm_arena.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -flto -c $< -o $@

# sotto squish for the headset modules (image 9, Jeff's choice 2026-12-09): sotto's full analysis
# and the slim coder through the chain code the RAM module was timed with (mod/hsfull_core.h);
# mod/libc gives the declarations sotto's C includes. Until a module API calls it, the link's
# --gc-sections leaves it out.
SOTTO := ../../../sotto/c
ENC_DEPS := \
	enc.h \
	../mod/hsfull_core.h \
	../mod/slim_small.h \
	$(SOTTO)/fixed/sotto_fx_enc.c \
	$(SOTTO)/fixed/sotto_fx_slim.c \
	$(SOTTO)/fixed/fx_math.c \
	$(SOTTO)/fixed/fx_tables.c
# The encoder's hottest functions run from RAM, not through the flash cache (after image 9; the pitch
# thread's profile at 120 MHz, 12-10: about 2.6 ms of a 6.2 ms block in the first four, frame_costs
# about 0.95 ms more). Their sections are renamed .ram_text.* (sys.ld puts those in .data, which
# crt0 copies to RAM), and enc.o is built with the far-call code model, since RAM and the flash
# are 30 MB apart and a plain call reaches only 2 MB. pi32_lint runs over the linked ELF as before.
ENC_RAM := \
	harm_fit \
	fx_fft \
	fx_fft_bfly_grp \
	fx_fft_bfly1 \
	nlp_dft_pair \
	fx_nlp_dft \
	refine \
	frame_costs
$(B)/enc.o: enc.c $(ENC_DEPS) Makefile
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -mllvm -pi32v2-large-program -I ../mod -isystem ../mod/libc -c $< -o $@
	$(OBJCOPY) $(foreach f,$(ENC_RAM),--rename-section .text.$(f)=.ram_text.$(f)) $@

# the apps kept in the settings flash (image 10), and the shared check of a signed module
# (c/common/mod_core.c, taken in whole: one copy of the key)
$(B)/store.o: store.c store.h $(HEADERS) \
	../mod/mini_mod.h \
	../platform/setflash.h \
	$(COMMON)/mod_core.c \
	$(COMMON)/mod_core.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/uart_poll.o: ../core/uart_poll.c ../core/jl.h ../platform/ac695n.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DUART_TX_START -c $< -o $@

# the platform's lcd.c: -DSYS_DOG, its waits let the watchdog's supervisor look (image 13)
$(B)/lcd.o: ../platform/lcd.c ../platform/ac695n.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -DSYS_DOG -c $< -o $@

$(B)/%.o: ../platform/%.c ../platform/ac695n.h ../platform/platform.h
	@mkdir -p $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/crt0.o: ../platform/crt0.S
	@mkdir -p $(B)
	$(CC) --target=pi32v2 -c $< -o $@

$(B)/sys.ld: sys.ld ../mod/mm_arena.h Makefile
	@mkdir -p $(B)
	$(CC) -E -P -x c -I. -DSYSTEM_BASE=$(SYSTEM_BASE) -DSYSTEM_END=$(SYSTEM_END) $< -o $@

# JieLi's archives, each checked against its pinned SHA-256: the pin driver and the P33 bus
# (cpu.a), the ACL pools' allocator (system.a lbuf.c.o), the controller (btctrler.a) and the
# classic pairing's arithmetic (crypto_toolbox_Osize.a)
$(B)/jl/.done: $(JL_LIBA)/cpu.a $(JL_LIBA)/btctrler.a $(JL_LIBA)/crypto_toolbox_Osize.a $(JL_LIBA)/system.a
	@mkdir -p $(B)/jl
	echo "$(JL_CPU_SHA256)  $(JL_LIBA)/cpu.a" | sha256sum -c -
	echo "$(JL_BTCTRLER_SHA256)  $(JL_LIBA)/btctrler.a" | sha256sum -c -
	echo "$(JL_CRYPTO_SHA256)  $(JL_LIBA)/crypto_toolbox_Osize.a" | sha256sum -c -
	echo "$(JL_SYSTEM_SHA256)  $(JL_LIBA)/system.a" | sha256sum -c -
	cd $(B)/jl && $(AR) x $(abspath $(JL_LIBA)/cpu.a) gpio.c.o p33.c.o
	cd $(B)/jl && $(AR) x $(abspath $(JL_LIBA)/system.a) lbuf.c.o
	touch $@
JL_LINK := \
	$(B)/jl/gpio.c.o \
	$(B)/jl/p33.c.o \
	$(B)/jl/lbuf.c.o \
	$(JL_LIBA)/btctrler.a \
	$(JL_LIBA)/crypto_toolbox_Osize.a \
	$(RT_BUILTINS)

# the controller's P-256/P-192 steps (Secure Simple Pairing, LE SC) pass through bt.c's
# breadcrumb (__wrap_*), which then calls the library's own (__real_*)
LD_WRAP := \
	--wrap=uECC_compute_public_key \
	--wrap=uECC_shared_secret
$(B)/system.elf: $(OBJ) $(B)/jl/.done $(B)/sys.ld
	@$(LD) -T $(B)/sys.ld --gc-sections --orphan-handling=warn --plugin-opt=-pi32v2-large-program -Map=$(B)/system.map \
		$(LD_WRAP) \
		$(OBJ) $(JL_LINK) -o $@ 2> $(B)/link.log; \
		st=$$?; grep -v -E "\((\.debug_[a-z]+|\.symtab|\.shstrtab|\.strtab)\) is being placed" $(B)/link.log; \
		exit $$st
	@# JieLi's object carries debug sections; any other section the script does not place is an error.
	! grep -v -E "\((\.debug_[a-z]+|\.symtab|\.shstrtab|\.strtab)\) is being placed" $(B)/link.log | grep .
	$(SIZE) $@
	@# the linked code looked over for the compiler's known faults (README "Compiler faults");
	@# an ELF that shows one is taken away, so that no image is made from it
	PI32V2_BIN=$(PI32V2_BIN) $(PYTHON) ../tools/pi32_lint.py $@ || { rm -f $@; exit 1; }

$(B)/system.bin: $(B)/system.elf
	$(OBJCOPY) -O binary $< $@

$(B)/system.img: $(B)/system.bin
	$(PYTHON) ../tools/mini_image.py system $@ --body $< --base $(SYSTEM_BASE)

clean:
	rm -rf $(B)

.PHONY: all trial clean
