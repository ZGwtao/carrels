# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := x86_64_generic
PROTOCON_COUNT := $(shell expr $(MONITORS) \* $(CORES) \* 32)
MONITOR_IDS := $(shell seq 0 $$(($(MONITORS) * $(CORES) - 1)))
CORE_IDS := $(shell seq 0 $$(($(CORES) - 1)))
EXTRA_CORE_IDS := $(shell seq 1 $$(($(CORES) - 1)))

UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
CONTAINER_DIR := $(BENCH_DIR)
TOOLCHAIN := clang
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
SDDF := $(CARRELS)/dep/sddf
LIBMICROKITCO_PATH := $(CARRELS)/dep/libmicrokitco
SYSTEM_FILE := bench_trace_deploy.system
IMAGE_FILE := bench_trace_deploy.img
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
ISSUER_IMAGES := benchmark_issuer.elf $(addsuffix .elf,$(addprefix benchmark_issuer,$(EXTRA_CORE_IDS)))
RELAY_IMAGES := completion_relay.elf $(addsuffix .elf,$(addprefix completion_relay,$(EXTRA_CORE_IDS)))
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
RAMFS_PHASE2_STAMP := .ramfs-phase2
RAMFS_STAMPS := $(addprefix .ramfs-monitor,$(MONITOR_IDS))
PATCH_STAMP := .patched
BENCH_CONFIG_STAMP := .bench-config-$(WARMUP_ROUNDS)-$(SAMPLE_ROUNDS)
QEMU_MEMORY_GB ?= 8
ISSUER_SOURCE := $(BENCH_DIR)/issuer_load.c
TRACE_ARCHIVE := $(CARRELS)/invitro/data/traces/reference/sampled_150.tar.gz

ifneq ($(TRACE_TASK),)
trace_events.h: $(CARRELS)/tasks/$(TRACE_TASK)/trace_events.h
	cp $< $@
else
trace_events.h: $(BENCH_DIR)/generate_trace.py $(TRACE_ARCHIVE)
	$(PYTHON) $(BENCH_DIR)/generate_trace.py --archive $(TRACE_ARCHIVE) \
		--sample-size $(TRACE_SAMPLE_SIZE) --minute $(TRACE_MINUTE) \
		--minute-count $(TRACE_MINUTE_COUNT) \
		--arrival-start-ms $(TRACE_ARRIVAL_START_MS) \
		--arrival-window-ms $(TRACE_ARRIVAL_WINDOW_MS) --cores $(CORES) \
		--monitors $(MONITORS) --output $@
endif

$(BENCH_CONFIG_STAMP):
	rm -f .bench-config-*
	touch $@

issuer.o: $(ISSUER_SOURCE) trace_events.h $(BENCH_DIR)/workload_config.h $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) -I. -DCORE_ID=0 $< -o $@

issuer%.o: $(ISSUER_SOURCE) trace_events.h $(BENCH_DIR)/workload_config.h $(BENCH_CONFIG_STAMP)
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) -I. -DCORE_ID=$* $< -o $@

completion_relay.o: $(BENCH_DIR)/completion_relay.c
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) $< -o $@

completion_relay.elf: completion_relay.o
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ -lmicrokit -Tmicrokit.ld -o $@

benchmark_payload.o: $(BENCH_DIR)/package_payload.S nop-native.img
	$(CC) -c $(PC_CFLAGS) $(CFLAGS) \
		-DBENCHMARK_PAYLOAD_PATH=\"$(abspath nop-native.img)\" $< -o $@

benchmark_issuer.elf: LIBS := -lmicrokit -Tmicrokit.ld libsddf_util.a
benchmark_issuer.elf: issuer.o benchmark_payload.o \
		$(PC_LIBMICROKITCO_OBJ) pc/$(PC_LIBTRUSTEDLO_OBJ) libsddf_util.a
	$(LD) $(LDFLAGS) -L$(BOARD_DIR)/lib $^ $(LIBS) -o $@

benchmark_issuer%.elf: issuer%.o benchmark_payload.o \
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

nop-native.o: $(BENCH_DIR)/nop_native.c $(BENCH_DIR)/workload_config.h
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
		$(PC_MONITOR_VM_LAYOUT) $(DTB) | $(INFRA_IMAGES)
	PYTHONPATH=$(META_PYTHONPATH) $(PYTHON) -B $(METAPROGRAM) \
		--sddf $(SDDF) --board $(X86_BOARD) \
		--output . --sdf $@ $(LAYOUT_ARGS) \
		--monitors $(MONITORS) --cores $(CORES) --load-profile $(LOAD_PROFILE)

$(RAMFS_PHASE1_STAMP): $(SYSTEM_FILE)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o bench_trace_deploy.seed.img -r report.seed.txt
	@for monitor in $(MONITOR_IDS); do \
		cp build/delegation/container_monitor$$monitor.dlg \
			container_monitor$$monitor.dlg; \
	done
	touch $@

define build_monitor_ramfs
	$(PYTHON) $(CARRELS)/tools/prepare_ramfs_rootfs.py \
		monitor $(BUILD_DIR) $(BUILD_DIR)/uk/monitor$(1)-rootfs \
		--monitor-name container_monitor$(1) \
		--symbol-offset $$(($(1) * 32)) --symbol-count 32
	$(call ukf_build_svc,ramfs,LIONSOS=$(LIONSOS) \
		UKF_SVC_BUILD=$(BUILD_DIR)/uk/monitor$(1) \
		UKF_SVC_ROOTFS=$(BUILD_DIR)/uk/monitor$(1)-rootfs)
	cp $(BUILD_DIR)/uk/monitor$(1)/ramfs-server.elf monitor$(1)_fs.elf;
endef

$(RAMFS_STAMPS): .ramfs-monitor%: $(PAYLOAD_IMAGES) $(RAMFS_PHASE1_STAMP)
	$(call build_monitor_ramfs,$*)
	touch $@

$(RAMFS_PHASE2_STAMP): $(RAMFS_STAMPS)
	touch $@

define patch_monitor
	$(OBJCOPY) --update-section .monitor_topology=monitor_topology$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .monitor_pd_memory=container_monitor$(1)_pd_memory.data monitor$(1).elf
	$(OBJCOPY) --update-section .monitor_requesters=monitor_requesters$(1).data monitor$(1).elf
	$(OBJCOPY) --update-section .fs_client_config=fs_client_container_monitor$(1).data monitor$(1).elf;
endef

$(PATCH_STAMP): $(RAMFS_PHASE2_STAMP) $(INFRA_IMAGES)
	$(foreach core,$(CORE_IDS),\
		$(eval SUFFIX := $(if $(filter 0,$(core)),,$(core))) \
		$(OBJCOPY) --update-section .serial_driver_config=serial_driver$(SUFFIX)_config.data serial_driver$(SUFFIX).elf; \
		$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx$(SUFFIX).data serial_virt_tx$(SUFFIX).elf; \
		$(OBJCOPY) --update-section .serial_client_config=serial_client_benchmark_issuer$(SUFFIX).data benchmark_issuer$(SUFFIX).elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_benchmark_issuer$(SUFFIX).data benchmark_issuer$(SUFFIX).elf;)
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	$(foreach monitor,$(MONITOR_IDS),$(call patch_monitor,$(monitor)))
	$(foreach monitor,$(MONITOR_IDS),\
		$(OBJCOPY) --update-section .fs_server_config=fs_server_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .serial_client_config=serial_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf; \
		$(OBJCOPY) --update-section .timer_client_config=timer_client_monitor$(monitor)_fs.data monitor$(monitor)_fs.elf;)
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
		trace_events.h $(RAMFS_PHASE1_STAMP) $(RAMFS_PHASE2_STAMP) $(RAMFS_STAMPS) \
		$(PATCH_STAMP)
