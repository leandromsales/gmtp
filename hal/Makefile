# SPDX-License-Identifier: GPL-2.0-only OR Apache-2.0
#
# Checks for the GMTP HAL contract (ADR-0001, docs/architecture/multi-os.md).
#
#   make -C hal check             all of the targets below
#   make -C hal header-check      gmtp_hal.h compiles standalone: C11
#                                 freestanding, C11 -nostdinc against the
#                                 port-header stub tests/ci/env_stub.h, and
#                                 C++11 -pedantic (with gmtp_hal_mock.h)
#   make -C hal test              reference mock unit tests (ASan/UBSan on),
#                                 built and run once per C compiler
#   make -C hal hygiene           CI guard rules (tests/ci/check-core-hygiene.sh)
#   make -C hal hygiene-selftest  the guard catches every rule on fixtures
#                                 and passes the false-positive traps
#   make -C hal mutation          (not in check) every violation() of the
#                                 mock has a test that fails without it
#
# Compilers: CCS="gcc clang" and CXXS="g++ clang++" (default: those found).
# Turn the sanitizers off with SAN= on hosts that lack them. The CI matrix
# (#68) adds MSVC (/std:c11 /W4 /WX) and cross targets; the compile of the
# header with GMTP_HAL_ENV_LINUX_KERNEL against kernel headers is #71.

found       = $(foreach c,$(1),$(if $(shell command -v $(c) 2>/dev/null),$(c)))
CCS        ?= $(call found,gcc clang)
CXXS       ?= $(call found,g++ clang++)
SAN        ?= -fsanitize=address,undefined -fno-omit-frame-pointer
STRICT      = -std=c11 -Wall -Wextra -Werror -pedantic
CXXSTRICT   = -std=c++11 -Wall -Wextra -Werror -pedantic
BUILD      ?= $(CURDIR)/../build/hal

ROOT  := $(abspath $(CURDIR)/..)
HDR   := $(CURDIR)/include/gmtp_hal.h
MOCKH := $(CURDIR)/mock/gmtp_hal_mock.h
MOCK  := $(CURDIR)/mock/gmtp_hal_mock.c
TEST  := $(ROOT)/tests/unit/hal/test_hal_mock.c

.PHONY: check header-check test hygiene hygiene-selftest mutation clean

check: header-check test hygiene hygiene-selftest

header-check:
	@test -n "$(CCS)" || { echo "no gcc/clang found"; exit 1; }
	@for c in $(CCS); do \
		$$c $(STRICT) -ffreestanding -fsyntax-only -x c $(HDR) || exit 1; \
		echo "header-check: $$c -std=c11 -ffreestanding OK"; \
		$$c $(STRICT) -ffreestanding -nostdinc -Wvla -fsyntax-only \
			-I$(ROOT) -DGMTP_HAL_ENV_HEADER='"tests/ci/env_stub.h"' \
			-x c $(HDR) || exit 1; \
		echo "header-check: $$c -nostdinc + tests/ci/env_stub.h OK"; \
	done
	@for c in $(CXXS); do \
		$$c $(CXXSTRICT) -fsyntax-only -x c++ $(HDR) || exit 1; \
		$$c $(CXXSTRICT) -fsyntax-only -I$(CURDIR)/include -x c++ \
			$(MOCKH) || exit 1; \
		echo "header-check: $$c -std=c++11 -pedantic OK"; \
	done

test:
	@test -n "$(CCS)" || { echo "no gcc/clang found"; exit 1; }
	@mkdir -p $(BUILD)
	@for c in $(CCS); do \
		$$c $(STRICT) $(SAN) -g -I$(CURDIR)/include -I$(CURDIR)/mock \
			$(MOCK) $(TEST) -o $(BUILD)/test_hal_mock.$$c || exit 1; \
		printf '%s: ' "$$c"; $(BUILD)/test_hal_mock.$$c || exit 1; \
	done

hygiene:
	sh $(ROOT)/tests/ci/check-core-hygiene.sh $(ROOT)

hygiene-selftest:
	@test -n "$(CCS)" || { echo "no gcc/clang found"; exit 1; }
	@for c in $(CCS); do \
		echo "hygiene-selftest with HYGIENE_CC=$$c"; \
		HYGIENE_CC=$$c sh $(ROOT)/tests/ci/hygiene-selftest.sh || exit 1; \
	done

mutation:
	@test -n "$(CCS)" || { echo "no gcc/clang found"; exit 1; }
	@for c in $(CCS); do \
		CC=$$c sh $(ROOT)/tests/unit/hal/mutation-check.sh $(ROOT) || exit 1; \
	done

clean:
	rm -rf $(BUILD)
