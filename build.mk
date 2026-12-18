# SPDX-License-Identifier: GPL-2.0-only
# Vermeer entry point. Keep the ACK Makefile exclusively for Kbuild.
.DEFAULT_GOAL := all
root := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
board := $(root)/vendor/xiaomi/vermeer
assets := $(root)/vermeer-assets
OUT_DIR ?= $(root)/out
out := $(abspath $(OUT_DIR))
JOBS ?= $(shell nproc)
GKI_DDK_COMPAT ?= 1
BUILD_MODULES ?= 0
LOG_BUF_SHIFT ?= 21
VERMEER_DEBUG ?= 0
ifneq ($(VERMEER_DEBUG),0)
ifneq ($(VERMEER_DEBUG),1)
$(error VERMEER_DEBUG must be 0 or 1)
endif
endif
BOOT_IMAGE_SIZE ?= 100663296
ifneq ($(strip $(ROM_ZIP)),)
$(foreach var,ROM_DIR VENDOR_BOOT_BASE INIT_BOOT_BASE VENDOR_IMAGE,$(if $(filter-out undefined,$(origin $(var))),$(error ROM_ZIP conflicts with $(var))))
export ROM_ZIP
ROM_DIR := $(out)/rom-inputs
VENDOR_IMAGE := $(ROM_DIR)/vendor.img
.PHONY: extract-rom
extract-rom:
	@PYTHONPATH="$(root)" python3 "$(board)/scripts/extract_rom.py" "$$ROM_ZIP" "$(ROM_DIR)"
config verify-boot $(VENDOR_IMAGE): | extract-rom
else
.PHONY: extract-rom
extract-rom:
	@echo 'Supply ROM_ZIP=/path/to/vermeer.zip' >&2; exit 1
endif
ifeq ($(origin VENDOR_BOOT_BASE),undefined)
ROM_DIR ?= $(root)/rom-images
endif
ifneq ($(strip $(ROM_DIR)),)
VENDOR_BOOT_BASE ?= $(ROM_DIR)/vendor_boot.img
ifeq ($(origin INIT_BOOT_BASE),undefined)
INIT_BOOT_BASE := $(ROM_DIR)/init_boot.img
rom_init := --stock-init
endif
endif
split := $(if $(strip $(VENDOR_BOOT_BASE)),1,0)

include $(root)/build.config.constants
export KBUILD_BUILD_VERSION ?= 300
export KBUILD_BUILD_TIMESTAMP ?= Fri Dec 11 17:15:46 CST 2026
export KBUILD_BUILD_USER ?= vermeer
export KBUILD_BUILD_HOST ?= build
export LOCALVERSION ?=
DDK_LOCALVERSION ?= -android17-$(KMI_GENERATION)-4k-vermeer-$(KBUILD_BUILD_VERSION)
export ARCH := arm64
export LLVM := 1
export LLVM_IAS := 1
export CROSS_COMPILE := aarch64-linux-gnu-

