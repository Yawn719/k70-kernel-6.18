# SPDX-License-Identifier: GPL-2.0-only
media := $(board)/modules/media
network := $(board)/modules/network
modules := $(out)/vendor-modules
wlan := $(board)/modules/wlan
wlan_groups := platform qcacld-3.0
module_names := $(wlan_groups) ipa-nov28 ipa-dec04 synx cameralog mmrm camera eva video
module_targets := $(addprefix module-,$(module_names))
vendor_warnings := -Wno-error -Wno-error=strict-prototypes -Wno-error=missing-prototypes \
	-Wno-error=format -Wno-missing-prototypes -Wno-format -Wno-format-extra-args \
	-Wno-format-truncation -Wno-format-insufficient-args -Wno-implicit-fallthrough \
	-Wno-strict-prototypes
abi_flags := -fstrict-flex-arrays=0 -fno-sanitize=array-bounds,local-bounds
compat := -I$(media)/mmrm/compat -I$(media)/camera/compat
kalama := CONFIG_ARCH_KALAMA=y BOARD_PLATFORM=kalama

# Each dependency supplies its own Module.symvers to modpost.
deps-qcacld-3.0 := platform
args-platform := WLAN_PLATFORM_ROOT=$(wlan)/platform CONFIG_CNSS_OUT_OF_TREE=y \
	CONFIG_CNSS2=m CONFIG_CNSS2_QMI=y CONFIG_CNSS_UTILS=m CONFIG_CNSS_QMI_SVC=m \
	CONFIG_CNSS_PLAT_IPC_QMI_SVC=m CONFIG_CNSS_GENL=m CONFIG_WCNSS_MEM_PRE_ALLOC=m \
	CONFIG_PCIE_QCOM_ECAM=y
# Use the generic PCI APIs on Vermeer's DesignWare RC0. The vendor IPA
# extensions and SMEM mailbox are unavailable on ACK.
args-qcacld-3.0 := WLAN_ROOT=$(wlan)/qcacld-3.0 MODNAME=kiwi_v2 \
	CHIP_NAME=kiwi_v2 CONFIG_FEATURE_SMEM_MAILBOX=n CONFIG_QCA_CLD_WLAN=m \
	WLAN_PROFILE=kiwi_v2 DEVNAME=kiwi_v2 WLAN_CTRL_NAME=wlan CONFIG_BUILD_TAG=n \
	CONFIG_CNSS2=m CONFIG_CNSS_UTILS=m CONFIG_CNSS_GENL=m CONFIG_CNSS_OUT_OF_TREE=y \
	CONFIG_WCNSS_MEM_PRE_ALLOC=m CONFIG_QCA_WIFI_ISOC=0 CONFIG_QCA_WIFI_2_0=1 \
	CONFIG_WLAN_FEATURE_IPA=n CONFIG_IPA_OFFLOAD=n CONFIG_DRIVER_PASSTHRU_MODE=n \
	CONFIG_FEATURE_WLAN_EXTSCAN=y CONFIG_BUS_AUTO_SUSPEND=y
deps-camera := mmrm synx cameralog
deps-eva := mmrm synx
deps-video := mmrm
args-synx := CONFIG_MSM_GLOBAL_SYNX=m
args-mmrm := MMRM_ROOT=$(media)/mmrm EXTRA_CFLAGS="$(compat)"
args-camera := CAMERA_KERNEL_ROOT=$(media)/camera KERNEL_ROOT=$(root) $(kalama) \
	CONFIG_MSM_GLOBAL_SYNX=m EXTRA_CFLAGS="-DCONFIG_MSM_GLOBAL_SYNX=1 \
	-DCAM_VERMEER_ONLY -I$(modules)/camera -I$(media)/camera/compat \
	-I$(media)/camera/compat/uapi -I$(media)/mmrm/compat -I$(media)/synx \
	-I$(media)/synx/include $(abi_flags)"
args-eva := EVA_ROOT=$(media)/eva SYNX_ROOT=$(media)/synx CONFIG_ARCH_KALAMA=y \
	EXTRA_CFLAGS="$(abi_flags)"
args-video := VIDEO_ROOT=$(media)/video $(kalama) \
	EXTRA_CFLAGS="-I$(media)/camera/compat -I$(media)/mmrm/compat"

.PHONY: vendor-modules $(module_targets) check-camera
vendor-modules: $(module_targets) check-camera

# The Xiaomi wrapper is bypassed by Kbuild. Keep its banner out of the source.
$(modules)/camera/cam_generated_h: $(board)/build/modules.mk
	@mkdir -p "$(@D)"
	@printf '%s\n' '#define CAMERA_COMPILE_TIME "Fri Dec 11 17:15:46 CST 2026"' \
		'#define CAMERA_COMPILE_BY "vermeer"' '#define CAMERA_COMPILE_HOST "camx-port"' > "$@"

module-camera: $(modules)/camera/cam_generated_h
module-ipa-nov28 module-ipa-dec04: source_dir := $(network)
module-platform module-qcacld-3.0: source_dir := $(wlan)
source_dir := $(media)
.SECONDEXPANSION:
$(module_targets): module-%: kernel $$(addprefix module-,$$(deps-$$*))
	@mkdir -p "$(modules)/$*"
	+$(kbuild) M=$(source_dir)/$* MO=$(modules)/$* \
		KBUILD_EXTRA_SYMBOLS="$(foreach dep,$(deps-$*),$(modules)/$(dep)/Module.symvers)" \
		$(if $(filter-out $(wlan_groups),$*),KCFLAGS="$(vendor_warnings)" $(if $(filter-out ipa-%,$*),UBSAN_SANITIZE=n)) \
		$(args-$*) modules

# The make variable alone does not enable IS_REACHABLE() in camera.ko.
check-camera: module-camera
	@llvm-nm --undefined-only "$(modules)/camera/camera.ko" > "$(modules)/camera/imports"
	@grep -Eq ' U synx_register_ops$$' "$(modules)/camera/imports"
	@grep -Eq ' U synx_deregister_ops$$' "$(modules)/camera/imports"

# Both IPA snapshots build the full set. Keep the tested split explicit.
release_modules := ipa-nov28/ipa_fmwk/ipa_fmwk.ko ipa-nov28/ipa/ipa_clients/ipa_clientsm.ko \
	ipa-nov28/ipa/ipanetm.ko ipa-nov28/rmnet/rmnet_ctl.ko \
	ipa-nov28/ipa/ipa_clients/rndisipam.ko ipa-dec04/gsi/gsim.ko \
	ipa-dec04/ipa/ipam.ko ipa-dec04/rmnet/rmnet_core.ko \
	synx/qcom_ipc_lite.ko synx/synx-driver.ko cameralog/cameralog.ko \
	mmrm/driver/msm-mmrm.ko camera/camera.ko eva/msm/msm-eva.ko video/msm_video.ko

# This order is also the Android insmod sequence.
release_modules += platform/cnss_utils/wlan_firmware_service.ko \
	platform/cnss_utils/cnss_plat_ipc_qmi_svc.ko platform/cnss_utils/cnss_utils.ko \
	platform/cnss_prealloc/cnss_prealloc.ko platform/cnss_genl/cnss_nl.ko \
	platform/cnss2/cnss2.ko qcacld-3.0/kiwi_v2.ko

.PHONY: verify-modules
verify-modules:
	@python3 "$(board)/scripts/verify_modules.py" "$(out)" $(release_modules)
