# Host-build test runner — vanilla g++, no arduino-cli.
#
# Compiles each test_*.cpp into its own binary so a failure in one
# module doesn't mask others. CI just runs `make test` from this
# directory; locally, `make test` from anywhere works too thanks to
# the absolute -I paths.
#
# To add a new module test:
#   1. Drop test_<module>.cpp into this directory.
#   2. It's picked up automatically by the wildcard below.

ROOT := $(abspath $(dir $(MAKEFILE_LIST))/..)

CXX      ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -Werror -O0 -g
# The shim provides <Arduino.h> for host builds. Listed first via -I so
# its Arduino.h wins if a real one is ever present on the host.
INCLUDES := -I $(ROOT)/test/shims -I $(ROOT)

# Per-test extra sources from src/ to link in. Header-only modules
# (e.g. tariff.h) need nothing; .cpp-backed modules name their source(s)
# here. Keeps each test binary minimal — no unused symbol baggage.
EXTRA_SRCS_test_json_scan       := $(ROOT)/src/util/json_scan.cpp
EXTRA_SRCS_test_nasa_conversions := $(ROOT)/src/nasa/conversions.cpp
EXTRA_SRCS_test_nasa_util        := $(ROOT)/src/nasa/util.cpp
# Frame-rewriter test pulls in the full NASA Packet codec — protocol_nasa
# is large but the case statements compile to little since only
# Packet::create/decode/encode + MessageSet are exercised by the test.
EXTRA_SRCS_test_frame_rewriter   := $(ROOT)/src/nasa/frame_rewriter.cpp \
                                    $(ROOT)/src/nasa/protocol_nasa.cpp \
                                    $(ROOT)/src/nasa/util.cpp
# protocol_nasa.cpp is vendored from ESPHome upstream and trips a handful
# of warnings the arduino-esp32 toolchain doesn't enforce — sprintf
# deprecated on macOS, sign-compare, unused param, missing-field-init.
# Relax just those, only for this test, so we don't have to patch the
# vendored file and create rebase friction.
EXTRA_CXXFLAGS_test_frame_rewriter := -Wno-deprecated-declarations \
                                       -Wno-sign-compare \
                                       -Wno-unused-parameter \
                                       -Wno-missing-field-initializers

SOURCES  := $(wildcard $(ROOT)/test/test_*.cpp)
BINARIES := $(SOURCES:.cpp=)

.PHONY: test clean all
all: test

# Build + run each test binary; bail on first failure so the CI log
# surfaces the broken module without scrolling past noise.
test: $(BINARIES)
	@set -e; for bin in $(BINARIES); do \
		echo "▶ $$(basename $$bin)"; \
		"$$bin"; \
	done

$(ROOT)/test/test_%: $(ROOT)/test/test_%.cpp
	$(CXX) $(CXXFLAGS) $(EXTRA_CXXFLAGS_test_$*) $(INCLUDES) $< $(EXTRA_SRCS_test_$*) -o $@

clean:
	rm -f $(BINARIES)
