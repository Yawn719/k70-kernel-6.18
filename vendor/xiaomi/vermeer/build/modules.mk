# SPDX-License-Identifier: GPL-2.0-only
media := $(board)/modules/media
network := $(board)/modules/network
modules := $(out)/vendor-modules
module_names := ipa-nov28 ipa-dec04 synx cameralog mmrm camera eva video
module_targets := $(addprefix module-,$(module_names))
vendor_warnings := -Wno-error -Wno-error=strict-prototypes -Wno-error=missing-prototypes \
	-Wno-error=format -Wno-missing-prototypes -Wno-format -Wno-format-extra-args \
	-Wno-format-truncation -Wno-format-insufficient-args -Wno-implicit-fallthrough \
	-Wno-strict-prototypes
abi_flags := -fstrict-flex-arrays=0 -fno-sanitize=array-bounds,local-bounds
compat := -I$(media)/mmrm/compat -I$(media)/camera/compat
kalama := CONFIG_ARCH_KALAMA=y BOARD_PLATFORM=kalama

# Each dependency supplies its own Module.symvers to modpost.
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
.SECONDEXPANSION:
$(module_targets): module-%: kernel $$(addprefix module-,$$(deps-$$*))
	@mkdir -p "$(modules)/$*"
	+$(kbuild) M=$(if $(filter ipa-%,$*),$(network),$(media))/$* MO=$(modules)/$* \
		KBUILD_EXTRA_SYMBOLS="$(foreach dep,$(deps-$*),$(modules)/$(dep)/Module.symvers)" \
		KCFLAGS="$(vendor_warnings)" $(if $(filter-out ipa-%,$*),UBSAN_SANITIZE=n) \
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

.PHONY: verify-modules
verify-modules:
	@python3 "$(board)/scripts/verify_modules.py" "$(out)" $(release_modules)
