# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif

override MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export CARRELS ?= $(abspath ../..)
export ROOT ?= $(CARRELS)
BUILD_DEFAULTS := $(CARRELS)/config/build-defaults.sh
DEFAULT_MICROKIT_BOARD := $(shell . $(BUILD_DEFAULTS); printf '%s' "$$MICROKIT_BOARD")
export MICROKIT_BOARD ?= $(DEFAULT_MICROKIT_BOARD)
export MICROKIT_CONFIG ?= smp-benchmark
export BENCH_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
BENCH_CORES ?= 2
BENCH_PAYLOAD_SPIN_ITERATIONS ?= 0
BENCH_MONITOR_FPU ?= 0
# Select each Protocon's mapped image/program capacities at system generation.
APPLICATION_TIER ?= small
ifneq ($(filter $(APPLICATION_TIER),small medium large),$(APPLICATION_TIER))
$(error APPLICATION_TIER must be small, medium, or large)
endif
PROTOCONS_PER_CORE ?= 4
ifeq ($(MICROKIT_BOARD),x86_64_generic)
X86_BOARD ?= qemu_virt_x86
MAX_BENCH_CORES := 8
else
MAX_BENCH_CORES := 4
endif

ifeq ($(filter $(BENCH_CORES),$(shell seq 1 $(MAX_BENCH_CORES))),)
$(error BENCH_CORES must be between 1 and $(MAX_BENCH_CORES))
endif

ifneq ($(BENCH_PAYLOAD_SPIN_ITERATIONS),0)
SPIN_VARIANT := -spin$(BENCH_PAYLOAD_SPIN_ITERATIONS)
endif
ifeq ($(MICROKIT_BOARD),x86_64_generic)
# The FPU choice changes linked code; use separate build trees.
X86_BUILD_VARIANT := cores$(BENCH_CORES)-fpu$(BENCH_MONITOR_FPU)$(SPIN_VARIANT)
export BUILD_ROOT ?= \
	$(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(X86_BOARD)/$(MICROKIT_CONFIG)/$(X86_BUILD_VARIANT)-$(APPLICATION_TIER)
else
export BUILD_ROOT ?= \
	$(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)/cores$(BENCH_CORES)$(SPIN_VARIANT)-$(APPLICATION_TIER)
endif

MODES := centralised distributed

.PHONY: all qemu-centralised qemu-distributed clean clobber $(MODES)
all: $(MODES)

$(MODES): %: $(BUILD_ROOT)/%/Makefile
	$(MAKE) -C $(BUILD_ROOT)/$@ MICROKIT_SDK=$(MICROKIT_SDK) all

qemu-centralised: $(BUILD_ROOT)/centralised/Makefile
	$(MAKE) -C $(BUILD_ROOT)/centralised MICROKIT_SDK=$(MICROKIT_SDK) qemu

qemu-distributed: $(BUILD_ROOT)/distributed/Makefile
	$(MAKE) -C $(BUILD_ROOT)/distributed MICROKIT_SDK=$(MICROKIT_SDK) qemu

$(BUILD_ROOT)/%/Makefile: scaling.mk Makefile
	mkdir -p $(dir $@)
	echo "ROOT := $(ROOT)" > $@
	echo "CARRELS := $(CARRELS)" >> $@
	echo "BENCH_DIR := $(BENCH_DIR)" >> $@
	echo "BUILD_DIR := $(dir $@)" >> $@
	echo "MICROKIT_BOARD := $(MICROKIT_BOARD)" >> $@
	echo "MICROKIT_CONFIG := $(MICROKIT_CONFIG)" >> $@
	echo "X86_BOARD := $(X86_BOARD)" >> $@
	echo "BENCH_CORES := $(BENCH_CORES)" >> $@
	echo "PROTOCONS_PER_CORE := $(PROTOCONS_PER_CORE)" >> $@
	echo "BENCH_MONITOR_FPU := $(BENCH_MONITOR_FPU)" >> $@
	echo "APPLICATION_TIER := $(APPLICATION_TIER)" >> $@
	echo "BENCH_PAYLOAD_SPIN_ITERATIONS := $(BENCH_PAYLOAD_SPIN_ITERATIONS)" >> $@
	echo "MONITOR_MODE := $*" >> $@
	cat scaling.mk >> $@

clean clobber:
	@for mode in $(MODES); do \
		if test -f $(BUILD_ROOT)/$$mode/Makefile; then \
			$(MAKE) -C $(BUILD_ROOT)/$$mode MICROKIT_SDK=$(MICROKIT_SDK) $@; \
		fi; \
	done
