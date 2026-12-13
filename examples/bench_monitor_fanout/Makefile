# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif

override MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export CARRELS ?= $(abspath ../..)
export ROOT ?= $(CARRELS)
export MICROKIT_BOARD ?= x86_64_generic
export MICROKIT_CONFIG ?= smp-debug
export BENCH_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
X86_BOARD ?= qemu_virt_x86
MONITORS ?= 32
CORES ?= 1
MODE ?= window

FANOUT_WINDOW ?= $(MONITORS)
WARMUP_ROUNDS ?= 2
SAMPLE_ROUNDS ?= 100

# Offered arrivals per second per Monitor, with independent measurement windows.
LOAD_RATES ?= 500,1000,1500,2000,2500,3000,3500,4000
LOAD_WARMUP_MS ?= 500
LOAD_MEASURE_MS ?= 5000
LOAD_REPEATS ?= 3

ifeq ($(filter $(MODE),window load),)
$(error MODE must be window or load)
endif
ifneq ($(shell test $(FANOUT_WINDOW) -ge 1 -a $(FANOUT_WINDOW) -le $(MONITORS) && echo valid),valid)
$(error FANOUT_WINDOW must be between 1 and MONITORS)
endif

BUILD_VARIANT := monitors$(MONITORS)-cores$(CORES)-window$(FANOUT_WINDOW)
ifeq ($(MODE),load)
BUILD_VARIANT := $(BUILD_VARIANT)-load
endif
BUILD_PLATFORM := $(MICROKIT_BOARD)/$(X86_BOARD)/$(MICROKIT_CONFIG)
export BUILD_ROOT ?= $(BENCH_DIR)/build/$(BUILD_PLATFORM)/$(BUILD_VARIANT)

.PHONY: all qemu clean
all qemu: $(BUILD_ROOT)/Makefile
	$(MAKE) -C $(BUILD_ROOT) MICROKIT_SDK=$(MICROKIT_SDK) $@

# Keep the generated Makefile explicit: these values define the workload.
$(BUILD_ROOT)/Makefile: fanout.mk Makefile
	mkdir -p $(dir $@)
	echo "ROOT := $(ROOT)" > $@
	echo "CARRELS := $(CARRELS)" >> $@
	echo "BENCH_DIR := $(BENCH_DIR)" >> $@
	echo "BUILD_DIR := $(dir $@)" >> $@
	echo "MICROKIT_BOARD := $(MICROKIT_BOARD)" >> $@
	echo "MICROKIT_CONFIG := $(MICROKIT_CONFIG)" >> $@
	echo "X86_BOARD := $(X86_BOARD)" >> $@
	echo "MONITORS := $(MONITORS)" >> $@
	echo "CORES := $(CORES)" >> $@
	echo "MODE := $(MODE)" >> $@
	echo "FANOUT_WINDOW := $(FANOUT_WINDOW)" >> $@
	echo "WARMUP_ROUNDS := $(WARMUP_ROUNDS)" >> $@
	echo "SAMPLE_ROUNDS := $(SAMPLE_ROUNDS)" >> $@
	echo "LOAD_RATES := $(LOAD_RATES)" >> $@
	echo "LOAD_WARMUP_MS := $(LOAD_WARMUP_MS)" >> $@
	echo "LOAD_MEASURE_MS := $(LOAD_MEASURE_MS)" >> $@
	echo "LOAD_REPEATS := $(LOAD_REPEATS)" >> $@
	cat fanout.mk >> $@

clean:
	rm -rf $(BUILD_ROOT)
