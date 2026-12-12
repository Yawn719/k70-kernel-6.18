#!/usr/bin/env bash
set -euo pipefail

# ============================================================
#  Vermeer (Redmi K70 / SM8550) kernel 6.18.32 build
#  - toolchain: Google AOSP clang r596125 (LLVM 22.0.2), fetched on demand
#  - config:    arch/arm64/configs/vermeer_defconfig
#               + arch/arm64/configs/fragments/*.config (per-subsystem drivers)
#  - output:    out/arch/arm64/boot/Image, out/boot.img, out/init_boot.img
# ============================================================

# ------------------------- knobs ----------------------------
TARGET_AOSP_CLANG="clang-r596125"
TARGET_LLVM_MAJOR=22
AOSP_CLANG_REPO="https://android.googlesource.com/platform/prebuilts/clang/host/linux-x86"
TOOLCHAIN_ROOT="${TOOLCHAIN_ROOT:-$HOME/toolchains}"
CLANG_DIR="${TOOLCHAIN_ROOT}/${TARGET_AOSP_CLANG}"

root=$(cd -- "$(dirname -- "$0")" && pwd -P)
out="${OUT_DIR:-$root/out}"
mkdir -p "$out"
out=$(cd -- "$out" && pwd -P)

CFG_DIR="$root/arch/arm64/configs"
DEFCONFIG="$CFG_DIR/vermeer_defconfig"
FRAGMENTS=("$CFG_DIR"/fragments/*.config)

JOBS=${JOBS:-$(nproc)}
BUILD_MODULES=${BUILD_MODULES:-0}
BUILD_LOG=${BUILD_LOG:-$root/build.log}
export LOCALVERSION="${LOCALVERSION-}"

export KBUILD_BUILD_VERSION=${KBUILD_BUILD_VERSION:-270}
export KBUILD_BUILD_TIMESTAMP=${KBUILD_BUILD_TIMESTAMP:-'Fri Dec 11 17:15:46 CST 2026'}
export KBUILD_BUILD_USER=${KBUILD_BUILD_USER:-vermeer}
export KBUILD_BUILD_HOST=${KBUILD_BUILD_HOST:-build}
# ------------------------------------------------------------

exec > >(tee "$BUILD_LOG") 2>&1

llvm_major() {
    local v
    v="$("$1" --version 2>/dev/null | sed -nE 's/^.*clang version ([0-9]+)\..*/\1/p')"
    echo "${v:-0}"
}

log() { echo -e "\033[1;36m==>\033[0m $*"; }

# ----------------------- toolchain --------------------------
mkdir -p "$TOOLCHAIN_ROOT"
export PATH="$CLANG_DIR/bin:$PATH"

