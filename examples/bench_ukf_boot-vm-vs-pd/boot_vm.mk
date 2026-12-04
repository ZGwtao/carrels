# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause

SUPPORTED_BOARDS := qemu_virt_aarch64 maaxboard

SDDF := $(CARRELS)/dep/sddf
LIBVMM := $(CARRELS)/dep/libvmm
UK_ON_MK_DIR := $(CARRELS)/dep/uk-on-mk
MICROKIT_TOOL ?= $(MICROKIT_SDK)/bin/microkit
TOOLCHAIN := clang

SYSTEM_FILE := bench_ukf_boot-vm.system
IMAGE_FILE := bench_ukf_boot-vm.img
REPORT_FILE := report.txt

GUEST_RAM_SIZE := 0x800000
GUEST_SNAPSHOT_VADDR := 0x800000000
BOOT_COUNT ?= 100
BOOT_DIAGNOSTICS ?= 1

ifeq ($(MICROKIT_BOARD),maaxboard)
GIC_DT_OVERLAY := gic_v3_overlay.dts
else
GIC_DT_OVERLAY := gic_v2_overlay.dts
endif

SDDF_CUSTOM_LIBC := 1

include $(SDDF)/tools/make/board/common.mk

SERIAL_COMPONENTS := $(SDDF)/serial/components
NET_COMPONENTS := $(SDDF)/network/components
ETHERNET_DRIVER := $(SDDF)/drivers/network/$(NET_DRIV_DIR)

vpath %.c $(SDDF) $(LIBVMM) $(BENCH_DIR)

CFLAGS += \
	-Wall -Werror -Wno-unused-function \
	-include $(CARRELS)/include/sddf-arch-compat.h \
	-DBOARD_$(MICROKIT_BOARD) \
	-DBOOT_COUNT=$(BOOT_COUNT) \
	-DBOOT_DIAGNOSTICS=$(BOOT_DIAGNOSTICS) \
	-DGUEST_RAM_SIZE=$(GUEST_RAM_SIZE) \
	-DGUEST_SNAPSHOT_VADDR=$(GUEST_SNAPSHOT_VADDR) \
	-I$(BOARD_DIR)/include \
	-I$(SDDF)/include \
	-I$(SDDF)/include/microkit \
	-I$(SDDF)/include/sddf/util/custom_libc \
	-I$(LIBVMM)/include

LDFLAGS := -L$(BOARD_DIR)/lib
LIBS := --start-group -lmicrokit -Tmicrokit.ld libsddf_util.a --end-group

include $(SDDF)/util/util.mk
include $(SDDF)/drivers/timer/$(TIMER_DRIV_DIR)/timer_driver.mk
# This standalone VM build does not include mk/components.mk.
timer_driver.elf: LIBS := --start-group -lmicrokit -Tmicrokit.ld --end-group
timer_driver.elf: libsddf_util_debug.a
include $(SERIAL_COMPONENTS)/serial_components.mk
include $(SDDF)/drivers/serial/$(UART_DRIV_DIR)/serial_driver.mk
include $(NET_COMPONENTS)/network_components.mk
include $(ETHERNET_DRIVER)/eth_driver.mk
include $(LIBVMM)/vmm.mk

UKF_CATALOG_BUILD := $(BUILD_DIR)/uk/c-hello
UKF_IMAGE := $(UKF_CATALOG_BUILD)/c-hello.elf

INFRA_IMAGES := \
	vmm.elf \
	timer_driver.elf \
	serial_driver.elf serial_virt_tx.elf serial_virt_rx.elf \
	eth_driver.elf network_virt_tx.elf network_virt_rx.elf network_copy.elf

all: $(IMAGE_FILE)

$(UKF_IMAGE): libsddf_util.a $(BENCH_DIR)/unikraft/vm/main.c \
		$(BENCH_DIR)/unikraft/vm/boot_protocol.h \
		$(BENCH_DIR)/unikraft/vm/c-hello.mk \
		$(BENCH_DIR)/unikraft/vm/config/aarch64/defconfig \
		$(UK_ON_MK_DIR)/dep/unikraft/plat/kvm/arm/entry64.S \
		$(UK_ON_MK_DIR)/dep/unikraft/plat/kvm/arm/setup.c
	$(MAKE) -f $(UK_ON_MK_DIR)/Makefile \
		UK_ON_MK_DIR=$(UK_ON_MK_DIR) BUILD_DIR=$(BUILD_DIR) \
		SDDF=$(SDDF) MICROKIT_SDK=$(MICROKIT_SDK) \
		MICROKIT_BOARD=$(MICROKIT_BOARD) MICROKIT_CONFIG=$(MICROKIT_CONFIG) \
		BOARD_DIR=$(BOARD_DIR) ARCH=aarch64 \
		TARGET_APP=c-hello UKF_APP_ENTRY=$(BENCH_DIR)/unikraft/vm \
		uk-catalog-build

