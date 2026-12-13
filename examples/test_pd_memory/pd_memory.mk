# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := qemu_virt_aarch64 x86_64_generic
# The generated loader layout provides the maximum address-space capacity;
# individual Protocon mappings are sized by meta.py.
PROTOCON_COUNT := 3

UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
CONTAINER_DIR := $(BENCH_DIR)
TOOLCHAIN := clang
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
SDDF := $(CARRELS)/dep/sddf
LIBMICROKITCO_PATH := $(CARRELS)/dep/libmicrokitco
SYSTEM_FILE := test_pd_memory.system
IMAGE_FILE := test_pd_memory.img
REPORT_FILE := report.txt
META_BOARD := $(MICROKIT_BOARD)
ifeq ($(MICROKIT_BOARD),x86_64_generic)
X86_BOARD ?= qemu_virt_x86
META_BOARD := $(X86_BOARD)
endif
# One Monitor manages three Protocons on the same core.
QEMU_CPUS := $(if $(filter x86_64_generic,$(MICROKIT_BOARD)),1,4)
COMPONENTS_VMM := 0

ifeq ($(MICROKIT_BOARD),x86_64_generic)
PC_LIBTRUSTEDLO_CFLAGS += -DDLG_MAX_DELEGATORS=32 -DDELEGATION_CNODE_ROOT_BASE=32
CFLAGS += \
	-DMONITOR_MAX_REQUESTERS=8 \
	-DPC_CHILD_PER_MONITOR_MAX_NUM=32 \
	-DDLG_MAX_DELEGATORS=32 \
	-DDELEGATION_CNODE_ROOT_BASE=32
endif
include $(ROOT)/mk/components.mk

LIBS := -lmicrokit -Tmicrokit.ld libsddf_util_debug.a
METAPROGRAM := $(BENCH_DIR)/meta.py
SDFGEN_PYTHONPATH ?=
META_PYTHONPATH := $(CARRELS)/components$(if $(SDFGEN_PYTHONPATH),:$(SDFGEN_PYTHONPATH))
LAYOUT_ARGS := \
	--vm-layout $(PROTOCON_VM_LAYOUT) \
	--monitor-vm-layout $(CONTAINER_COMPONENT_DIR)/config/monitor_vm_layout.py

MONITOR_IMAGE := monitor0.elf
ISSUER_IMAGE := benchmark_issuer0.elf

INFRA_IMAGES := \
	timer_driver.elf \
	serial_driver.elf serial_virt_tx.elf \
	monitor.elf protocon.elf trampoline.elf ramfs_server.elf \
	$(MONITOR_IMAGE) $(ISSUER_IMAGE)

PAYLOAD_IMAGES := small-native.img medium-native.img large-native.img image_heavy.img
RAMFS_PHASE1_STAMP := .ramfs-phase1
RAMFS_PHASE2_STAMP := .ramfs-phase2
PATCH_STAMP := .patched

issuer.o: $(BENCH_DIR)/issuer.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

payload-%.o: $(BENCH_DIR)/package_payload.S %-native.img
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DPAYLOAD_NAME=$* -DPAYLOAD_PATH=\"$(abspath $*-native.img)\" $< -o $@

payload-image_heavy.o: $(BENCH_DIR)/package_payload.S image_heavy.img
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DPAYLOAD_NAME=image_heavy -DPAYLOAD_PATH=\"$(abspath image_heavy.img)\" $< -o $@

PAYLOAD_OBJECTS := payload-small.o payload-medium.o payload-large.o payload-image_heavy.o

benchmark_issuer.elf: LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
benchmark_issuer.elf: issuer.o $(PAYLOAD_OBJECTS) \
		$(PC_LIBMICROKITCO_OBJ) pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ $(LIBS) -o $@

$(ISSUER_IMAGE): benchmark_issuer.elf
	cp $< $@

$(MONITOR_IMAGE): monitor.elf
	cp $< $@

# Change only the BSS footprint; all payloads execute the same code.
small-native.o: PAYLOAD_BSS_SIZE := 0x1000
medium-native.o: PAYLOAD_BSS_SIZE := 0x30000
large-native.o: PAYLOAD_BSS_SIZE := 0x100000

