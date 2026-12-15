#!/usr/bin/env bash
set -euo pipefail

root=$1
out=$2
jobs=$3
ext="$root/external-modules"
modules="$out/vendor-modules"
variant_assets="$out/gki-ddk-assets"
base_overlay="$root/vermeer-assets/vendor-overlay.erofs"
kernel_symvers=
if [[ ! -f "$out/Module.symvers" ]]; then
    kernel_symvers="$out/vmlinux.symvers"
    [[ -f "$kernel_symvers" ]] || { echo "ERROR: missing $kernel_symvers" >&2; exit 1; }
fi

# The vendor camera module is built with the Xiaomi wrapper Makefile in its own
# tree; kbuild skips that rule, so provide the generated banner header here.
camera_header="$ext/camera/cam_generated_h"
printf '#define CAMERA_COMPILE_TIME "%s"\n#define CAMERA_COMPILE_BY "%s"\n#define CAMERA_COMPILE_HOST "%s"\n' \
    "Fri Dec 11 17:15:46 CST 2026" "vermeer" "camx-port" > "$camera_header"

stage=$(mktemp -d "$out/.vendor-overlay.XXXXXXXX")
trap 'rm -rf -- "$stage"' EXIT
fsck.erofs --extract="$stage/root" --xattrs "$base_overlay"

# Keep vendor fb-scaling off: the Route-B composer presents the client target
# 1:1, and SurfaceFlinger must compose the 1080x2400 logical content scaled into
# the 1440x3200 framebuffer itself instead of using the QTI fb-scaling path.
python3 - "$stage/root/init.qcom.rc" <<'PY_RC'
import sys
p = sys.argv[1]
s = open(p).read()
old = "    setprop vendor.display.mixer_resolution ${persist.sys.miui_resolution}\n"
new = old + "    setprop vendor.display.enable_fb_scaling 0\n"
assert old in s, "mixer_resolution line not found"
if "enable_fb_scaling 0" not in s:
    s = s.replace(old, new, 1)
    open(p, "w").write(s)
PY_RC

# Keep the developer option for software A2DP effective across boots.
rc="$stage/root/init.qcom.rc"
grep -qx '    setprop persist.bluetooth.a2dp_offload.disabled false' "$rc"
sed '/^    setprop persist\.bluetooth\.a2dp_offload\.disabled false$/d' "$rc" > "$stage/init.rc"
cat "$stage/init.rc" > "$rc"

# Mount /mnt/vendor/persist read-write like stock vendor fstab so Find Device
# (mtd@1.3 -> /mnt/vendor/persist/fdsd) and persist init actions can write it.
fstab="$stage/root/fstab.qcom"
persist_ro=$'/dev/block/bootdevice/by-name/persist\t/mnt/vendor/persist\text4\tro,noatime,nosuid,nodev,barrier=1,noload\twait'
persist_rw=$'/dev/block/bootdevice/by-name/persist\t/mnt/vendor/persist\text4\tnoatime,nosuid,nodev,barrier=1\twait,check'
grep -qxF "$persist_ro" "$fstab"
awk -v old="$persist_ro" -v new="$persist_rw" '{ print ($0 == old ? new : $0) }' "$fstab" > "$stage/fstab.qcom"
grep -qxF "$persist_rw" "$stage/fstab.qcom"
cat "$stage/fstab.qcom" > "$fstab"

# Preserve the overlay's vendor_configs_file label, ownership and mode.
policy="$stage/root/audio_policy_configuration.xml"
cp -a "$stage/root/audio_effects.xml" "$policy"
cat "$root/vermeer-assets/audio_policy_configuration.xml" > "$policy"

# Route-B composer: upscale sub-panel client targets (1080x2400 -> 1440x3200)
# through the DPU SSPP scalers instead of programming a clipped plane.
composer="$stage/root/composer3-service"
python3 "$root/vermeer-assets/patch_composer3_scale.py" "$composer"

warn_flags='-Wno-error -Wno-error=strict-prototypes -Wno-error=missing-prototypes -Wno-error=format -Wno-missing-prototypes -Wno-format -Wno-format-extra-args -Wno-format-truncation -Wno-format-insufficient-args -Wno-implicit-fallthrough -Wno-strict-prototypes'

build_module() {
    local directory=$1
    local symbols=$2
    shift 2
    mkdir -p "$modules/$directory"
    make -C "$root" O="$out" -j"$jobs" M="$ext/$directory" MO="$modules/$directory" \
        KBUILD_EXTRA_SYMBOLS="$kernel_symvers $symbols" KCFLAGS="$warn_flags" "$@" modules
}