if [[ ! -x "$CLANG_DIR/bin/clang" ]]; then
    if command -v clang &>/dev/null && [[ "$(llvm_major "$(command -v clang)")" -ge "$TARGET_LLVM_MAJOR" ]]; then
        log "system clang $(clang --version | head -1) is >= $TARGET_LLVM_MAJOR, using it"
    else
        log "fetching AOSP $TARGET_AOSP_CLANG (sparse clone, tree-only)"
        tmp=$(mktemp -d)
        git clone --depth 1 --filter=tree:0 --sparse "$AOSP_CLANG_REPO" "$tmp"
        ( cd "$tmp" && git sparse-checkout set "$TARGET_AOSP_CLANG" && git checkout )
        [[ -d "$tmp/$TARGET_AOSP_CLANG" ]] || { echo "ERROR: $TARGET_AOSP_CLANG not in repo"; rm -rf "$tmp"; exit 1; }
        rm -rf "$CLANG_DIR"; mkdir -p "$CLANG_DIR"
        cp -r "$tmp/$TARGET_AOSP_CLANG"/* "$CLANG_DIR"/
        rm -rf "$tmp"
        log "clang $(llvm_major "$CLANG_DIR/bin/clang") installed at $CLANG_DIR"
    fi
else
    log "using cached toolchain $CLANG_DIR ($(llvm_major "$CLANG_DIR/bin/clang"))"
fi

# ------------------------- ccache ---------------------------
# Use ccache's built-in default cache directory (~/.cache/ccache or ~/.ccache);
# no CCACHE_DIR override here so a user-exported CCACHE_DIR still wins.
if command -v ccache &>/dev/null; then
    log "ccache enabled (cache_dir: $(ccache -k cache_dir 2>/dev/null || echo default))"
    export CCACHE_COMPRESS=1
    CCP="ccache "
else
    CCP=""
fi

export ARCH=arm64
export LLVM=1
export LLVM_IAS=1
export CROSS_COMPILE=aarch64-linux-gnu-
export CC="${CCP}clang" CXX="${CCP}clang++" LD="${CCP}ld.lld"
export O="$out"

cd "$root"

# vermeer driver sources use .incbin with a path relative to the build tree;
# r4's script solved it with a symlink inside the output directory.
if [[ -L "$out/vermeer-assets" ]]; then
    [[ "$(realpath "$out/vermeer-assets")" == "$root/vermeer-assets" ]] || { rm -f "$out/vermeer-assets"; ln -s "$root/vermeer-assets" "$out/vermeer-assets"; }
elif [[ -e "$out/vermeer-assets" ]]; then
    echo "ERROR: $out/vermeer-assets exists and is not a symlink" >&2; exit 1
else
    ln -s "$root/vermeer-assets" "$out/vermeer-assets"
fi

log "merging config: vermeer_defconfig + $(ls -1 "$CFG_DIR"/fragments/*.config | wc -l) fragments"
cat "$DEFCONFIG" "${FRAGMENTS[@]}" > "$out/.config"
make -s -C "$root" O="$out" ARCH=arm64 LLVM=1 olddefconfig

targets=(Image)
[[ "$BUILD_MODULES" == 1 ]] && targets+=(modules)
log "building: ${targets[*]} (-j$JOBS)"
make -C "$root" O="$out" ARCH=arm64 LLVM=1 -j"$JOBS" "${targets[@]}"

KERNEL_IMG="$out/arch/arm64/boot/Image"
[[ -f "$KERNEL_IMG" ]] || { echo "ERROR: missing $KERNEL_IMG"; exit 1; }

log "packing boot.img and init_boot.img (Android boot header v4)"
pack_dir=$(mktemp -d "$out/.boot-pack.XXXXXXXX")
trap 'rm -f -- "$pack_dir/boot.img" "$pack_dir/init_boot.img" "$pack_dir/ramdisk.lz4"; rmdir -- "$pack_dir"' EXIT
ramdisk_args=(--legacy "$root/vermeer-assets/initramfs.cpio.gz"
    --kernel-release "$(cat "$out/include/config/kernel.release")"
    --symvers "$out/vmlinux.symvers" --output "$pack_dir/ramdisk.lz4")
if [[ -n "${INIT_BOOT_BASE:-}" ]]; then
    ramdisk_args+=(--base-init-boot "$INIT_BOOT_BASE")
fi
if [[ -n "${KSU_INIT:-}${KSU_MODULE:-}" ]]; then
    ramdisk_args+=(--ksu-init "${KSU_INIT:?Set KSU_INIT with KSU_MODULE}"
        --ksu-module "${KSU_MODULE:?Set KSU_MODULE with KSU_INIT}")
fi
init_boot_name=init_boot.img
if [[ "${KSU_SKIP_SYMBOL_CHECK:-0}" == 1 ]]; then
    : "${KSU_INIT:?Set KSU_INIT when skipping the symbol check}"
    : "${KSU_MODULE:?Set KSU_MODULE when skipping the symbol check}"
    ramdisk_args+=(--skip-ksu-symbol-check)
    init_boot_name=init_boot-kernelsu-unchecked.img
fi
python3 "$root/prepare_init_boot.py" "${ramdisk_args[@]}"
python3 "$root/pack_boot_v4.py" "$root/reference/boot-header-v4.bin" \
    "$KERNEL_IMG" "$pack_dir/boot.img"
python3 "$root/pack_boot_v4.py" "$root/reference/boot-header-v4.bin" \
    - "$pack_dir/init_boot.img" --ramdisk "$pack_dir/ramdisk.lz4"
mv -f -- "$pack_dir/boot.img" "$out/boot.img"
mv -f -- "$pack_dir/init_boot.img" "$out/$init_boot_name"

if [[ "$BUILD_MODULES" == 1 ]]; then
    MOD_OUT="$out/modules"
    rm -rf "$MOD_OUT"; mkdir -p "$MOD_OUT"
    make -C "$root" O="$out" ARCH=arm64 LLVM=1 \
        INSTALL_MOD_PATH="$MOD_OUT" INSTALL_MOD_STRIP=1 modules_install
fi

log "done"
echo "  Image : $KERNEL_IMG ($(stat -c %s "$KERNEL_IMG") bytes)"
echo "  boot  : $out/boot.img ($(stat -c %s "$out/boot.img") bytes)"
[[ "$BUILD_MODULES" == 1 ]] && echo "  mods  : $out/modules"
echo "  init_boot: $out/$init_boot_name ($(stat -c %s "$out/$init_boot_name") bytes)"
sha256sum "$out/boot.img" "$out/$init_boot_name"