%-native.o: $(BENCH_DIR)/nop_native.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DPAYLOAD_BSS_SIZE=$(PAYLOAD_BSS_SIZE) $< -o $@

%-native.elf: LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
%-native.elf: %-native.o pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib -Ttext=0x2800000 $^ $(LIBS) -o $@

%-native.img: %-native.elf $(BENCH_DIR)/nop.mf $(CARRELS)/tools/service-helper.py
	$(PYTHON) $(CARRELS)/tools/service-helper.py \
		--mf $(BENCH_DIR)/nop.mf --elf $< -o $@

# Trailing ELF bytes increase the image size without expanding PT_LOAD memory.
image_heavy.elf: small-native.elf
	cp $< $@
	truncate -s 262144 $@

image_heavy.img: image_heavy.elf $(BENCH_DIR)/nop.mf $(CARRELS)/tools/service-helper.py
	$(PYTHON) $(CARRELS)/tools/service-helper.py \
		--mf $(BENCH_DIR)/nop.mf --elf $< -o $@

$(INFRA_IMAGES): libsddf_util_debug.a
$(PAYLOAD_IMAGES): libsddf_util.a

$(SYSTEM_FILE): $(METAPROGRAM) $(CARRELS_INFRA_SOURCES) $(PROTOCON_VM_LAYOUT) \
		$(PC_MONITOR_VM_LAYOUT) $(INFRA_IMAGES) $(DTB)
	PYTHONPATH=$(META_PYTHONPATH) $(PYTHON) -B $(METAPROGRAM) \
		--sddf $(SDDF) --board $(META_BOARD) $(if $(DTB),--dtb $(DTB)) \
		--output . --sdf $@ --objcopy $(OBJCOPY) $(LAYOUT_ARGS) \
		$(if $(filter 1,$(BENCH_MONITOR_FPU)),--monitor-fpu)

$(RAMFS_PHASE1_STAMP): $(SYSTEM_FILE)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o test_pd_memory.seed.img -r report.seed.txt
	cp build/delegation/container_monitor0.dlg container_monitor0.dlg
	touch $@

# First generate delegation/symbol files, then package them into Monitor RAMFS.
$(RAMFS_PHASE2_STAMP): $(RAMFS_PHASE1_STAMP) $(PAYLOAD_IMAGES)
	$(PYTHON) $(CARRELS)/tools/prepare_ramfs_rootfs.py \
		monitor $(BUILD_DIR) $(BUILD_DIR)/uk/monitor0-rootfs \
		--monitor-name container_monitor0 \
		--symbol-offset 0 --symbol-count $(PROTOCON_COUNT)
	$(call ukf_build_svc,ramfs,LIONSOS=$(LIONSOS) \
		UKF_SVC_BUILD=$(BUILD_DIR)/uk/monitor0 \
		UKF_SVC_ROOTFS=$(BUILD_DIR)/uk/monitor0-rootfs)
	cp $(BUILD_DIR)/uk/monitor0/ramfs-server.elf monitor0_fs.elf
	touch $@

$(PATCH_STAMP): $(RAMFS_PHASE2_STAMP) $(INFRA_IMAGES)
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_driver_config=serial_driver_config.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx.data serial_virt_tx.elf
	$(OBJCOPY) --update-section .monitor_topology=monitor_topology0.data $(MONITOR_IMAGE)
	$(OBJCOPY) --update-section .monitor_pd_memory=container_monitor0_pd_memory.data $(MONITOR_IMAGE)
	$(OBJCOPY) --update-section .monitor_requesters=monitor_requesters0.data $(MONITOR_IMAGE)
	$(OBJCOPY) --update-section .serial_client_config=serial_client_container_monitor0.data $(MONITOR_IMAGE)
	$(OBJCOPY) --update-section .fs_client_config=fs_client_container_monitor0.data $(MONITOR_IMAGE)
	$(OBJCOPY) --update-section .serial_client_config=serial_client_benchmark_issuer0.data $(ISSUER_IMAGE)
	$(OBJCOPY) --update-section .fs_server_config=fs_server_monitor0_fs.data monitor0_fs.elf
	$(OBJCOPY) --update-section .serial_client_config=serial_client_monitor0_fs.data monitor0_fs.elf
	$(OBJCOPY) --update-section .timer_client_config=timer_client_monitor0_fs.data monitor0_fs.elf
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
