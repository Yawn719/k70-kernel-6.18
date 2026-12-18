# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(strip $(ROM_DIR)),)
VENDOR_IMAGE ?= $(wildcard $(ROM_DIR)/vendor.img)
endif
COMPOSER3_SERVICE ?= $(board)/prebuilts/composer3-service
ALLOW_USERDATA_FORMAT ?= 0
ifeq ($(ALLOW_USERDATA_FORMAT),1)
ifneq ($(origin ALLOW_USERDATA_FORMAT),command line)
$(error ALLOW_USERDATA_FORMAT=1 must be explicitly passed to make)
endif
ifneq ($(GKI_DDK_COMPAT),1)
$(error ALLOW_USERDATA_FORMAT requires the DDK overlay)
endif
$(warning Android may format /data on mount failure; use only for clean installs)
userdata_args := --allow-userdata-format
endif
WIFI_HAL_LIB ?= $(out)/hal/libwifi-hal.so
qc2_lib := $(out)/hal/libvermeer_qc2.so
wifi_hal_src := $(board)/hal/wifi/vermeer_wifi_hal.cpp
BT_SHIM_LIB ?= $(out)/hal/vendor.qti.hardware.btconfigstore@1.0.so
BTAUDIO_FIX_LIB ?= $(out)/hal/audio.primary.kalama.so
bt_hal_dir := $(board)/hal/bluetooth
bt_hal_srcs := $(bt_hal_dir)/vermeer_bt_a2dp_shim.cpp \
	$(bt_hal_dir)/lhdcv5/include/lhdcv5_enc.h \
	$(wildcard $(bt_hal_dir)/lhdcv5/src/*)
btaudio_fix_src := $(bt_hal_dir)/vermeer_btaudio_fix.cpp
header := $(root)/reference/boot-header-v4.bin
pack := python3 $(root)/pack_boot_v4.py $(header)
boot_overlay := $(if $(filter 1,$(GKI_DDK_COMPAT)),$(overlay),$(assets)/vendor-overlay.erofs)
init_boot := init_boot.img
# Keep the explicit KSU_INIT/KSU_MODULE interface, but never auto-load local files.
VERMEER_DEBUG_SU ?= $(if $(strip $(KSU_INIT)$(KSU_MODULE)),1,0)
ifeq ($(VERMEER_DEBUG_SU),1)
ifeq ($(strip $(KSU_INIT)$(KSU_MODULE)),)
KSU_INIT := $(root)/ksu/ksuinit
KSU_MODULE := $(root)/ksu/kernelsu.ko
endif
init_boot := init_boot-kernelsu.img
ksu_args := --ksu-init "$(KSU_INIT)" --ksu-module "$(KSU_MODULE)"
else ifneq ($(VERMEER_DEBUG_SU),0)
$(error VERMEER_DEBUG_SU must be 0 or 1)
endif

.PHONY: overlay images $(overlay)
# A selected ROM or Composer can be older than an existing overlay.
# overlay.py preserves the image timestamp when its content is unchanged.
# Kbuild tracks each module's inputs. Recheck its outputs after it finishes.
release_files := $(addprefix $(modules)/,$(release_modules))
$(release_files): vendor-modules
	@test -f "$@"

$(out)/hal/libwifi-hal.so: $(wifi_hal_src) $(board)/scripts/build_wifi_hal.py $(root)/Makefile | toolchain
	+@version=$$($(MAKE) -s --no-print-directory -C $(root) kernelversion) && \
		python3 "$(board)/scripts/build_wifi_hal.py" "$(wifi_hal_src)" "$@" --kernel-version "$$version"

$(out)/hal/vendor.qti.hardware.btconfigstore@1.0.so: $(bt_hal_srcs) $(board)/scripts/build_bt_hal.py | toolchain
	python3 "$(board)/scripts/build_bt_hal.py" "$(bt_hal_dir)" --bt-shim "$@"

$(out)/hal/audio.primary.kalama.so: $(btaudio_fix_src) $(board)/scripts/build_bt_hal.py | toolchain
	python3 "$(board)/scripts/build_bt_hal.py" "$(bt_hal_dir)" --btaudio-fix "$@"

# The Vermeer kernel exports the arm64 DMA-BUF UAPI during prepare.
$(qc2_lib): $(board)/hal/video/qc2.cpp $(board)/scripts/build_qc2.py $(board)/scripts/build_bt_hal.py | kernel
	python3 "$(board)/scripts/build_qc2.py" "$<" "$@" "$(out)/usr/include"

overlay: $(overlay)
	@ln -sfnT "$(assets)/vermeer.dtb" "$(variant)/vermeer.dtb"
$(overlay): $(release_files) $(COMPOSER3_SERVICE) $(WIFI_HAL_LIB) $(BT_SHIM_LIB) $(BTAUDIO_FIX_LIB) $(qc2_lib) $(VENDOR_IMAGE) \
		$(board)/scripts/overlay.py $(board)/build/modules.mk $(board)/build/images.mk \
		$(board)/init/restore-wqhd.rc \
		$(assets)/vendor-overlay.erofs $(assets)/audio_policy_configuration.xml \
		$(assets) | erofs-tools
	python3 "$(board)/scripts/overlay.py" $(userdata_args) --composer "$(COMPOSER3_SERVICE)" \
		--qc2 "$(qc2_lib)" --wifi-hal "$(WIFI_HAL_LIB)" --bt-shim "$(BT_SHIM_LIB)" --btaudio-fix "$(BTAUDIO_FIX_LIB)" \
		$(if $(VENDOR_IMAGE),--vendor-image "$(VENDOR_IMAGE)") "$(out)" $(release_modules)

ifneq ($(ksu_args),)
.PHONY: check-debug-su
config verify-boot: | check-debug-su
check-debug-su:
	@test -f "$(KSU_INIT)" && test -f "$(KSU_MODULE)" || \
		{ echo 'Debug SU requires both KSU_INIT and KSU_MODULE files' >&2; exit 1; }
endif

images: image $(if $(filter 11,$(split)$(GKI_DDK_COMPAT)),overlay)
	@mkdir -p "$(out)/boot-pack"
	python3 "$(root)/prepare_init_boot.py" --legacy "$(assets)/initramfs.cpio.gz" \
		--kernel-release "$$(cat $(out)/include/config/kernel.release)" \
		--symvers "$(symvers)" --output "$(out)/boot-pack/ramdisk.lz4" $(ksu_args) \
		$(if $(INIT_BOOT_BASE),--base-init-boot "$(INIT_BOOT_BASE)" $(rom_init))
	$(pack) --pad-to $(BOOT_IMAGE_SIZE) \
		"$(image)" "$(out)/boot-pack/boot.img"
	$(pack) - "$(out)/boot-pack/init_boot.img" --ramdisk "$(out)/boot-pack/ramdisk.lz4"
ifeq ($(split),1)
	python3 "$(root)/pack_vendor_boot.py" "$(VENDOR_BOOT_BASE)" "$(assets)/vermeer.dtb" \
		"$(boot_overlay)" \
		"$(out)/boot-pack/vendor_boot.img"
	@mv "$(out)/boot-pack/vendor_boot.img" "$(out)/vendor_boot.img"
endif
	@mv "$(out)/boot-pack/boot.img" "$(out)/boot.img"
	@mv "$(out)/boot-pack/init_boot.img" "$(out)/$(init_boot)"

.PHONY: verify-boot
verify-boot:
	PYTHONPATH="$(root)" python3 "$(board)/scripts/verify_boot.py" "$(out)" \
		$(if $(rom_init),--stock-init "$(INIT_BOOT_BASE)") $(ksu_args) \
		$(if $(ksu_args),--symvers "$(symvers)") \
		--boot-size $(BOOT_IMAGE_SIZE) "$(assets)/vermeer.dtb" "$(boot_overlay)" $(if $(VENDOR_BOOT_BASE),--base "$(VENDOR_BOOT_BASE)")

.PHONY: anykernel
ifeq ($(split),1)
anykernel_mode := $(if $(filter 1,$(VERMEER_DEBUG) $(VERMEER_BOOT_LOG)),debug,release)
AK3_CC ?= aarch64-linux-gnu-gcc
ak3_fdt := $(root)/scripts/dtc/libfdt
$(out)/patch-boot: $(board)/scripts/patch_boot.c $(addprefix $(ak3_fdt)/,fdt.c fdt_ro.c fdt_rw.c fdt_wip.c) $(wildcard $(ak3_fdt)/*.h)
	@mkdir -p "$(out)"
	$(AK3_CC) -static -O2 -Wall -s -I$(ak3_fdt) $(filter %.c,$^) -o "$@"

anykernel: images $(out)/patch-boot
	PYTHONPATH="$(root)" python3 "$(board)/scripts/anykernel.py" "$(out)" $(anykernel_mode) $(if $(ksu_args),--ksu "$(KSU_INIT)" "$(KSU_MODULE)" "$(symvers)")
	@sha256sum "$(out)/AnyKernel3-vermeer-$(anykernel_mode)$(if $(ksu_args),-ksu).zip"
else
anykernel:
	@echo 'AnyKernel3 requires a split build with vendor_boot' >&2; exit 1
endif