guest/vm.dts: $(BENCH_DIR)/guest/vm.dts \
		$(BENCH_DIR)/guest/$(GIC_DT_OVERLAY)
	mkdir -p guest
	$(LIBVMM)/tools/dtscat $^ > $@

guest/vm.dtb: guest/vm.dts
	$(DTC) -q -I dts -O dtb $< > $@

guest/images.o: $(LIBVMM)/tools/package_guest_images.S \
		$(UKF_IMAGE) guest/vm.dtb $(BENCH_DIR)/guest/empty.initrd
	mkdir -p guest
	$(CC) -c -g3 -x assembler-with-cpp \
		-DGUEST_KERNEL_IMAGE_PATH=\"$(UKF_IMAGE)\" \
		-DGUEST_DTB_IMAGE_PATH=\"guest/vm.dtb\" \
		-DGUEST_INITRD_IMAGE_PATH=\"$(BENCH_DIR)/guest/empty.initrd\" \
		-target $(TARGET) $< -o $@

vmm.o: $(BENCH_DIR)/vmm.c $(BUILD_DIR)/Makefile $(CHECK_FLAGS_BOARD_HASH)
	$(CC) $(CFLAGS) -c $< -o $@

vmm.elf: vmm.o guest/images.o libvmm.a libsddf_util.a
	$(LD) $(LDFLAGS) vmm.o guest/images.o libvmm.a $(LIBS) -o $@

$(INFRA_IMAGES): libsddf_util.a libsddf_util_debug.a

# eth_driver.elf is a board-independent alias.  Depend on the concrete driver
# target as well so parallel builds cannot link it before the sDDF libraries.
$(ETH_DRIV): libsddf_util.a libsddf_util_debug.a

$(SYSTEM_FILE): $(BENCH_DIR)/meta_vm.py $(INFRA_IMAGES) $(DTB) guest/vm.dtb
	PYTHONPATH=$(SDDF)/tools/meta $(PYTHON) -B $(BENCH_DIR)/meta_vm.py \
		--sddf $(SDDF) --board $(MICROKIT_BOARD) --dtb $(DTB) \
		--guest-dtb guest/vm.dtb --output . --sdf $@ \
		--guest-ram-size $(GUEST_RAM_SIZE) \
		--snapshot-vaddr $(GUEST_SNAPSHOT_VADDR)
	$(OBJCOPY) --update-section .device_resources=serial_driver_device_resources.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_driver_config=serial_driver_config.data serial_driver.elf
	$(OBJCOPY) --update-section .serial_virt_rx_config=serial_virt_rx.data serial_virt_rx.elf
	$(OBJCOPY) --update-section .serial_virt_tx_config=serial_virt_tx.data serial_virt_tx.elf
	$(OBJCOPY) --update-section .serial_client_config=serial_client_BENCH_VMM.data vmm.elf
	$(OBJCOPY) --update-section .vmm_config=vmm_BENCH_VMM.data vmm.elf
	$(OBJCOPY) --update-section .device_resources=eth_driver_device_resources.data eth_driver.elf
	$(OBJCOPY) --update-section .net_driver_config=net_driver.data eth_driver.elf
	$(OBJCOPY) --update-section .net_virt_rx_config=net_virt_rx.data network_virt_rx.elf
	$(OBJCOPY) --update-section .net_virt_tx_config=net_virt_tx.data network_virt_tx.elf
	$(OBJCOPY) --update-section .net_copy_config=net_copy_guest_net_copier.data network_copy.elf
	$(OBJCOPY) --update-section .net_client_config=net_client_BENCH_VMM.data vmm.elf
	$(OBJCOPY) --update-section .device_resources=timer_driver_device_resources.data timer_driver.elf
	$(OBJCOPY) --update-section .timer_client_config=timer_client_BENCH_VMM.data vmm.elf

$(IMAGE_FILE) $(REPORT_FILE): $(SYSTEM_FILE) $(INFRA_IMAGES)
	$(MICROKIT_TOOL) $(SYSTEM_FILE) --search-path $(BUILD_DIR) \
		--board $(MICROKIT_BOARD) --config $(MICROKIT_CONFIG) \
		-o $(IMAGE_FILE) -r $(REPORT_FILE)

.PHONY: qemu clean clobber
qemu: $(IMAGE_FILE)
	$(QEMU) $(QEMU_ARCH_ARGS) -nographic -smp 4 \
		$(QEMU_NET_ARGS) \
		-netdev user,id=netdev0

clean::
	rm -f *.a *.d *.data *.elf *.img *.o *.system $(REPORT_FILE)
	rm -rf guest

clobber:: clean
	rm -rf $(BUILD_DIR)/uk
