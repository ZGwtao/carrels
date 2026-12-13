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
MONITORS ?= 2
CORES ?= 6
FANOUT_WINDOW ?= $(MONITORS)
WARMUP_ROUNDS ?= 2
SAMPLE_ROUNDS ?= 100
X86_BOARD ?= qemu_virt_x86
LOAD_PROFILE ?= 1
LOAD_EXTRA ?= 0
TRACE_MINUTE ?= 541
TRACE_MINUTE_COUNT ?= 1
TRACE_SAMPLE_SIZE ?= 50
TRACE_ARRIVAL_START_MS ?= 0
TRACE_ARRIVAL_WINDOW_MS ?= 60000
TRACE_TASK ?=
ifneq ($(TRACE_TASK),)
include $(CARRELS)/tasks/$(TRACE_TASK)/task.mk
endif
ifneq ($(shell test $(FANOUT_WINDOW) -ge 1 -a $(FANOUT_WINDOW) -le $(MONITORS) && echo valid),valid)
$(error FANOUT_WINDOW must be between 1 and MONITORS)
endif

export BUILD_ROOT ?= $(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(X86_BOARD)/$(MICROKIT_CONFIG)/monitors$(MONITORS)-cores$(CORES)-$(if $(TRACE_TASK),task$(TRACE_TASK),sample$(TRACE_SAMPLE_SIZE)-minute$(TRACE_MINUTE)-count$(TRACE_MINUTE_COUNT)-arrival$(TRACE_ARRIVAL_START_MS)-window$(TRACE_ARRIVAL_WINDOW_MS))

.PHONY: all qemu clean
all: $(BUILD_ROOT)/Makefile
	$(MAKE) -C $(BUILD_ROOT) MICROKIT_SDK=$(MICROKIT_SDK) all

qemu: $(BUILD_ROOT)/Makefile
	$(MAKE) -C $(BUILD_ROOT) MICROKIT_SDK=$(MICROKIT_SDK) qemu

$(BUILD_ROOT)/Makefile: fanout.mk Makefile
	mkdir -p $(dir $@)
	printf 'ROOT := %s\nCARRELS := %s\nBENCH_DIR := %s\nBUILD_DIR := %s\nMICROKIT_BOARD := %s\nMICROKIT_CONFIG := %s\nX86_BOARD := %s\nMONITORS := %s\nCORES := %s\nFANOUT_WINDOW := %s\nWARMUP_ROUNDS := %s\nSAMPLE_ROUNDS := %s\nLOAD_PROFILE := %s\nLOAD_EXTRA := %s\nTRACE_MINUTE := %s\nTRACE_MINUTE_COUNT := %s\nTRACE_SAMPLE_SIZE := %s\nTRACE_ARRIVAL_START_MS := %s\nTRACE_ARRIVAL_WINDOW_MS := %s\nTRACE_TASK := %s\n' \
		$(ROOT) $(CARRELS) $(BENCH_DIR) $(dir $@) \
		$(MICROKIT_BOARD) $(MICROKIT_CONFIG) $(X86_BOARD) \
		$(MONITORS) $(CORES) $(FANOUT_WINDOW) \
		$(WARMUP_ROUNDS) $(SAMPLE_ROUNDS) $(LOAD_PROFILE) $(LOAD_EXTRA) $(TRACE_MINUTE) $(TRACE_MINUTE_COUNT) \
		$(TRACE_SAMPLE_SIZE) $(TRACE_ARRIVAL_START_MS) $(TRACE_ARRIVAL_WINDOW_MS) $(TRACE_TASK) > $@
	cat fanout.mk >> $@

clean:
	rm -rf $(BUILD_ROOT)
