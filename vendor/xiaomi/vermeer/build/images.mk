# SPDX-License-Identifier: GPL-2.0-only
ifneq ($(strip $(ROM_DIR)),)
VENDOR_IMAGE ?= $(wildcard $(ROM_DIR)/vendor.img)
endif
COMPOSER3_SERVICE ?= $(board)/prebuilts/composer3-service
DISPLAYFEATURE_SERVICE ?= $(board)/prebuilts/displayfeature-service
ALLOW_USERDATA_FORMAT ?= 0
ifneq ($(ALLOW_USERDATA_FORMAT),0)
$(error Unconditional userdata formatting is disabled; blank volumes are detected at boot)
endif
# Request the feature from Android's formatter without granting permission
# to format on mount failure. Keep the stock policy in ordinary builds.
USERDATA_FSCOMPRESS ?= 0
ifeq ($(USERDATA_FSCOMPRESS),1)
ifneq ($(GKI_DDK_COMPAT)$(split),11)
$(error USERDATA_FSCOMPRESS requires the split DDK overlay)
endif
ifeq ($(strip $(VENDOR_IMAGE)),)
$(error USERDATA_FSCOMPRESS requires a matching vendor image)
endif
userdata_args += --userdata-fscompress
else ifneq ($(USERDATA_FSCOMPRESS),0)
$(error USERDATA_FSCOMPRESS must be 0 or 1)
endif
# Keep the recovery loader available when isolating Android boot failures.
export WLAN_LOAD ?= ready
WIFI_HAL_LIB ?= $(out)/hal/libwifi-hal.so
aod_client := $(out)/hal/vermeer-aod
qc2_lib := $(out)/hal/libvermeer_qc2.so
ldc_libs := $(out)/hal/libalLDC.so $(out)/hal/libalAILDC.so
opencl_lib := $(out)/hal/libOpenCL.so
ifneq ($(strip $(VERMEER_CLVK_DIR)),)
ifneq ($(GKI_DDK_COMPAT)$(split),11)
$(error VERMEER_CLVK_DIR requires a split DDK build)
endif
ifeq ($(strip $(VENDOR_IMAGE)),)
$(error VERMEER_CLVK_DIR requires the OS4.0.2.0 vendor image)
endif
clvk_args := --clvk-dir "$(abspath $(VERMEER_CLVK_DIR))"
endif
ifneq ($(strip $(VERMEER_TURNIP_DIR)),)
ifneq ($(GKI_DDK_COMPAT)$(split),11)
$(error VERMEER_TURNIP_DIR requires a split DDK build)
endif
ifeq ($(strip $(VENDOR_IMAGE)),)
$(error VERMEER_TURNIP_DIR requires the OS4.0.2.0 vendor image)
endif
turnip_args := --turnip-dir "$(abspath $(VERMEER_TURNIP_DIR))"
endif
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
# Split builds share the kernel and vendor_boot across both init ramdisks.
VERMEER_DEBUG_SU ?= $(if $(filter 1,$(split)),both,$(if $(strip $(KSU_INIT)$(KSU_MODULE)),1,0))
ifeq ($(VERMEER_DEBUG_SU),both)
init_variants := plain ksu
else ifeq ($(VERMEER_DEBUG_SU),1)
init_variants := ksu
else ifeq ($(VERMEER_DEBUG_SU),0)
init_variants := plain
else
$(error VERMEER_DEBUG_SU must be 0, 1 or both)
endif
init_plain := init_boot.img
init_ksu := init_boot-sukisu.img
ifeq ($(strip $(KSU_INIT)$(KSU_MODULE)),)
KSU_INIT := $(root)/ksu/ksuinit
KSU_MODULE := $(root)/ksu/kernelsu.ko
endif
# The supplied SukiSU LKM may come from a matching KMI build with imports that
# this tree does not export. Keep payload and KMI checks, but do not reject the
# image on the optional import/CRC audit.
args_ksu := --ksu-init "$(KSU_INIT)" --ksu-module "$(KSU_MODULE)" --skip-ksu-symbol-check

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

