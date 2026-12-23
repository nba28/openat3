# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later

CC ?= cc
CFLAGS ?= -O2
CFLAGS += -std=c11 -Wall -Wextra -pedantic
LDLIBS = -lm
B = build

LIB = bits huff params riff oma dsp atrac3 atrac3_alloc atrac3_alloc1 atrac3_tuning atrac3_data atrac3_parse \
      atrac3plus atrac3plus_data atrac3plus_tab atrac3plus_parse \
      atrac3plus_analysis atrac3plus_tuning_analysis \
      atrac3plus_tones atrac3plus_gain atrac3plus_valley \
      atrac3plus_write atrac3plus_alloc atrac3plus_tuning_coding
LIBOBJ = $(LIB:%=$(B)/%.o)

all: $(B)/openat3 $(B)/at3dump $(B)/wavcmp $(B)/a3pmeasure

$(B):
	mkdir -p $(B)

$(B)/%.o: src/%.c src/*.h | $(B)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@

$(B)/%.o: tests/%.c src/*.h | $(B)
	$(CC) $(CFLAGS) -Isrc -c $< -o $@

$(B)/openat3 $(B)/at3dump $(B)/wavcmp $(B)/a3pmeasure $(B)/fuzz: $(B)/%: $(B)/%.o $(LIBOBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(B)/check: $(B)/check.o $(B)/check_coding.o $(LIBOBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

check: $(B)/check $(B)/openat3 $(B)/wavcmp
	$(B)/check

compare: all
	sh tests/compare.sh

measure: all
	sh tests/measure.sh

# ASan/UBSan build in build/sanitize, its make check and a corpus run
SANITIZE = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined
sanitize:
	CFLAGS="$(SANITIZE)" $(MAKE) B=$(B)/sanitize all check
	sh tests/sanitize.sh $(B)/sanitize

# the sanitizer build fed FUZZ mutated WAV and .at3 files each (tests/fuzz.c)
FUZZ = 300
fuzz:
	CFLAGS="$(SANITIZE)" $(MAKE) B=$(B)/sanitize $(B)/sanitize/openat3 $(B)/sanitize/at3dump \
		$(B)/sanitize/wavcmp $(B)/sanitize/fuzz
	$(B)/sanitize/fuzz $(FUZZ)

clean:
	rm -rf $(B)

.PHONY: all check compare measure sanitize fuzz clean
