# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := qemu_virt_aarch64 maaxboard
PROTOCONS_PER_CORE ?= 4
PROTOCON_COUNT := $(shell expr $(BENCH_CORES) \* $(PROTOCONS_PER_CORE))
CORE_IDS_1 := 0
CORE_IDS_2 := 0 1
CORE_IDS_3 := 0 1 2
CORE_IDS_4 := 0 1 2 3
CORE_IDS := $(CORE_IDS_$(BENCH_CORES))
MONITOR_IDS := $(if $(filter distributed,$(MONITOR_MODE)),$(CORE_IDS),0)
PROTOCON_IDS := $(shell seq 0 $$(($(PROTOCON_COUNT) - 1)))

UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
CONTAINER_DIR := $(BENCH_DIR)
TOOLCHAIN := clang
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
SDDF := $(CARRELS)/dep/sddf
LIBMICROKITCO_PATH := $(CARRELS)/dep/libmicrokitco
SYSTEM_FILE := bench_monitor_scaling.system
IMAGE_FILE := bench_monitor_scaling-$(MONITOR_MODE).img
REPORT_FILE := report.txt
# The SMP SDK image is built for four QEMU CPUs. BENCH_CORES selects how many
# of those CPUs host an issuer and four Protocons.
QEMU_CPUS := 4
COMPONENTS_VMM := 0

BENCH_WARMUP_ROUNDS ?= 100
BENCH_SAMPLE_ROUNDS ?= 1000
BENCH_BATCH_SIZE ?= 4
BENCH_CONFIG_STAMP := \
	.bench-config-$(BENCH_CORES)-$(BENCH_WARMUP_ROUNDS)-$(BENCH_SAMPLE_ROUNDS)-$(BENCH_BATCH_SIZE)
CFLAGS += \
	-DCARRELS_PROFILE \
	-DISSUER_COUNT=$(BENCH_CORES) \
	-DMONITOR_DISTRIBUTED=$(if $(filter distributed,$(MONITOR_MODE)),1,0) \
	-DWARMUP_ROUNDS=$(BENCH_WARMUP_ROUNDS) \
	-DSAMPLE_ROUNDS=$(BENCH_SAMPLE_ROUNDS) \
	-DBATCH_SIZE=$(BENCH_BATCH_SIZE)
PC_MONITOR_CFLAGS := \
	-fno-builtin \
	-DPRINTF_DISABLE_SUPPORT_FLOAT \
	-DPRINTF_DISABLE_SUPPORT_EXPONENTIAL
ifneq ($(BENCH_MONITOR_FPU),1)
PC_MONITOR_CFLAGS += -mgeneral-regs-only
PC_LIBTRUSTEDLO_CFLAGS := $(PC_MONITOR_CFLAGS)
PC_LIBMICROKITCO_CFLAGS := $(PC_MONITOR_CFLAGS) -DLIBCO_AARCH64_GENERAL_REGS_ONLY
else
PC_LIBTRUSTEDLO_CFLAGS := $(PC_MONITOR_CFLAGS)
PC_LIBMICROKITCO_CFLAGS := $(PC_MONITOR_CFLAGS)
endif

include $(ROOT)/mk/components.mk

LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
METAPROGRAM := $(BENCH_DIR)/meta.py
SDFGEN_PYTHONPATH ?=
META_PYTHONPATH := $(CARRELS)/examples/simple/meta$(if $(SDFGEN_PYTHONPATH),:$(SDFGEN_PYTHONPATH))
LAYOUT_ARGS := \
	--vm-layout $(PROTOCON_VM_LAYOUT) \
	--monitor-vm-layout $(CONTAINER_COMPONENT_DIR)/config/monitor_vm_layout.py

MONITOR_IMAGES := $(addsuffix .elf,$(addprefix monitor,$(MONITOR_IDS)))
ISSUER_IMAGES := $(addsuffix .elf,$(addprefix benchmark_issuer,$(CORE_IDS)))

