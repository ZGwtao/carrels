# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

ifeq ($(strip $(MICROKIT_SDK)),)
$(error MICROKIT_SDK must be specified)
endif

override MICROKIT_SDK := $(abspath $(MICROKIT_SDK))
export CARRELS ?= $(abspath ../..)
export BENCH_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
export MICROKIT_BOARD ?= qemu_virt_aarch64
export MICROKIT_CONFIG ?= smp-debug
export BUILD_ROOT ?= $(BENCH_DIR)/build/$(MICROKIT_BOARD)/$(MICROKIT_CONFIG)

ifeq ($(filter $(MICROKIT_BOARD),qemu_virt_aarch64 maaxboard),)
$(error bench_ukf_boot-vm-vs-pd supports qemu_virt_aarch64 and maaxboard)
endif

VM_BUILD := $(BUILD_ROOT)/vm
PD_BUILD := $(BUILD_ROOT)/pd

.PHONY: all vm pd qemu-vm qemu-pd clean clobber FORCE
all: vm pd

vm: $(VM_BUILD)/Makefile FORCE
	$(MAKE) -C $(VM_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) all

pd: $(PD_BUILD)/Makefile FORCE
	$(MAKE) -C $(PD_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) all

qemu-vm: $(VM_BUILD)/Makefile FORCE
	$(MAKE) -C $(VM_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) qemu

qemu-pd: $(PD_BUILD)/Makefile FORCE
	$(MAKE) -C $(PD_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) qemu

$(VM_BUILD)/Makefile: boot_vm.mk Makefile
	mkdir -p $(VM_BUILD)
	echo "CARRELS := $(CARRELS)" > $@
	echo "BENCH_DIR := $(BENCH_DIR)" >> $@
	echo "BUILD_DIR := $(VM_BUILD)" >> $@
	echo "MICROKIT_BOARD := $(MICROKIT_BOARD)" >> $@
	echo "MICROKIT_CONFIG := $(MICROKIT_CONFIG)" >> $@
	cat boot_vm.mk >> $@

$(PD_BUILD)/Makefile: boot_pd.mk Makefile
	mkdir -p $(PD_BUILD)
	echo "ROOT := $(CARRELS)" > $@
	echo "CARRELS := $(CARRELS)" >> $@
	echo "BENCH_DIR := $(BENCH_DIR)" >> $@
	echo "CONTAINER_DIR := $(BENCH_DIR)" >> $@
	echo "BUILD_DIR := $(PD_BUILD)" >> $@
	echo "MICROKIT_BOARD := $(MICROKIT_BOARD)" >> $@
	echo "MICROKIT_CONFIG := $(MICROKIT_CONFIG)" >> $@
	cat boot_pd.mk >> $@

clean:
	$(MAKE) -C $(VM_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) clean
	$(MAKE) -C $(PD_BUILD) MICROKIT_SDK=$(MICROKIT_SDK) clean

clobber:
	rm -rf $(BUILD_ROOT)

FORCE:
