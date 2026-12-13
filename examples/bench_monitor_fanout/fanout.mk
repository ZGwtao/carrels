# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := x86_64_generic
PROTOCON_COUNT := $(shell expr $(MONITORS) \* $(CORES) \* 32)
MONITOR_IDS := $(shell seq 0 $$(($(MONITORS) * $(CORES) - 1)))
CORE_IDS := $(shell seq 0 $$(($(CORES) - 1)))
EXTRA_CORE_IDS := $(filter-out 0,$(CORE_IDS))

UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
CONTAINER_DIR := $(BENCH_DIR)
TOOLCHAIN := clang
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
SDDF := $(CARRELS)/dep/sddf
LIBMICROKITCO_PATH := $(CARRELS)/dep/libmicrokitco
SYSTEM_FILE := bench_monitor_fanout.system
IMAGE_FILE := bench_monitor_fanout.img
REPORT_FILE := report.txt
COMPONENTS_VMM := 0

PC_LIBTRUSTEDLO_CFLAGS += -DDLG_MAX_DELEGATORS=32 -DDELEGATION_CNODE_ROOT_BASE=32
CFLAGS += -DMONITOR_MAX_REQUESTERS=8 -DPC_CHILD_PER_MONITOR_MAX_NUM=32 \
	-DDLG_MAX_DELEGATORS=32 -DDELEGATION_CNODE_ROOT_BASE=32 \
	-DCARRELS_MONITOR_NO_SERIAL \
	-DMONITOR_COUNT=$(MONITORS) -DCORE_COUNT=$(CORES) \
	-DFANOUT_WINDOW=$(FANOUT_WINDOW) \
	-DWARMUP_ROUNDS=$(WARMUP_ROUNDS) -DSAMPLE_ROUNDS=$(SAMPLE_ROUNDS)
include $(ROOT)/mk/components.mk

LIBS := -lmicrokit -Tmicrokit.ld libsddf_util_debug.a
METAPROGRAM := $(BENCH_DIR)/meta.py
META_PYTHONPATH := $(CARRELS)/components
LAYOUT_ARGS := --vm-layout $(PROTOCON_VM_LAYOUT) \
	--monitor-vm-layout $(CONTAINER_COMPONENT_DIR)/config/monitor_vm_layout.py

MONITOR_IMAGES := $(addsuffix .elf,$(addprefix monitor,$(MONITOR_IDS)))
ISSUER_IMAGES := $(addsuffix .elf,$(addprefix benchmark_issuer,$(CORE_IDS)))
RELAY_IMAGES := $(addsuffix .elf,$(addprefix completion_relay,$(CORE_IDS)))
SERIAL_IMAGES := serial_driver.elf serial_virt_tx.elf \
	$(addsuffix .elf,$(addprefix serial_driver,$(EXTRA_CORE_IDS))) \
	$(addsuffix .elf,$(addprefix serial_virt_tx,$(EXTRA_CORE_IDS)))
TIMER_IMAGES := timer_driver.elf $(addsuffix .elf,$(addprefix timer_driver,$(EXTRA_CORE_IDS)))
INFRA_IMAGES := timer_driver.elf serial_driver.elf serial_virt_tx.elf \
	monitor.elf protocon.elf trampoline.elf ramfs_server.elf \
	$(ISSUER_IMAGES) $(RELAY_IMAGES) $(SERIAL_IMAGES) \
	$(TIMER_IMAGES) $(MONITOR_IMAGES)
PAYLOAD_IMAGES := nop-native.img
RAMFS_PHASE1_STAMP := .ramfs-phase1
RAMFS_STAMPS := $(addprefix .ramfs-monitor,$(MONITOR_IDS))
PATCH_STAMP := .patched
BENCH_CONFIG_STAMP := .bench-config-$(MODE)-$(WARMUP_ROUNDS)-$(SAMPLE_ROUNDS)
ifeq ($(MODE),load)
ISSUER_SOURCE := $(BENCH_DIR)/issuer_load.c
LOAD_OBJECTS := load_stats.o
CFLAGS += -DBENCH_LOAD_MODE=1 \
	-DLOAD_RATES='$(LOAD_RATES)' \
	-DLOAD_WARMUP_MS=$(LOAD_WARMUP_MS) \
	-DLOAD_MEASURE_MS=$(LOAD_MEASURE_MS) \
	-DLOAD_REPEATS=$(LOAD_REPEATS)
BENCH_CONFIG_STAMP := .bench-config-load-$(LOAD_RATES)-$(LOAD_WARMUP_MS)-$(LOAD_MEASURE_MS)-$(LOAD_REPEATS)
else
ISSUER_SOURCE := $(BENCH_DIR)/issuer.c
endif
ISSUER_HEADERS := $(BENCH_DIR)/benchmark.h $(BENCH_DIR)/load_stats.h
QEMU_MEMORY_GB ?= 8

$(BENCH_CONFIG_STAMP):
	rm -f .bench-config-*
	touch $@

issuer%.o: $(ISSUER_SOURCE) $(ISSUER_HEADERS) $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) -DCORE_ID=$* $< -o $@

benchmark%.o: $(BENCH_DIR)/benchmark.c $(ISSUER_HEADERS) $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) -DCORE_ID=$* $< -o $@

load_stats.o: $(BENCH_DIR)/load_stats.c $(ISSUER_HEADERS) $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

completion_relay.o: $(BENCH_DIR)/completion_relay.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

completion_relay.elf: completion_relay.o
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ -lmicrokit -Tmicrokit.ld -o $@

benchmark_payload.o: $(BENCH_DIR)/package_payload.S nop-native.img
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DBENCHMARK_PAYLOAD_PATH=\"$(abspath nop-native.img)\" $< -o $@

benchmark_issuer%.elf: issuer%.o benchmark%.o benchmark_payload.o $(LOAD_OBJECTS) \
		$(PC_LIBMICROKITCO_OBJ) pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ -lmicrokit -Tmicrokit.ld libsddf_util.a -o $@

completion_relay%.elf: completion_relay.elf
	cp $< $@

dummy_serial.o: $(BENCH_DIR)/dummy_serial.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

serial_driver%.elf: dummy_serial.o
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ -lmicrokit -Tmicrokit.ld -o $@

serial_virt_tx%.elf: serial_virt_tx.elf
	cp $< $@

dummy_timer.o: $(BENCH_DIR)/dummy_timer.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

timer_driver%.elf: dummy_timer.o libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ -lmicrokit -Tmicrokit.ld -o $@

$(MONITOR_IMAGES): monitor.elf
	cp $< $@

nop-native.o: $(BENCH_DIR)/nop_native.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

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
		--sddf $(SDDF) --board $(X86_BOARD) \
		--output . --sdf $@ $(LAYOUT_ARGS) \
		--monitors $(MONITORS) --cores $(CORES) --mode $(MODE)

$(RAMFS_PHASE1_STAMP): $(SYSTEM_FILE)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o bench_monitor_fanout.seed.img -r report.seed.txt
	@for monitor in $(MONITOR_IDS); do \
		cp build/delegation/container_monitor$$monitor.dlg \
			container_monitor$$monitor.dlg; \
	done
	touch $@

# One RAMFS per Monitor, with exactly that Monitor's 32 symbol bundles.
$(RAMFS_STAMPS): .ramfs-monitor%: $(PAYLOAD_IMAGES) $(RAMFS_PHASE1_STAMP)
	symbol_offset=$$(($* * 32)); \
	$(PYTHON) $(CARRELS)/tools/prepare_ramfs_rootfs.py \
		monitor $(BUILD_DIR) $(BUILD_DIR)/uk/monitor$*-rootfs \
		--monitor-name container_monitor$* --symbol-offset $$symbol_offset --symbol-count 32
	$(call ukf_build_svc,ramfs,LIONSOS=$(LIONSOS) \
		UKF_SVC_BUILD=$(BUILD_DIR)/uk/monitor$* \
		UKF_SVC_ROOTFS=$(BUILD_DIR)/uk/monitor$*-rootfs)
	cp $(BUILD_DIR)/uk/monitor$*/ramfs-server.elf monitor$*_fs.elf
	touch $@

MONITOR_PATCH_STAMPS := $(addprefix .patched-monitor,$(MONITOR_IDS))
CORE_PATCH_STAMPS := $(addprefix .patched-core,$(CORE_IDS))

.patched-monitor%: .ramfs-monitor% monitor%.elf
	$(OBJCOPY) --update-section .monitor_topology=monitor_topology$*.data monitor$*.elf
	$(OBJCOPY) --update-section .monitor_pd_memory=container_monitor$*_pd_memory.data monitor$*.elf
	$(OBJCOPY) --update-section .monitor_requesters=monitor_requesters$*.data monitor$*.elf
	$(OBJCOPY) --update-section .fs_client_config=fs_client_container_monitor$*.data monitor$*.elf
	$(OBJCOPY) --update-section .fs_server_config=fs_server_monitor$*_fs.data monitor$*_fs.elf
	$(OBJCOPY) --update-section .serial_client_config=serial_client_monitor$*_fs.data monitor$*_fs.elf
	$(OBJCOPY) --update-section .timer_client_config=timer_client_monitor$*_fs.data monitor$*_fs.elf
	touch $@

.patched-core%: benchmark_issuer%.elf $(SYSTEM_FILE)
	$(OBJCOPY) --update-section .serial_client_config=serial_client_benchmark_issuer$*.data $<
	$(OBJCOPY) --update-section .timer_client_config=timer_client_benchmark_issuer$*.data $<
	suffix=$(if $(filter 0,$*),,$*); \
	$(OBJCOPY) --update-section .serial_driver_config=serial_driver$${suffix}_config.data serial_driver$$suffix.elf
	suffix=$(if $(filter 0,$*),,$*); \
	$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx$$suffix.data serial_virt_tx$$suffix.elf
	touch $@

.patched-devices: $(SYSTEM_FILE)
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	touch $@

$(PATCH_STAMP): $(MONITOR_PATCH_STAMPS) $(CORE_PATCH_STAMPS) .patched-devices
	touch $@

$(IMAGE_FILE) $(REPORT_FILE): $(SYSTEM_FILE) $(PATCH_STAMP)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o $(IMAGE_FILE) -r $(REPORT_FILE)

.PHONY: all qemu clean
all: $(IMAGE_FILE)

qemu: $(IMAGE_FILE)
	$(QEMU) $(QEMU_ARCH_ARGS) $(QEMU_NET_ARGS) -nographic \
		-netdev user,id=netdev0 -global virtio-mmio.force-legacy=false \
		-d guest_errors -m size=$(QEMU_MEMORY_GB)G -smp $(CORES)

clean::
	rm -f *.o *.elf *.img *.data *.json *.system report*.txt \
		$(RAMFS_PHASE1_STAMP) $(RAMFS_STAMPS) \
		$(PATCH_STAMP) .patched-* .bench-config-*