INFRA_IMAGES := \
	timer_driver.elf \
	serial_driver.elf serial_virt_rx.elf serial_virt_tx.elf \
	eth_driver.elf network_virt_rx.elf network_virt_tx.elf \
	network_vswitch.elf network_copy.elf \
	monitor.elf protocon.elf trampoline.elf ramfs_server.elf \
	$(MONITOR_IMAGES) $(ISSUER_IMAGES)

PAYLOAD_IMAGES := nop-native.img
RAMFS_PHASE1_STAMP := .ramfs-phase1
RAMFS_PHASE2_STAMP := .ramfs-phase2
PATCH_STAMP := .patched

$(BENCH_CONFIG_STAMP):
	rm -f .bench-config-*
	touch $@

issuer.o: $(BENCH_DIR)/issuer.c $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

benchmark_payload.o: $(BENCH_DIR)/package_payload.S nop-native.img
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DBENCHMARK_PAYLOAD_PATH=\"$(abspath nop-native.img)\" $< -o $@

benchmark_issuer.elf: issuer.o benchmark_payload.o \
		$(PC_LIBMICROKITCO_OBJ) pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ $(LIBS) -o $@

$(ISSUER_IMAGES): benchmark_issuer.elf
	cp $< $@

$(MONITOR_IMAGES): monitor.elf
	cp $< $@

nop-native.o: $(BENCH_DIR)/nop_native.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

nop-native.elf: nop-native.o pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib -Ttext=0x2800000 $^ $(LIBS) -o $@

nop-native.img: nop-native.elf $(BENCH_DIR)/nop.mf $(CARRELS)/tools/service-helper.py
	$(PYTHON) $(CARRELS)/tools/service-helper.py \
		--mf $(BENCH_DIR)/nop.mf --elf $< -o $@

$(INFRA_IMAGES) $(PAYLOAD_IMAGES): libsddf_util.a

# The board-specific Ethernet ELF is an intermediate prerequisite of
# eth_driver.elf and its component makefile does not express this archive
# dependency. Keep parallel first builds deterministic.
eth_driver_virtio.elf eth_driver_imx.elf: libsddf_util.a

$(SYSTEM_FILE): $(METAPROGRAM) $(INFRA_IMAGES) $(DTB)
	PYTHONPATH=$(META_PYTHONPATH) $(PYTHON) -B $(METAPROGRAM) \
		--sddf $(SDDF) --board $(MICROKIT_BOARD) --dtb $(DTB) \
		--output . --sdf $@ --objcopy $(OBJCOPY) $(LAYOUT_ARGS) \
		--mode $(MONITOR_MODE) --cores $(BENCH_CORES) \
		--protocons-per-core $(PROTOCONS_PER_CORE) \
		$(if $(filter 1,$(BENCH_MONITOR_FPU)),--monitor-fpu)

$(RAMFS_PHASE1_STAMP): $(SYSTEM_FILE)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o bench_monitor_scaling.seed.img -r report.seed.txt
	@for monitor in $(MONITOR_IDS); do \
		cp build/delegation/container_monitor$$monitor.dlg \
			container_monitor$$monitor.dlg; \
	done
	touch $@

define build_monitor_ramfs
	$(PYTHON) $(CARRELS)/tools/prepare_ramfs_rootfs.py \
		monitor $(BUILD_DIR) $(BUILD_DIR)/uk/monitor$(1)-rootfs \
		--monitor-name container_monitor$(1) \
		--symbol-offset $(2) --symbol-count $(3)
	$(call ukf_build_svc,ramfs,LIONSOS=$(LIONSOS) \
		UKF_SVC_LIBS=$(BENCH_DIR)/ramfs_gate \
		UKF_SVC_BUILD=$(BUILD_DIR)/uk/monitor$(1) \
		UKF_SVC_ROOTFS=$(BUILD_DIR)/uk/monitor$(1)-rootfs)
	cp $(BUILD_DIR)/uk/monitor$(1)/ramfs-server.elf monitor$(1)_fs.elf;
endef

