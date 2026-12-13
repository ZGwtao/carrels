# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := qemu_virt_aarch64 x86_64_generic maaxboard
PROTOCONS_PER_CORE ?= 4
APPLICATION_TIER ?= small
PROTOCON_COUNT := $(shell expr $(BENCH_CORES) \* $(PROTOCONS_PER_CORE))
CORE_IDS := $(shell seq 0 $$(($(BENCH_CORES) - 1)))
MONITOR_IDS := $(if $(filter distributed,$(MONITOR_MODE)),$(CORE_IDS),0)

UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
CONTAINER_DIR := $(BENCH_DIR)
TOOLCHAIN := clang
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
SDDF := $(CARRELS)/dep/sddf
LIBMICROKITCO_PATH := $(CARRELS)/dep/libmicrokitco
SYSTEM_FILE := bench_monitor_scaling.system
IMAGE_FILE := bench_monitor_scaling-$(MONITOR_MODE).img
REPORT_FILE := report.txt
META_BOARD := $(MICROKIT_BOARD)
ifeq ($(MICROKIT_BOARD),x86_64_generic)
X86_BOARD ?= qemu_virt_x86
META_BOARD := $(X86_BOARD)
endif
# BENCH_CORES selects the QEMU CPUs hosting an issuer and four Protocons.
QEMU_CPUS := $(if $(filter x86_64_generic,$(MICROKIT_BOARD)),$(BENCH_CORES),4)
COMPONENTS_VMM := 0

BENCH_WARMUP_ROUNDS ?= 100
BENCH_SAMPLE_ROUNDS ?= 1000
BENCH_BATCH_SIZE ?= 4
BENCH_CONFIG_STAMP := \
	.bench-config-$(BENCH_CORES)-$(APPLICATION_TIER)-$(BENCH_WARMUP_ROUNDS)-$(BENCH_SAMPLE_ROUNDS)-$(BENCH_BATCH_SIZE)
ifeq ($(MICROKIT_BOARD),x86_64_generic)
PC_LIBTRUSTEDLO_CFLAGS += -DDLG_MAX_DELEGATORS=32 -DDELEGATION_CNODE_ROOT_BASE=32
CFLAGS += \
	-DMONITOR_MAX_REQUESTERS=8 \
	-DPC_CHILD_PER_MONITOR_MAX_NUM=32 \
	-DDLG_MAX_DELEGATORS=32 \
	-DDELEGATION_CNODE_ROOT_BASE=32
endif
CFLAGS += \
	-DCARRELS_PROFILE \
	-DISSUER_COUNT=$(BENCH_CORES) \
	-DMONITOR_DISTRIBUTED=$(if $(filter distributed,$(MONITOR_MODE)),1,0) \
	-DWARMUP_ROUNDS=$(BENCH_WARMUP_ROUNDS) \
	-DSAMPLE_ROUNDS=$(BENCH_SAMPLE_ROUNDS) \
	-DBATCH_SIZE=$(BENCH_BATCH_SIZE)
include $(ROOT)/mk/components.mk

LIBS := -lmicrokit -Tmicrokit.ld libsddf_util_debug.a
METAPROGRAM := $(BENCH_DIR)/meta.py
SDFGEN_PYTHONPATH ?=
META_PYTHONPATH := $(CARRELS)/components$(if $(SDFGEN_PYTHONPATH),:$(SDFGEN_PYTHONPATH))
LAYOUT_ARGS := \
	--vm-layout $(PROTOCON_VM_LAYOUT) \
	--monitor-vm-layout $(CONTAINER_COMPONENT_DIR)/config/monitor_vm_layout.py

MONITOR_IMAGES := $(addsuffix .elf,$(addprefix monitor,$(MONITOR_IDS)))
ISSUER_IMAGES := $(addsuffix .elf,$(addprefix benchmark_issuer,$(CORE_IDS)))

INFRA_IMAGES := \
	timer_driver.elf \
	serial_driver.elf serial_virt_tx.elf \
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

benchmark_issuer.elf: LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
benchmark_issuer.elf: issuer.o benchmark_payload.o \
		$(PC_LIBMICROKITCO_OBJ) pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ $(LIBS) -o $@

$(ISSUER_IMAGES): benchmark_issuer.elf
	cp $< $@

$(MONITOR_IMAGES): monitor.elf
	cp $< $@

nop-native.o: $(BENCH_DIR)/nop_native.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DBENCH_PAYLOAD_SPIN_ITERATIONS=$(BENCH_PAYLOAD_SPIN_ITERATIONS) $< -o $@

nop-native.elf: LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
nop-native.elf: nop-native.o pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib -Ttext=0x2800000 $^ $(LIBS) -o $@

nop-native.img: nop-native.elf $(BENCH_DIR)/nop.mf $(CARRELS)/tools/service-helper.py
	$(PYTHON) $(CARRELS)/tools/service-helper.py \
		--mf $(BENCH_DIR)/nop.mf --elf $< -o $@

$(INFRA_IMAGES): libsddf_util_debug.a
$(PAYLOAD_IMAGES): libsddf_util.a

$(SYSTEM_FILE): $(METAPROGRAM) $(CARRELS_INFRA_SOURCES) $(PROTOCON_VM_LAYOUT) \
		$(PC_MONITOR_VM_LAYOUT) $(INFRA_IMAGES) $(DTB)
	PYTHONPATH=$(META_PYTHONPATH) $(PYTHON) -B $(METAPROGRAM) \
		--sddf $(SDDF) --board $(META_BOARD) $(if $(DTB),--dtb $(DTB)) \
		--output . --sdf $@ --objcopy $(OBJCOPY) $(LAYOUT_ARGS) \
		--mode $(MONITOR_MODE) --cores $(BENCH_CORES) \
		--protocons-per-core $(PROTOCONS_PER_CORE) \
		--application-tier $(APPLICATION_TIER) \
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
	$(OBJCOPY) --update-section .monitor_pd_memory=container_monitor$(1)_pd_memory.data monitor$(1).elf
	$(OBJCOPY) --update-section .monitor_requesters=monitor_requesters$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .serial_client_config=serial_client_container_monitor$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .fs_client_config=fs_client_container_monitor$(1).data monitor$(1).elf;
endef

$(PATCH_STAMP): $(RAMFS_PHASE2_STAMP) $(INFRA_IMAGES)
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_driver_config=serial_driver_config.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx.data serial_virt_tx.elf
	$(foreach monitor,$(MONITOR_IDS),$(call patch_monitor,$(monitor)))
	$(foreach issuer,$(CORE_IDS),\
		$(OBJCOPY) --update-section .serial_client_config=serial_client_benchmark_issuer$(issuer).data benchmark_issuer$(issuer).elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_benchmark_issuer$(issuer).data benchmark_issuer$(issuer).elf;)
	$(foreach monitor,$(MONITOR_IDS),\
		$(OBJCOPY) --update-section .fs_server_config=fs_server_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .serial_client_config=serial_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf;)
	$(foreach monitor,$(filter-out $(lastword $(MONITOR_IDS)),$(MONITOR_IDS)),\
		$(OBJCOPY) --update-section .bench_ramfs_gate=monitor$(monitor)_fs_start.data monitor$(monitor)_fs.elf;)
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
