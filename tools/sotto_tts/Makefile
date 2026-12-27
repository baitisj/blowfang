# Host tools for SottoTTS (Path B): unquantized Sotto feature extraction and
# exact UV-K6 fixed-point oracle synthesis.
# SPDX-License-Identifier: MIT

SOTTO_C ?= ../../sotto/c
CC ?= cc
CFLAGS = -O2 -Wall -Wextra -Wno-unused-parameter -Wno-unused-function -std=c99 -ffp-contract=off
SOTTO_FLAGS = -DSOTTO_V36 -DSOTTO_PITCH_THIRD

CORE_SRCS = \
	$(SOTTO_C)/sotto_model.c \
	$(SOTTO_C)/sotto_nlp.c \
	$(SOTTO_C)/sotto_codebook.c \
	$(SOTTO_C)/kissfft/kiss_fft.c \
	$(SOTTO_C)/kissfft/kiss_fftr.c

FX_SRCS = \
	$(SOTTO_C)/fixed/fx_math.c \
	$(SOTTO_C)/fixed/fx_tables.c

all: sotto_analyze_dump sotto_synth_oracle

sotto_analyze_dump: sotto_analyze_dump.c sfrm.h $(SOTTO_C)/sotto.c $(CORE_SRCS)
	$(CC) $(CFLAGS) $(SOTTO_FLAGS) -I$(SOTTO_C) -I. -o $@ sotto_analyze_dump.c $(CORE_SRCS) -lm

sotto_synth_oracle: sotto_synth_oracle.c sfrm.h $(SOTTO_C)/fixed/sotto_fx_dec.c $(FX_SRCS)
	$(CC) $(CFLAGS) $(SOTTO_FLAGS) -DFX_CHECK -DFX_NARROW_MUL -I$(SOTTO_C) -I$(SOTTO_C)/fixed -I. -o $@ sotto_synth_oracle.c $(FX_SRCS) -lm

clean:
	rm -f sotto_analyze_dump sotto_synth_oracle

.PHONY: all clean