$(aod_client): $(board)/hal/display/aod.c $(board)/scripts/build_aod.py $(board)/scripts/build_bt_hal.py | toolchain
	python3 "$(board)/scripts/build_aod.py" "$<" "$@"

$(ldc_libs): $(board)/hal/camera/ldc.c $(board)/scripts/camera_compat.py $(board)/scripts/native/camera_patch.c $(board)/scripts/build_bt_hal.py | toolchain
	python3 "$(board)/scripts/camera_compat.py" "$<" "$@"

$(opencl_lib): $(board)/hal/camera/opencl_mfsr.c $(board)/scripts/camera_compat.py $(board)/scripts/native/camera_patch.c $(board)/scripts/build_bt_hal.py | toolchain
	python3 "$(board)/scripts/camera_compat.py" "$<" "$@"

overlay: $(overlay)
	@ln -sfnT "$(assets)/vermeer.dtb" "$(variant)/vermeer.dtb"
$(overlay): $(release_files) $(COMPOSER3_SERVICE) $(DISPLAYFEATURE_SERVICE) $(WIFI_HAL_LIB) $(BT_SHIM_LIB) $(BTAUDIO_FIX_LIB) $(qc2_lib) $(aod_client) $(ldc_libs) $(opencl_lib) $(VENDOR_IMAGE) \
		$(if $(VENDOR_IMAGE),$(wildcard $(dir $(VENDOR_IMAGE))odm.img $(dir $(VENDOR_IMAGE))libsurfaceflinger.so $(dir $(VENDOR_IMAGE))init.miui.ext.rc $(dir $(VENDOR_IMAGE))perfservice.rc $(dir $(VENDOR_IMAGE))vendor.qti.camera.provider-service_64.rc $(dir $(VENDOR_IMAGE))vendor.xiaomi.sensor.citsensorservice@2.0-impl.so $(dir $(VENDOR_IMAGE))libarcsoft_qnnhtp.so $(dir $(VENDOR_IMAGE))com.xiaomi.plugin.offlinepostproc.so $(dir $(VENDOR_IMAGE))com.qti.chiusecaseselector.so $(dir $(VENDOR_IMAGE))mivivendorstreamconfig.json)) \
		$(board)/scripts/overlay.py $(board)/scripts/clvk.py $(board)/scripts/turnip.py $(board)/hal/camera/opencl_dispatch.c $(board)/scripts/overlay_labels.py $(board)/scripts/wlan.py $(board)/scripts/hdr_recording.py $(board)/scripts/native/pq_target.S $(board)/scripts/camera_compat.py $(board)/scripts/native/camera_patch.c $(board)/build/modules.mk $(board)/build/images.mk \
		$(board)/init/restore-wqhd.rc \
		$(assets)/vendor-overlay.erofs $(assets)/audio_policy_configuration.xml \
		$(assets) | erofs-tools
	python3 "$(board)/scripts/overlay.py" $(clvk_args) $(turnip_args) $(userdata_args) $(if $(rom_layout),--rom-layout) --composer "$(COMPOSER3_SERVICE)" \
		--displayfeature "$(DISPLAYFEATURE_SERVICE)" \
		--aod "$(aod_client)" --qc2 "$(qc2_lib)" --wifi-hal "$(WIFI_HAL_LIB)" --bt-shim "$(BT_SHIM_LIB)" --btaudio-fix "$(BTAUDIO_FIX_LIB)" \
		$(if $(VENDOR_IMAGE),--vendor-image "$(VENDOR_IMAGE)") "$(out)" $(release_modules)

ifneq ($(filter ksu,$(init_variants)),)
.PHONY: check-debug-su
images verify-boot: | check-debug-su
check-debug-su:
	@test -f "$(KSU_INIT)" && test -f "$(KSU_MODULE)" || \
		{ echo 'SukiSU requires KSU_INIT and KSU_MODULE. Use --no-ksu for a plain build.' >&2; exit 1; }
endif

