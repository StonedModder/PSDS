# ps5-3ds - build and run the PSDS storage-layer host proof.
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Compiles <ps5-baseline>/native/storage.cpp against the mock syscall table
# in test_storage.cpp. The logic under test is the logic that ships.

OUT ?= ../../build/host
PS5_BASELINE ?= $(abspath ../../../../ps5-baseline)
CXX ?= c++
CXXFLAGS ?= -O2
SOURCES := test_storage.cpp $(PS5_BASELINE)/native/storage.cpp

$(OUT)/storage-tests: $(SOURCES) $(PS5_BASELINE)/native/storage.hpp Makefile
	mkdir -p "$(OUT)"
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++20 -Wall -Wextra -Wpedantic -Werror \
		-I"$(PS5_BASELINE)/native" $(SOURCES) $(LDFLAGS) -o "$@"

.PHONY: run clean
run: $(OUT)/storage-tests
	"$(OUT)/storage-tests"

clean:
	rm -f "$(OUT)/storage-tests"
