# SPDX-FileCopyrightText: 2026 UNSW
#
# SPDX-License-Identifier: BSD-2-Clause

PC_LIBTRUSTEDLO_DIR := $(CARRELS)/dep/libtrustedlo
PC_LIBTRUSTEDLO_OBJ := libtrustedlo/libtrustedlo.a
# Use a separate BUILD_DIR for each loader and profiling configuration.
TXLO_PANCAKE ?= 0
TXLO_PROFILE ?= 0
PANCAKE_COMPILER ?= cake

PC_TSLDR_BUILD_DIR := $(BUILD_DIR)/pc/libtrustedlo
PC_TSLDR_BUILD_DIR_GEN := $(PC_TSLDR_BUILD_DIR)/generated
PC_TSLDR_VM_LAYOUT_HEADER := $(PC_TSLDR_BUILD_DIR_GEN)/tsldr_vm_layout.h
PC_LIBTRUSTEDLO_SOURCES := $(wildcard \
	$(PC_LIBTRUSTEDLO_DIR)/src/*.c \
	$(PC_LIBTRUSTEDLO_DIR)/src/pancake/*.pnk \
	$(PC_LIBTRUSTEDLO_DIR)/src/memory/*/*.S \
	$(PC_LIBTRUSTEDLO_DIR)/src/memory/*/*.h \
	$(PC_LIBTRUSTEDLO_DIR)/loader/*.c \
	$(PC_LIBTRUSTEDLO_DIR)/loader/*.h \
	$(PC_LIBTRUSTEDLO_DIR)/loader/*.pnk \
	$(PC_LIBTRUSTEDLO_DIR)/trampoline/*.c \
	$(PC_LIBTRUSTEDLO_DIR)/include/*.h \
	$(PC_LIBTRUSTEDLO_DIR)/tools/gen_vm_layout.py \
	$(PC_LIBTRUSTEDLO_DIR)/Makefile \
	$(PC_LIBTRUSTEDLO_DIR)/loader/ld.mk)
PC_LIBTRUSTEDLO_SOURCES += $(PROTOCON_VM_LAYOUT)

pc/$(PC_LIBTRUSTEDLO_OBJ): pc $(PC_LIBTRUSTEDLO_SOURCES)
	$(MAKE) -f $(PC_LIBTRUSTEDLO_DIR)/Makefile \
		LIBTRUSTEDLO_PATH=$(PC_LIBTRUSTEDLO_DIR) \
		TARGET=$(TARGET) \
		MICROKIT_SDK:=$(MICROKIT_SDK) \
		BUILD_DIR:=pc \
		MICROKIT_BOARD:=$(MICROKIT_BOARD) \
		MICROKIT_CONFIG:=$(MICROKIT_CONFIG) \
		CPU:=$(CPU) \
		TXLO_EXTRA_CFLAGS:="$(PC_LIBTRUSTEDLO_CFLAGS)" \
		TXLO_PANCAKE:=$(TXLO_PANCAKE) \
		TXLO_PROFILE:=$(TXLO_PROFILE) \
		PANCAKE_COMPILER:=$(PANCAKE_COMPILER) \
		LLVM:=1

protocon.elf: pc/$(PC_LIBTRUSTEDLO_OBJ)
	cp $(PC_TSLDR_BUILD_DIR)/loader.elf $@

trampoline.elf: pc/$(PC_LIBTRUSTEDLO_OBJ)
	cp $(PC_TSLDR_BUILD_DIR)/trampoline.elf $@