$(RAMFS_PHASE2_STAMP): $(RAMFS_PHASE1_STAMP) $(PAYLOAD_IMAGES)
	$(foreach monitor,$(MONITOR_IDS),\
		$(call build_monitor_ramfs,$(monitor),\
			$(if $(filter centralised,$(MONITOR_MODE)),0,$(shell expr $(monitor) \* $(PROTOCONS_PER_CORE))),\
			$(if $(filter centralised,$(MONITOR_MODE)),$(PROTOCON_COUNT),$(PROTOCONS_PER_CORE))))
	touch $@

define patch_monitor
	$(OBJCOPY) --update-section .monitor_topology=monitor_topology$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .monitor_requesters=monitor_requesters$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .serial_client_config=serial_client_container_monitor$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .fs_client_config=fs_client_container_monitor$(1).data monitor$(1).elf;
endef

$(PATCH_STAMP): $(RAMFS_PHASE2_STAMP) $(INFRA_IMAGES)
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_driver_config=serial_driver_config.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx.data serial_virt_tx.elf
	$(OBJCOPY) --update-section .serial_virt_rx_config=serial_virt_rx.data serial_virt_rx.elf
	$(OBJCOPY) --update-section .device_resources=ethernet_driver_device_resources.data eth_driver.elf
	$(OBJCOPY) --update-section .net_driver_config=net_driver.data eth_driver.elf
	$(OBJCOPY) --update-section .net_virt_rx_config=net_virt_rx.data network_virt_rx.elf
	$(OBJCOPY) --update-section .net_virt_tx_config=net_virt_tx.data network_virt_tx.elf
	$(OBJCOPY) --update-section .net_vswitch_config=net_vswitch.data network_vswitch.elf
	$(foreach monitor,$(MONITOR_IDS),$(call patch_monitor,$(monitor)))
	$(OBJCOPY) --update-section .net_vswitch_orchestrator_config=net_vswitch_orchestrator.data monitor0.elf
	$(foreach monitor,$(filter-out 0,$(MONITOR_IDS)),\
		$(OBJCOPY) --update-section .net_vswitch_orchestrator_config=net_vswitch_orchestrator.data monitor$(monitor).elf;)
	$(foreach issuer,$(CORE_IDS),\
		$(OBJCOPY) --update-section .serial_client_config=serial_client_benchmark_issuer$(issuer).data benchmark_issuer$(issuer).elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_benchmark_issuer$(issuer).data benchmark_issuer$(issuer).elf;)
	$(foreach monitor,$(MONITOR_IDS),\
		$(OBJCOPY) --update-section .fs_server_config=fs_server_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .serial_client_config=serial_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf;)
	$(foreach monitor,$(filter-out $(lastword $(MONITOR_IDS)),$(MONITOR_IDS)),\
		$(OBJCOPY) --update-section .bench_ramfs_gate=monitor$(monitor)_fs_start.data monitor$(monitor)_fs.elf;)
	@for i in $(PROTOCON_IDS); do \
		cp network_copy.elf network_copy$$i.elf; \
		$(OBJCOPY) --update-section \
			.net_copy_config=net_copy_protocon$${i}_net_copier.data \
			network_copy$$i.elf; \
	done
	touch $@

$(IMAGE_FILE) $(REPORT_FILE): $(SYSTEM_FILE) $(PATCH_STAMP)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o $(IMAGE_FILE) -r $(REPORT_FILE)

.PHONY: all qemu clean clobber
all: $(IMAGE_FILE)

qemu: $(IMAGE_FILE)
	$(QEMU) $(QEMU_ARCH_ARGS) $(QEMU_NET_ARGS) -nographic \
		-netdev user,id=netdev0 -global virtio-mmio.force-legacy=false \
		-d guest_errors -m size=4G -smp $(QEMU_CPUS)

clean::
	rm -f *.o *.elf *.img *.data *.json *.system report*.txt \
		.bench-config-* $(RAMFS_PHASE1_STAMP) $(RAMFS_PHASE2_STAMP) $(PATCH_STAMP)

clobber:: clean
	rm -rf build symbols uk
