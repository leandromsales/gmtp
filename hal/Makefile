# SPDX-License-Identifier: GPL-2.0-only
#
# Checks for the GMTP HAL contract (ADR-0001, docs/architecture/multi-os.md).
#
#   make -C hal check          header-check + test + hygiene
#   make -C hal header-check   gmtp_hal.h compiles standalone, freestanding
#   make -C hal test           reference mock unit tests (ASan/UBSan on)
#   make -C hal hygiene        CI guard rules (tests/ci/check-core-hygiene.sh)
#
# Override compilers with HEADER_CCS="gcc clang" and CC=..., and turn the
# sanitizers off with SAN= on hosts that lack them. The CI matrix (#68)
# adds MSVC (/std:c11 /W4 /WX) and cross targets.

HEADER_CCS ?= $(foreach c,gcc clang,$(if $(shell command -v $(c) 2>/dev/null),$(c)))
CC         ?= cc
SAN        ?= -fsanitize=address,undefined -fno-omit-frame-pointer
STRICT      = -std=c11 -Wall -Wextra -Werror -pedantic
BUILD      ?= $(CURDIR)/../build/hal

ROOT  := $(CURDIR)/..
HDR   := $(CURDIR)/include/gmtp_hal.h
MOCK  := $(CURDIR)/mock/gmtp_hal_mock.c
TEST  := $(ROOT)/tests/unit/hal/test_hal_mock.c

.PHONY: check header-check test hygiene clean

check: header-check test hygiene

header-check:
	@test -n "$(HEADER_CCS)" || { echo "no gcc/clang found"; exit 1; }
	@for c in $(HEADER_CCS); do \
		$$c $(STRICT) -ffreestanding -fsyntax-only -x c $(HDR) || exit 1; \
		echo "header-check: $$c -std=c11 -ffreestanding OK"; \
	done

test:
	@mkdir -p $(BUILD)
	$(CC) $(STRICT) $(SAN) -g -I$(CURDIR)/include -I$(CURDIR)/mock \
		$(MOCK) $(TEST) -o $(BUILD)/test_hal_mock
	$(BUILD)/test_hal_mock

hygiene:
	sh $(ROOT)/tests/ci/check-core-hygiene.sh $(ROOT)

clean:
	rm -rf $(BUILD)