build_module ipa-nov28 ''
build_module ipa-dec04 ''
build_module synx '' CONFIG_MSM_GLOBAL_SYNX=m UBSAN_SANITIZE=n
build_module cameralog '' UBSAN_SANITIZE=n
build_module mmrm '' MMRM_ROOT="$ext/mmrm" UBSAN_SANITIZE=n \
    EXTRA_CFLAGS="-I$ext/mmrm/compat -I$ext/camera/compat"

mmrm="$modules/mmrm/Module.symvers"
synx="$modules/synx/Module.symvers"
camera_log="$modules/cameralog/Module.symvers"
abi_flags='-fstrict-flex-arrays=0 -fno-sanitize=array-bounds,local-bounds'
# CONFIG_MSM_GLOBAL_SYNX must be visible to the camera build so cam_sync
# registers its CSL bind ops with synx-driver (stock camera.ko imports
# synx_register_ops/synx_deregister_ops). The in-tree synx include path from
# camera/Kbuild does not exist in 6.18, so point at the external module.
build_module camera "$mmrm $synx $camera_log" CAMERA_KERNEL_ROOT="$ext/camera" \
    KERNEL_ROOT="$root" CONFIG_ARCH_KALAMA=y BOARD_PLATFORM=kalama UBSAN_SANITIZE=n \
    CONFIG_MSM_GLOBAL_SYNX=m \
    EXTRA_CFLAGS="-DCONFIG_MSM_GLOBAL_SYNX=1 -DCAM_VERMEER_ONLY -I$ext/camera/compat -I$ext/camera/compat/uapi -I$ext/mmrm/compat -I$ext/synx -I$ext/synx/include $abi_flags"
# A make variable alone does not enable IS_REACHABLE() in external modules.
camera_imports=$(llvm-nm --undefined-only "$modules/camera/camera.ko")
for symbol in synx_register_ops synx_deregister_ops; do
    if ! grep -Eq "[[:space:]]U[[:space:]]+$symbol\$" <<< "$camera_imports"; then
        echo "ERROR: camera.ko lacks required Synx import $symbol" >&2
        exit 1
    fi
done
build_module eva "$mmrm $synx" EVA_ROOT="$ext/eva" SYNX_ROOT="$ext/synx" \
    CONFIG_ARCH_KALAMA=y UBSAN_SANITIZE=n EXTRA_CFLAGS="$abi_flags"
build_module video "$mmrm" VIDEO_ROOT="$ext/video" CONFIG_ARCH_KALAMA=y \
    BOARD_PLATFORM=kalama UBSAN_SANITIZE=n EXTRA_CFLAGS="-I$ext/camera/compat -I$ext/mmrm/compat"

while IFS=$'\t' read -r order group module _; do
    [[ "$order" == load_order ]] && continue
    case "$module" in
        ipa_fmwk.ko|ipa_clientsm.ko|ipanetm.ko|rmnet_ctl.ko|rndisipam.ko) source_dir=ipa-nov28 ;;
        gsim.ko|ipam.ko|rmnet_core.ko) source_dir=ipa-dec04 ;;
        qcom_ipc_lite.ko|synx-driver.ko) source_dir=synx ;;
        cameralog.ko) source_dir=cameralog ;;
        msm-mmrm.ko) source_dir=mmrm ;;
        camera.ko) source_dir=camera ;;
        msm-eva.ko) source_dir=eva ;;
        msm_video.ko) source_dir=video ;;
        *) echo "ERROR: missing source mapping for $module" >&2; exit 1 ;;
    esac
    source_file=$(find "$modules/$source_dir" -type f -name "$module")
    test -f "$stage/root/$group/$module"
    llvm-strip --strip-debug -o "$stage/module.ko" "$source_file"
    cat "$stage/module.ko" > "$stage/root/$group/$module"
done < "$ext/reference/release-modules.tsv"

mkfs.erofs -zzstd,level=3 -T0 "$stage/vendor-overlay.erofs" "$stage/root"
fsck.erofs "$stage/vendor-overlay.erofs"
mkdir -p "$variant_assets"
ln -sfn -- "$root/vermeer-assets/vermeer.dtb" "$variant_assets/vermeer.dtb"
if ! cmp -s "$stage/vendor-overlay.erofs" "$variant_assets/vendor-overlay.erofs"; then
    mv -- "$stage/vendor-overlay.erofs" "$variant_assets/vendor-overlay.erofs"
fi
