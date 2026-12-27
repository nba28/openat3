# openat3 — the contributors
# SPDX-License-Identifier: LGPL-2.1-or-later

CC ?= cc
CFLAGS ?= -O2
AR ?= ar
CFLAGS += -std=c11 -Wall -Wextra -pedantic
LDLIBS = -lm
B = build
THREADS = -pthread
# for Windows: packaging/windows.rc, or the object windres makes of it
RES =

LIB = encoder bits huff params riff oma dsp atrac3 atrac3_alloc atrac3_alloc1 atrac3_tuning atrac3_data atrac3_parse \
      atrac3plus atrac3plus_data atrac3plus_tab atrac3plus_parse \
      atrac3plus_analysis atrac3plus_tuning_analysis \
      atrac3plus_tones atrac3plus_gain atrac3plus_valley \
      atrac3plus_write atrac3plus_alloc atrac3plus_tuning_coding
LIBOBJ = $(LIB:%=$(B)/%.o)

all: lib $(B)/openat3 $(B)/at3dump $(B)/wavcmp $(B)/a3pmeasure

# what an app needs: this and include/openat3.h
lib: $(B)/libopenat3.a

$(B)/libopenat3.a: $(LIBOBJ)
	rm -f $@
	$(AR) rcs $@ $^

$(B):
	mkdir -p $(B)

$(B)/%.o: src/%.c src/*.h include/*.h | $(B)
	$(CC) $(CFLAGS) -Iinclude -Isrc -c $< -o $@

$(B)/%.o: tests/%.c src/*.h include/*.h | $(B)
	$(CC) $(CFLAGS) -Iinclude -Isrc -c $< -o $@

$(B)/openat3: $(B)/openat3.o $(LIBOBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(RES) $(LDLIBS)

$(B)/at3dump $(B)/wavcmp $(B)/a3pmeasure $(B)/fuzz: $(B)/%: $(B)/%.o $(LIBOBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

$(B)/check: $(B)/check.o $(B)/check_coding.o $(LIBOBJ)
	$(CC) $(CFLAGS) -o $@ $^ $(LDLIBS)

# the public interface only, as an app links it
$(B)/api: tests/api.c include/openat3.h $(B)/libopenat3.a
	$(CC) $(CFLAGS) -Iinclude -o $@ $< $(B)/libopenat3.a $(LDLIBS) $(THREADS)

# the guide's code, run
$(B)/docs.inc: docs/INTEGRATING.md | $(B)
	awk '/^```c$$/ { on = 1; next } /^```/ { on = 0 } on' $< > $@

$(B)/docs: tests/docs.c $(B)/docs.inc include/openat3.h $(B)/libopenat3.a
	$(CC) $(CFLAGS) -Iinclude -I$(B) -o $@ $< $(B)/libopenat3.a $(LDLIBS)

check: $(B)/check $(B)/openat3 $(B)/wavcmp $(B)/api $(B)/docs
	$(B)/check
	$(B)/api
	$(B)/docs $(B)/docs.at3

# the library on several threads under ThreadSanitizer
threads:
	CFLAGS="-O1 -g -fsanitize=thread" $(MAKE) B=$(B)/threads $(B)/threads/api
	$(B)/threads/api

compare: all
	sh tests/compare.sh

measure: all
	sh tests/measure.sh

# ASan/UBSan build in build/sanitize, its make check and a corpus run; it also
# checks the prices the ATRAC3plus writer works out against what it writes
SANITIZE = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -DOPENAT3_CHECK_PRICES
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

.PHONY: all lib check threads compare measure sanitize fuzz clean