# Share the outer jobserver with all recursive Kbuild invocations.
parallel := $(if $(filter -j%,$(MAKEFLAGS)),,-j$(JOBS))
kbuild = $(MAKE) -C $(root) O=$(out) $(parallel)
config_dir := $(root)/arch/arm64/configs
fragments := $(sort $(wildcard $(config_dir)/fragments/*.config))
config := $(out)/.config
configure := $(root)/scripts/config --file $(config)
variant := $(out)/gki-ddk-assets
overlay := $(variant)/vendor-overlay.erofs
image := $(out)/arch/arm64/boot/Image
symvers := $(out)/$(if $(filter 1,$(BUILD_MODULES)),Module,vmlinux).symvers

include $(board)/build/toolchain.mk
include $(board)/build/modules.mk
include $(board)/build/images.mk
include $(board)/build/display.mk

.PHONY: all help config kernel image
all: images
ifeq ($(BUILD_MODULES),1)
	+$(kbuild) INSTALL_MOD_PATH="$(out)/modules" INSTALL_MOD_STRIP=1 modules_install
endif
	@sha256sum $(if $(filter 1,$(split)),"$(out)/vendor_boot.img") "$(out)/boot.img" "$(out)/$(init_boot)"

.PHONY: debug-report
debug-report:
	@$(ADB) shell -T sh < "$(board)/scripts/debug-report.sh"

help:
	@echo 'Boot diagnostics: VERMEER_DEBUG=1 for builds, debug-report [ADB=adb.exe] for readout'
	@echo 'ROM_ZIP=/path/to/vermeer.zip OUT_DIR=out/os4 [extract-rom for inputs only]'
	@echo "Default ROM inputs: $(ROM_DIR); select another with ROM_DIR=/path/to/images"
	@echo "Standalone boot: ROM_DIR= VENDOR_BOOT_BASE= OUT_DIR=out/standalone"
	@echo "Device only: make -f build.mk repair-wqhd [ADB=adb.exe]"
	@echo 'make -f build.mk [-jN] [all|config|kernel|vendor-modules|overlay|image|images]'
	@echo 'OUT_DIR=$(out) GKI_DDK_COMPAT=$(GKI_DDK_COMPAT) BUILD_MODULES=$(BUILD_MODULES)'

# Use the previous overlay for the first link when available. Changing
# between DDK and legacy must invalidate .incbin even for older inputs.
initial_assets = $(if $(and $(filter 1,$(GKI_DDK_COMPAT)),$(wildcard $(overlay))),$(variant),$(assets))
config: toolchain
	@mkdir -p "$(out)"
	@test ! -e "$(out)/vendor_boot.img" || test "$(split)" = 1 || \
		{ echo "Use a separate OUT_DIR for a standalone boot" >&2; exit 1; }
	@for base in "$(INIT_BOOT_BASE)" "$(VENDOR_BOOT_BASE)"; do \
		test -n "$$base" || continue; test -f "$$base" && \
		test "$$(dirname "$$(realpath -m "$$base")")" != "$$(realpath "$(out)")" || \
			{ echo "Use existing ROM inputs outside OUT_DIR: $$base" >&2; exit 1; }; \
	done
ifeq ($(split),0)
	@test ! -e "$(out)/vermeer-assets" || test -L "$(out)/vermeer-assets" || \
		{ echo 'Refusing to overwrite non-symlink vermeer-assets' >&2; exit 1; }
	@if [ "$$(readlink "$(out)/vermeer-assets")" != "$(initial_assets)" ]; then \
		ln -sfnT "$(initial_assets)" "$(out)/vermeer-assets" && \
		rm -f "$(out)/drivers/platform/xiaomi/vermeer/mount.o"; \
	fi
endif
	@cat $(config_dir)/vermeer_defconfig $(fragments) > "$(config)"
ifeq ($(GKI_DDK_COMPAT),1)
	@$(configure) -e KASAN -e KASAN_HW_TAGS -e CFI_ICALL_NORMALIZE_INTEGERS \
		--set-val LOG_BUF_SHIFT $(LOG_BUF_SHIFT) --set-str LOCALVERSION "$(DDK_LOCALVERSION)"
	@cmdline=$$(sed -n 's/^CONFIG_CMDLINE="\(.*\)"$$/\1/p' "$(config)"); \
		case "$$cmdline" in *kasan=off*) ;; *) $(configure) --set-str CMDLINE "$$cmdline kasan=off";; esac
endif
ifneq ($(strip $(ROM_DIR)),)
	@if test -f "$(ROM_DIR)/system-init.rc"; then \
		sed -i '/^CONFIG_CMDLINE=/s/ androidboot.fstab_suffix=vermeer / /' "$(config)"; \
	fi
endif
	@$(configure) $(if $(filter 1,$(split)),-e,-d) XIAOMI_VERMEER_VENDOR_BOOT
	@$(configure) $(if $(filter 1,$(VERMEER_DEBUG)),-e,-d) XIAOMI_VERMEER_DEBUG
ifeq ($(VERMEER_BOOT_LOG),1)
	@$(configure) -e XIAOMI_VERMEER_BOOT_LOG
endif
	+$(kbuild) -s olddefconfig
ifeq ($(VERMEER_DEBUG),1)
	@grep -qx 'CONFIG_XIAOMI_VERMEER_DEBUG=y' "$(config)"
endif
ifeq ($(VERMEER_BOOT_LOG),1)
	@grep -qx 'CONFIG_XIAOMI_VERMEER_BOOT_LOG=y' "$(config)"
endif
ifeq ($(split),1)
	@grep -qx 'CONFIG_XIAOMI_VERMEER_VENDOR_BOOT=y' "$(config)"
endif
ifeq ($(GKI_DDK_COMPAT),1)
	@grep -qx 'CONFIG_KASAN_HW_TAGS=y' "$(config)"
	@grep -qx 'CONFIG_CFI_ICALL_NORMALIZE_INTEGERS=y' "$(config)"
	@grep -qx 'CONFIG_LOG_BUF_SHIFT=$(LOG_BUF_SHIFT)' "$(config)"
	@grep -qxF 'CONFIG_LOCALVERSION="$(DDK_LOCALVERSION)"' "$(config)"
endif

kernel: config
	+$(kbuild) Image $(if $(filter 1,$(BUILD_MODULES)),modules,$(if $(filter 1,$(GKI_DDK_COMPAT)),modules_prepare))
ifeq ($(GKI_DDK_COMPAT)$(BUILD_MODULES),10)
	@cmp -s "$(symvers)" "$(out)/Module.symvers" || cp "$(symvers)" "$(out)/Module.symvers"
endif

ifeq ($(GKI_DDK_COMPAT)$(split),10)
image: overlay
	@ln -sfnT "$(variant)" "$(out)/vermeer-assets"
	+$(kbuild) Image
	+@version=$$($(MAKE) -s --no-print-directory -C $(root) kernelversion) && \
		grep -qxF "$$version$(DDK_LOCALVERSION)" "$(out)/include/config/kernel.release"
else
image: kernel
endif
