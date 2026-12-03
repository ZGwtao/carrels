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
PROTOCONS_PER_CORE ?= 4
ifeq ($(MICROKIT_BOARD),x86_64_generic)
X86_BOARD ?= qemu_virt_x86
BENCH_MONITOR_FPU ?= 1
else
BENCH_MONITOR_FPU ?= 0
endif

ifeq ($(filter $(BENCH_CORES),1 2 3 4),)
$(error BENCH_CORES must be one of: 1 2 3 4)
endif

ifeq ($(MICROKIT_BOARD),x86_64_generic)
export BUILD_ROOT ?= \
	$(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(X86_BOARD)/$(MICROKIT_CONFIG)/cores$(BENCH_CORES)
else
export BUILD_ROOT ?= \
	$(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)/cores$(BENCH_CORES)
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
	echo "MONITOR_MODE := $*" >> $@
	cat scaling.mk >> $@

clean clobber:
	@for mode in $(MODES); do \
		if test -f $(BUILD_ROOT)/$$mode/Makefile; then \
			$(MAKE) -C $(BUILD_ROOT)/$$mode MICROKIT_SDK=$(MICROKIT_SDK) $@; \
		fi; \
	done