define pack_init
	python3 "$(root)/prepare_init_boot.py" --legacy "$(assets)/initramfs.cpio.gz" \
		--kernel-release "$$(cat $(out)/include/config/kernel.release)" \
		--symvers "$(symvers)" --output "$(out)/boot-pack/$(1).lz4" $(args_$(1)) \
		$(if $(INIT_BOOT_BASE),--base-init-boot "$(INIT_BOOT_BASE)" $(rom_init)) $(if $(rom_layout),--vendor-boot "$(VENDOR_BOOT_BASE)")
	$(pack) - "$(out)/boot-pack/$(init_$(1))" --ramdisk "$(out)/boot-pack/$(1).lz4"
endef

images: image $(if $(filter 11,$(split)$(GKI_DDK_COMPAT)),overlay)
	@mkdir -p "$(out)/boot-pack"
	$(if $(filter plain,$(init_variants)),$(call pack_init,plain))
	$(if $(filter ksu,$(init_variants)),$(call pack_init,ksu))
	$(pack) --pad-to $(BOOT_IMAGE_SIZE) \
		"$(image)" "$(out)/boot-pack/boot.img"
ifeq ($(split),1)
	python3 "$(root)/pack_vendor_boot.py" $(if $(rom_layout),--rom-layout) "$(VENDOR_BOOT_BASE)" "$(assets)/vermeer.dtb" \
		"$(boot_overlay)" \
		"$(out)/boot-pack/vendor_boot.img"
	@mv "$(out)/boot-pack/vendor_boot.img" "$(out)/vendor_boot.img"
endif
	@mv "$(out)/boot-pack/boot.img" "$(out)/boot.img"
	@mv $(foreach v,$(init_variants),"$(out)/boot-pack/$(init_$(v))") "$(out)/"

define verify_init
	PYTHONPATH="$(root)" python3 "$(board)/scripts/verify_boot.py" "$(out)" $(clvk_args) $(turnip_args) $(userdata_args) \
		$(if $(VENDOR_IMAGE),--vendor-image "$(VENDOR_IMAGE)") \
		$(if $(rom_layout),--stock-init "$(INIT_BOOT_BASE)") $(args_$(1)) \
		$(if $(args_$(1)),--symvers "$(symvers)") \
		--boot-size $(BOOT_IMAGE_SIZE) "$(assets)/vermeer.dtb" "$(boot_overlay)" $(if $(VENDOR_BOOT_BASE),--base "$(VENDOR_BOOT_BASE)")

endef

.PHONY: verify-boot
verify-boot:
	$(if $(filter plain,$(init_variants)),$(call verify_init,plain))
	$(if $(filter ksu,$(init_variants)),$(call verify_init,ksu))

.PHONY: anykernel
ifeq ($(split),1)
anykernel_mode := $(if $(filter 1,$(VERMEER_DEBUG) $(VERMEER_BOOT_LOG)),debug,release)
AK3_CC ?= aarch64-linux-gnu-gcc
ak3_fdt := $(root)/scripts/dtc/libfdt
$(out)/patch-boot: $(board)/scripts/native/patch_boot.c $(addprefix $(ak3_fdt)/,fdt.c fdt_ro.c fdt_rw.c fdt_wip.c) $(wildcard $(ak3_fdt)/*.h)
	@mkdir -p "$(out)"
	$(AK3_CC) -static -O2 -Wall -s -I$(ak3_fdt) $(filter %.c,$^) -o "$@"

define pack_ak3
	PYTHONPATH="$(root)" python3 "$(board)/scripts/anykernel.py" "$(out)" $(anykernel_mode) $(if $(args_$(1)),--ksu "$(KSU_INIT)" "$(KSU_MODULE)" "$(symvers)")
	@sha256sum "$(out)/AnyKernel3-vermeer-$(anykernel_mode)$(if $(args_$(1)),-sukisu).zip"
endef

anykernel: images $(out)/patch-boot
	$(if $(filter plain,$(init_variants)),$(call pack_ak3,plain))
	$(if $(filter ksu,$(init_variants)),$(call pack_ak3,ksu))
else
anykernel:
	@echo 'AnyKernel3 requires a split build with vendor_boot' >&2; exit 1
endif
