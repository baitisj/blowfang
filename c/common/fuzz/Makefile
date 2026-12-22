# libFuzzer targets for the decoders in c/common that take bytes or samples off the air.
#   make -C c/common/fuzz              build every target (clang with libFuzzer, ASan, UBSan)
#   make -C c/common/fuzz run SECS=60  run each for SECS seconds from its corpus in corpus/<name>
# A crash leaves crash-* in the current directory: rerun it with ./fuzz_<name> crash-...
# SPDX-License-Identifier: MIT
CC = clang
CFLAGS = -g -O1 -std=c99 -Wall -Wextra \
	-fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=undefined
SECS ?= 30
# a test key for mod_core: modules signed with it never reach a radio
KEY = -DMC_KEY=1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16

TARGETS = \
	fuzz_lz4d \
	fuzz_mod_core \
	fuzz_mod_rx \
	fuzz_pager_rx \
	fuzz_sotto_rx \
	fuzz_m17_rx \
	fuzz_ysf_rx \
	fuzz_fsk_rx \
	fuzz_range_rx \
	fuzz_rds

all: $(TARGETS)

fuzz_lz4d: fuzz_lz4d.c ../lz4d.c ../lz4d.h fuzz.h
	$(CC) $(CFLAGS) -o $@ fuzz_lz4d.c ../lz4d.c

fuzz_mod_core: fuzz_mod_core.c ../mod_core.c ../mod_core.h
	$(CC) $(CFLAGS) $(KEY) -o $@ fuzz_mod_core.c ../mod_core.c

fuzz_mod_rx: fuzz_mod_rx.c ../mod_rx.c ../mod_rx.h ../pager_tx.c fuzz.h
	$(CC) $(CFLAGS) -o $@ fuzz_mod_rx.c ../mod_rx.c ../pager_tx.c

fuzz_pager_rx: fuzz_pager_rx.c ../pager_rx.c ../pager_rx.h ../pager_tx.c fuzz.h
	$(CC) $(CFLAGS) -o $@ fuzz_pager_rx.c ../pager_rx.c ../pager_tx.c

fuzz_sotto_rx: fuzz_sotto_rx.c ../sotto_rx.c ../sotto_rx.h fuzz.h
	$(CC) $(CFLAGS) -o $@ fuzz_sotto_rx.c ../sotto_rx.c

fuzz_m17_rx: fuzz_demod.c ../m17_rx.c ../m17_rx.h fuzz.h
	$(CC) $(CFLAGS) -DRX_M17 -o $@ fuzz_demod.c ../m17_rx.c -lm

fuzz_ysf_rx: fuzz_demod.c ../ysf_rx.c ../ysf_rx.h fuzz.h
	$(CC) $(CFLAGS) -DRX_YSF -o $@ fuzz_demod.c ../ysf_rx.c -lm

fuzz_fsk_rx: fuzz_demod.c ../fsk_rx.c ../fsk_rx.h ../pager_tx.c fuzz.h
	$(CC) $(CFLAGS) -DRX_FSK -o $@ fuzz_demod.c ../fsk_rx.c ../pager_tx.c

fuzz_range_rx: fuzz_demod.c ../range_rx.c ../range_rx.h fuzz.h
	$(CC) $(CFLAGS) -DRX_RANGE -o $@ fuzz_demod.c ../range_rx.c -lm

fuzz_rds: fuzz_rds.c ../rds.h fuzz.h
	$(CC) $(CFLAGS) -o $@ fuzz_rds.c

# every target runs even after one finds something; the run fails if any did
run: all
	@bad=0; for t in $(TARGETS); do \
		mkdir -p corpus/$$t; \
		echo "== $$t ($(SECS) s)"; \
		if ./$$t -max_total_time=$(SECS) -max_len=4096 corpus/$$t > $$t.log 2>&1; then \
			tail -n 1 $$t.log; \
		else \
			bad=1; grep -A 30 "ERROR" $$t.log | head -n 40; \
		fi; \
	done; exit $$bad

clean:
	rm -f $(TARGETS) *.log

.PHONY: all run clean
