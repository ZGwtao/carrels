# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif

override MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export CARRELS ?= $(abspath ../..)
export ROOT ?= $(CARRELS)
export MICROKIT_BOARD ?= qemu_virt_aarch64
export MICROKIT_CONFIG ?= smp-debug
export BENCH_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ifeq ($(MICROKIT_BOARD),x86_64_generic)
X86_BOARD ?= qemu_virt_x86
export BUILD_DIR ?= $(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(X86_BOARD)/$(MICROKIT_CONFIG)
else
export BUILD_DIR ?= $(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)
endif

.PHONY: all qemu
all qemu: $(BUILD_DIR)/Makefile
	$(MAKE) -C $(BUILD_DIR) MICROKIT_SDK=$(MICROKIT_SDK) $@

$(BUILD_DIR)/Makefile: pd_memory.mk Makefile
	mkdir -p $(BUILD_DIR)
	echo "ROOT := $(ROOT)" > $@
	echo "CARRELS := $(CARRELS)" >> $@
	echo "BENCH_DIR := $(BENCH_DIR)" >> $@
	echo "BUILD_DIR := $(BUILD_DIR)" >> $@
	echo "MICROKIT_BOARD := $(MICROKIT_BOARD)" >> $@
	echo "MICROKIT_CONFIG := $(MICROKIT_CONFIG)" >> $@
	echo "X86_BOARD := $(X86_BOARD)" >> $@
	cat pd_memory.mk >> $@
